#include "gemini_audio.h"

#include <Arduino.h>

#include <algorithm>
#include <cstdlib>

#include "audio.h"
#include "audio_owner.h"
#include "bsp_aac.h"
#include "bsp_mp3.h"
#include "gemini/os_port.h"
#include "mic.h"

namespace gemini {

namespace {

constexpr uint32_t kDrainMs = 140;  // 8 DMA buffers of 16 ms, and a little more

bool decoderBusy()
{
    const Mp3State mp3 = bsp_mp3_state();
    const AacState aac = bsp_aac_state();
    return mp3 == Mp3State::STARTING || mp3 == Mp3State::PLAYING || aac == AacState::STARTING ||
           aac == AacState::PLAYING;
}

/// Throws away what the microphone DMA collected while nobody listened.
void drainMicrophone()
{
    static int16_t scratch[BoardAudio::kChunk];
    for (int i = 0; i < 16 && bsp_mic_read(scratch, BoardAudio::kChunk, 0) > 0; ++i) {
    }
}

}  // namespace

/* --------------------------------- Owner ---------------------------------- */

bool BoardAudio::acquireOutput()
{
    SemaphoreHandle_t mutex = bsp_audio_owner_mutex();
    xSemaphoreTake(mutex, portMAX_DELAY);
    const bool acquired = bsp_audio_owner_arbiter().acquire(core::AudioOwner::VOICE_TTS);
    xSemaphoreGive(mutex);
    if (!acquired) return false;
    _owner = true;
    // Radio and Music check the arbiter for every frame and stop by
    // themselves; the port is only touched once they have.
    const uint32_t started = millis();
    while (decoderBusy()) {
        if (millis() - started > kOwnerWaitMs) {
            os::logLine("[gemini] audio: a player did not stop");
            releaseOutput();
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return true;
}

void BoardAudio::releaseOutput()
{
    if (!_owner) return;
    SemaphoreHandle_t mutex = bsp_audio_owner_mutex();
    xSemaphoreTake(mutex, portMAX_DELAY);
    bsp_audio_owner_arbiter().release(core::AudioOwner::VOICE_TTS);  // no automatic resume
    xSemaphoreGive(mutex);
    _owner = false;
}

bool BoardAudio::start()
{
    if (_task) return true;
    if (!bsp_audio_ready() || !bsp_mic_ready()) return false;
    if (!acquireOutput()) return false;
    bsp_audio_amp(false);
    if (!bsp_audio_set_sample_rate(kRate)) {
        releaseOutput();
        return false;
    }
    _quit_done = false;
    _mode      = Mode::Idle;
    if (xTaskCreatePinnedToCore([](void* self) { static_cast<BoardAudio*>(self)->run(); }, "gemini_audio",
                                kStackBytes, this, 4, &_task, 1) != pdPASS) {
        _task = nullptr;
        releaseOutput();
        return false;
    }
    return true;
}

void BoardAudio::stop()
{
    if (!_task) {
        releaseOutput();
        return;
    }
    halt();
    begin(Mode::Quit);
    while (!_quit_done || eTaskGetState(_task) != eSuspended) vTaskDelay(1);
    vTaskDelete(_task);
    _task = nullptr;
    bsp_audio_amp(false);
    releaseOutput();
}

void BoardAudio::begin(Mode mode)
{
    _mode = mode;
    xTaskNotifyGive(_task);
}

void BoardAudio::waitIdle()
{
    while (_task && _mode != Mode::Idle && _mode != Mode::Quit) vTaskDelay(1);
}

/* -------------------------------- UI side --------------------------------- */

uint32_t BoardAudio::startCapture()
{
    halt();
    if (!_task || !_owner) return 0;
    _captured   = 0;
    _overflowed = false;
    _level      = 0;
    _finishing  = false;
    _epoch      = _ring.restart();
    begin(Mode::Capture);
    return _epoch;
}

void BoardAudio::stopCapture()
{
    _finishing = true;
    waitIdle();
}

uint32_t BoardAudio::startPlayback()
{
    halt();
    if (!_task || !_owner) return 0;
    _finishing = false;
    _sounding  = false;
    _resampler.reset();
    _epoch = _ring.restart();
    begin(Mode::Playback);
    return _epoch;
}

void BoardAudio::halt()
{
    _ring.restart();  // the task and the network now hold a stale epoch
    _finishing = true;
    waitIdle();
    _sounding = false;
    _level    = 0;
}

/* ------------------------------- Audio task ------------------------------- */

void BoardAudio::run()
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        switch (_mode.load()) {
            case Mode::Capture:
                capture();
                break;
            case Mode::Playback:
                play();
                break;
            case Mode::Quit:
                _quit_done = true;
                for (;;) vTaskSuspend(nullptr);
            default:
                break;
        }
        bsp_audio_amp(false);
        _mode = Mode::Idle;
    }
}

bool BoardAudio::keep(const int16_t* samples, std::size_t count)
{
    int peak = 0;
    for (std::size_t i = 0; i < count; ++i) peak = std::max(peak, std::abs(static_cast<int>(samples[i])));
    _level = std::min(peak, 32767);

    const int written = _ring.write(_epoch, samples, count);
    if (written == SampleRing::kStale) return false;
    _captured += static_cast<uint32_t>(written);
    if (written < static_cast<int>(count)) {
        _overflowed = true;  // never continue with a hole in the recording
        return false;
    }
    return true;
}

void BoardAudio::capture()
{
    bsp_audio_amp(false);  // the speaker must not feed the microphones
    drainMicrophone();
    bool good = true;
    while (good && !_finishing) {
        const std::size_t got = bsp_mic_read(_out, kChunk, 100);
        if (got > 0) good = keep(_out, got);
    }
    // What the DMA still holds of the last words before the release.
    for (int i = 0; good && i < 16; ++i) {
        const std::size_t got = bsp_mic_read(_out, kChunk, 0);
        if (got == 0) break;
        good = keep(_out, got);
    }
}

void BoardAudio::play()
{
    bool buffering     = true;
    uint32_t last_sent = 0;
    bool amp_on        = false;
    while (_ring.isCurrent(_epoch)) {
        const bool last         = _finishing;  // read before the fill level it guards
        const std::size_t ready = _ring.size();
        const bool drained      = millis() - last_sent > kDrainMs;
        if (_sounding && ready == 0 && drained) {
            _sounding = false;
            buffering = true;
            if (!last) ++_underruns;
        }
        if (buffering && (ready >= kPrebuffer || (last && ready > 0))) buffering = false;
        if (last && ready == 0 && !_sounding) break;
        if (buffering || ready == 0) {
            vTaskDelay(pdMS_TO_TICKS(4));
            continue;
        }
        const int got = _ring.read(_epoch, _in, sizeof(_in) / sizeof(_in[0]));
        if (got <= 0) continue;
        const std::size_t made =
            _resampler.process(_in, static_cast<std::size_t>(got), _out, sizeof(_out) / sizeof(_out[0]));
        if (!amp_on) {
            bsp_audio_amp(true);
            amp_on = true;
        }
        if (made) bsp_audio_write_mono(_out, made);  // waits for room in the DMA buffers
        last_sent = millis();
        _sounding = true;
    }
    // Let the DMA play out (it sends silence once empty) before the amp goes off.
    if (amp_on && _ring.isCurrent(_epoch)) {
        while (millis() - last_sent <= kDrainMs) vTaskDelay(pdMS_TO_TICKS(5));
    }
    _sounding = false;
}

}  // namespace gemini
