#include "bsp_mp3.h"

#include <Arduino.h>
#include <SD_MMC.h>
#include <atomic>
#include <string.h>

#include "audio.h"
#include "audio_owner.h"
#include "libhelix/mp3dec.h"
#include "sdcard.h"

namespace {

constexpr size_t PCM_MAX_SAMPLES = 1152 * 2;
constexpr size_t INPUT_SIZE = 4096;
constexpr size_t REFILL_THRESHOLD = 2048;
constexpr uint32_t STARVE_WAIT_MS = 10;
constexpr uint32_t STARVE_LIMIT = 500;

HMP3Decoder s_decoder = nullptr;
TaskHandle_t s_task = nullptr;
// Shared across every decode backend -- see audio_owner.h. Do not add a
// module-local AudioArbiter/mutex here; that would let bsp_mp3 and bsp_aac
// each believe they independently own the I2S output.
core::AudioArbiter& s_arbiter = bsp_audio_owner_arbiter();

std::atomic<Mp3State> s_state{Mp3State::IDLE};
std::atomic<core::AudioOwner> s_owner{core::AudioOwner::NONE};
std::atomic<core::AudioOwner> s_resume_owner{core::AudioOwner::NONE};
std::atomic<bool> s_stop_requested{false};
std::atomic<uint32_t> s_play_seq{0};
std::atomic<uint32_t> s_done_seq{0};
std::atomic<uint32_t> s_cancel_seq{0};
std::atomic<uint32_t> s_frames{0};
std::atomic<uint32_t> s_rate{0};
std::atomic<uint8_t> s_channels{0};
std::atomic<uint32_t> s_bad_frames{0};
std::atomic<uint32_t> s_starves{0};

char s_requested_path[128]{};
Mp3Source* s_requested_source = nullptr;
core::AudioOwner s_requested_owner{core::AudioOwner::NONE};

uint8_t s_input[INPUT_SIZE]{};
int16_t s_pcm[PCM_MAX_SAMPLES]{};

class SdFileSource final : public Mp3Source {
public:
    bool open(const char* path)
    {
        m_eof = false;
        if (!bsp_sd_ready() && !bsp_sd_init()) {
            Serial.println("[mp3] SD unavailable");
            return false;
        }
        m_file = SD_MMC.open(path, FILE_READ);
        if (!m_file || m_file.isDirectory()) {
            Serial.printf("[mp3] cannot open %s\n", path);
            close();
            return false;
        }
        Serial.printf("[mp3] playing %s (%u bytes)\n", path,
                      static_cast<unsigned>(m_file.size()));
        return true;
    }

    void close()
    {
        if (m_file) m_file.close();
        m_eof = true;
    }

    size_t read(uint8_t* dst, size_t len) override
    {
        if (!m_file) return 0;
        const int read = m_file.read(dst, len);
        if (read <= 0) {
            m_eof = true;
            return 0;
        }
        return static_cast<size_t>(read);
    }

    bool more() override { return !m_eof; }

private:
    File m_file;
    bool m_eof{true};
};

SdFileSource s_file_source;

void reset_diagnostics()
{
    s_frames.store(0, std::memory_order_release);
    s_rate.store(0, std::memory_order_release);
    s_channels.store(0, std::memory_order_release);
    s_bad_frames.store(0, std::memory_order_release);
    s_starves.store(0, std::memory_order_release);
}

void release_owner_if_current(uint32_t sequence, core::AudioOwner owner)
{
    if (s_play_seq.load(std::memory_order_acquire) != sequence) return;
    if (!bsp_audio_owner_mutex() || xSemaphoreTake(bsp_audio_owner_mutex(), portMAX_DELAY) != pdTRUE) return;
    if (s_play_seq.load(std::memory_order_acquire) == sequence &&
        s_arbiter.holds(owner)) {
        const core::AudioOwner resume = s_arbiter.release(owner);
        s_owner.store(core::AudioOwner::NONE, std::memory_order_release);
        s_resume_owner.store(resume, std::memory_order_release);
    }
    xSemaphoreGive(bsp_audio_owner_mutex());
}

Mp3State decode(Mp3Source* source)
{
    reset_diagnostics();
    if (!source || !bsp_audio_ready()) {
        return Mp3State::ERROR_AUDIO;
    }

    s_state.store(Mp3State::PLAYING, std::memory_order_release);
    Mp3State result = Mp3State::PLAYING;
    const uint32_t previous_rate = bsp_audio_sample_rate();
    size_t bytes_left = 0;
    uint8_t* read_ptr = s_input;
    bool amplifier_on = false;
    uint32_t consecutive_failures = 0;
    uint32_t consecutive_starves = 0;

    while (!s_stop_requested.load(std::memory_order_acquire)) {
        if (bytes_left < REFILL_THRESHOLD) {
            if (bytes_left > 0 && read_ptr != s_input) {
                memmove(s_input, read_ptr, bytes_left);
            }
            read_ptr = s_input;
            const size_t read = source->read(s_input + bytes_left,
                                             INPUT_SIZE - bytes_left);
            if (read > 0) {
                bytes_left += read;
                consecutive_starves = 0;
            } else if (source->more()) {
                if (bytes_left < 128) {
                    s_starves.fetch_add(1, std::memory_order_relaxed);
                    if (++consecutive_starves > STARVE_LIMIT) {
                        Serial.println("[mp3] source starved for 5 seconds");
                        result = Mp3State::ERROR_DECODE;
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(STARVE_WAIT_MS));
                    continue;
                }
            } else if (bytes_left < 128) {
                if (source->failed()) result = Mp3State::ERROR_OPEN;
                break;
            }
        }

        const int sync = MP3FindSyncWord(read_ptr, static_cast<int>(bytes_left));
        if (sync < 0) {
            bytes_left = 0;
            if (++consecutive_failures > 32) {
                Serial.println("[mp3] no MP3 sync word after 32 refills");
                result = Mp3State::ERROR_DECODE;
                break;
            }
            continue;
        }
        read_ptr += sync;
        bytes_left -= static_cast<size_t>(sync);

        int remaining = static_cast<int>(bytes_left);
        const int error = MP3Decode(s_decoder, &read_ptr, &remaining, s_pcm, 0);
        bytes_left = static_cast<size_t>(remaining);
        if (error != ERR_MP3_NONE) {
            if (error == ERR_MP3_INDATA_UNDERFLOW ||
                error == ERR_MP3_MAINDATA_UNDERFLOW) {
                if (!source->more()) break;
                continue;
            }
            s_bad_frames.fetch_add(1, std::memory_order_relaxed);
            if (bytes_left > 0) {
                ++read_ptr;
                --bytes_left;
            }
            if (++consecutive_failures > 64) {
                Serial.printf("[mp3] sustained decode failure (%d)\n", error);
                result = Mp3State::ERROR_DECODE;
                break;
            }
            continue;
        }
        consecutive_failures = 0;

        MP3FrameInfo info{};
        MP3GetLastFrameInfo(s_decoder, &info);
        if (info.outputSamps <= 0 || info.nChans < 1 || info.nChans > 2 ||
            info.samprate <= 0) {
            continue;
        }
        if (s_rate.load(std::memory_order_acquire) == 0) {
            s_rate.store(static_cast<uint32_t>(info.samprate),
                         std::memory_order_release);
            s_channels.store(static_cast<uint8_t>(info.nChans),
                             std::memory_order_release);
            Serial.printf("[mp3] %d Hz, %d channel(s), %d kbps\n",
                          info.samprate, info.nChans, info.bitrate / 1000);
            if (!bsp_audio_set_sample_rate(static_cast<uint32_t>(info.samprate))) {
                result = Mp3State::ERROR_AUDIO;
                break;
            }
            bsp_audio_amp(true);
            amplifier_on = true;
        }

        const size_t frame_count = static_cast<size_t>(info.outputSamps / info.nChans);
        const size_t written = info.nChans == 2
            ? bsp_audio_write_stereo(s_pcm, frame_count)
            : bsp_audio_write_mono(s_pcm, frame_count);
        if (written != frame_count) {
            Serial.printf("[mp3] I2S short write (%u/%u frames)\n",
                          static_cast<unsigned>(written),
                          static_cast<unsigned>(frame_count));
            result = Mp3State::ERROR_AUDIO;
            break;
        }
        s_frames.fetch_add(static_cast<uint32_t>(frame_count),
                           std::memory_order_relaxed);
    }

    if (amplifier_on) {
        memset(s_pcm, 0, 512 * sizeof(int16_t));
        bsp_audio_write_mono(s_pcm, 512);
        bsp_audio_amp(false);
    }
    if (previous_rate > 0 && bsp_audio_sample_rate() != previous_rate &&
        !bsp_audio_set_sample_rate(previous_rate)) {
        Serial.printf("[mp3] failed to restore %u Hz audio clock\n",
                      static_cast<unsigned>(previous_rate));
        result = Mp3State::ERROR_AUDIO;
    }

    if (result == Mp3State::PLAYING) {
        result = s_stop_requested.load(std::memory_order_acquire)
            ? Mp3State::IDLE : Mp3State::DONE;
    }
    Serial.printf("[mp3] end: %u PCM frames, %u bad frames, %u starves, state=%s\n",
                  static_cast<unsigned>(s_frames.load()),
                  static_cast<unsigned>(s_bad_frames.load()),
                  static_cast<unsigned>(s_starves.load()),
                  bsp_mp3_state_text(result));
    return result;
}

void task_entry(void*)
{
    for (;;) {
        const uint32_t requested = s_play_seq.load(std::memory_order_acquire);
        if (requested == s_done_seq.load(std::memory_order_acquire)) {
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }

        char path[sizeof(s_requested_path)]{};
        Mp3Source* source = nullptr;
        core::AudioOwner owner = core::AudioOwner::NONE;
        if (!bsp_audio_owner_mutex() ||
            xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
            Serial.println("[mp3] request mutex timeout");
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        memcpy(path, s_requested_path, sizeof(path));
        source = s_requested_source;
        owner = s_requested_owner;
        s_stop_requested.store(false, std::memory_order_release);
        xSemaphoreGive(bsp_audio_owner_mutex());

        Mp3State result = Mp3State::IDLE;
        if (s_cancel_seq.load(std::memory_order_acquire) == requested) {
            result = Mp3State::IDLE;
        } else if (source) {
            result = decode(source);
        } else if (s_file_source.open(path)) {
            result = decode(&s_file_source);
            s_file_source.close();
        } else {
            result = Mp3State::ERROR_OPEN;
        }

        s_done_seq.store(requested, std::memory_order_release);
        release_owner_if_current(requested, owner);
        if (s_play_seq.load(std::memory_order_acquire) == requested) {
            s_state.store(result, std::memory_order_release);
        }
    }
}

bool request_play(const char* path, Mp3Source* source, core::AudioOwner owner)
{
    if (owner == core::AudioOwner::NONE || (!source && (!path || path[0] == '\0')) ||
        !bsp_mp3_start()) {
        return false;
    }
    const size_t path_length = path ? strlen(path) : 0;
    if (path && path_length + 1 > sizeof(s_requested_path)) return false;
    if (!bsp_audio_owner_mutex() ||
        xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
        return false;
    }
    if (!s_arbiter.acquire(owner)) {
        xSemaphoreGive(bsp_audio_owner_mutex());
        Serial.printf("[mp3] owner %u rejected; current owner=%u\n",
                      static_cast<unsigned>(owner),
                      static_cast<unsigned>(s_owner.load()));
        return false;
    }

    s_stop_requested.store(true, std::memory_order_release);
    s_requested_source = source;
    s_requested_owner = owner;
    s_owner.store(owner, std::memory_order_release);
    s_resume_owner.store(core::AudioOwner::NONE, std::memory_order_release);
    if (path) {
        memcpy(s_requested_path, path, path_length + 1);
    } else {
        s_requested_path[0] = '\0';
    }
    s_state.store(Mp3State::STARTING, std::memory_order_release);
    s_play_seq.fetch_add(1, std::memory_order_acq_rel);
    xSemaphoreGive(bsp_audio_owner_mutex());
    return true;
}

}  // namespace

bool bsp_mp3_start(void)
{
    if (s_task) return true;
    if (!bsp_audio_owner_mutex()) {
        Serial.println("[mp3] shared audio-owner mutex unavailable");
        return false;
    }
    s_decoder = MP3InitDecoder();
    if (!s_decoder) {
        Serial.println("[mp3] MP3InitDecoder failed");
        return false;
    }
    TaskHandle_t task = nullptr;
    if (xTaskCreatePinnedToCore(task_entry, "mp3_decode", 8192, nullptr, 2,
                                &task, 0) != pdPASS || !task) {
        Serial.println("[mp3] decoder task creation failed");
        MP3FreeDecoder(s_decoder);
        s_decoder = nullptr;
        return false;
    }
    s_task = task;
    return true;
}

bool bsp_mp3_play(const char* path, core::AudioOwner owner)
{
    return request_play(path, nullptr, owner);
}

bool bsp_mp3_play_source(Mp3Source* source, core::AudioOwner owner)
{
    return request_play(nullptr, source, owner);
}

bool bsp_mp3_stop(core::AudioOwner owner)
{
    if (!bsp_audio_owner_mutex() ||
        xSemaphoreTake(bsp_audio_owner_mutex(), pdMS_TO_TICKS(100)) != pdTRUE) {
        return false;
    }
    if (!s_arbiter.holds(owner)) {
        xSemaphoreGive(bsp_audio_owner_mutex());
        return false;
    }
    s_stop_requested.store(true, std::memory_order_release);
    s_cancel_seq.store(s_play_seq.load(std::memory_order_acquire),
                       std::memory_order_release);
    const Mp3State state = s_state.load(std::memory_order_acquire);
    if (state != Mp3State::STARTING && state != Mp3State::PLAYING) {
        const core::AudioOwner resume = s_arbiter.release(owner);
        s_owner.store(core::AudioOwner::NONE, std::memory_order_release);
        s_resume_owner.store(resume, std::memory_order_release);
        s_state.store(Mp3State::IDLE, std::memory_order_release);
    }
    xSemaphoreGive(bsp_audio_owner_mutex());
    return true;
}

Mp3State bsp_mp3_state(void) { return s_state.load(std::memory_order_acquire); }
core::AudioOwner bsp_mp3_owner(void) { return s_owner.load(std::memory_order_acquire); }

core::AudioOwner bsp_mp3_take_resume_owner(void)
{
    return s_resume_owner.exchange(core::AudioOwner::NONE,
                                   std::memory_order_acq_rel);
}

uint32_t bsp_mp3_frames_decoded(void) { return s_frames.load(std::memory_order_acquire); }
uint32_t bsp_mp3_sample_rate(void) { return s_rate.load(std::memory_order_acquire); }
uint8_t bsp_mp3_channels(void) { return s_channels.load(std::memory_order_acquire); }
uint32_t bsp_mp3_bad_frames(void) { return s_bad_frames.load(std::memory_order_acquire); }
uint32_t bsp_mp3_starves(void) { return s_starves.load(std::memory_order_acquire); }

const char* bsp_mp3_state_text(Mp3State state)
{
    switch (state) {
        case Mp3State::IDLE: return "idle";
        case Mp3State::STARTING: return "starting";
        case Mp3State::PLAYING: return "playing";
        case Mp3State::DONE: return "done";
        case Mp3State::ERROR_OPEN: return "open error";
        case Mp3State::ERROR_DECODE: return "decode error";
        case Mp3State::ERROR_AUDIO: return "audio error";
        default: return "unknown";
    }
}
