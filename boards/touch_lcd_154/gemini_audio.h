// Microphone and speaker for Gemini on the ESP32-S3-Touch-LCD-1.54.
//
// ES8311 (speaker) and ES7210 (microphones) share one full-duplex I2S port
// that the board installs once at boot (audio.cpp) and that is never torn
// down here. While Gemini is open it owns the audio output through the one
// arbiter every player uses (audio_owner.h, VOICE_TTS), and the port runs at
// 16 kHz both ways: the microphone is sent as is, the 24 kHz reply is
// resampled on the way out. Half duplex: the amplifier is off while
// recording, the microphone is not read while playing.
#pragma once
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>

#include "gemini/ports.h"
#include "gemini/resampler.h"
#include "gemini/sample_ring.h"

namespace gemini {

class BoardAudio : public AudioPort {
public:
    static constexpr uint32_t kRate            = 16000;
    static constexpr std::size_t kChunk        = 256;  // 16 ms at 16 kHz, one DMA buffer
    static constexpr std::size_t kPrebuffer    = 24000 / 4;  // 250 ms of reply audio
    static constexpr uint32_t kOwnerWaitMs     = 1500;
    static constexpr uint32_t kStackBytes      = 4096;

    explicit BoardAudio(SampleRing& ring) : _ring(ring)
    {
    }
    ~BoardAudio() override
    {
        stop();
    }

    /// Takes the audio output (stopping Radio/Music if they play) and starts
    /// the audio task. False if the output could not be had: Gemini then
    /// works with text only.
    bool start();
    /// Gives the output back, amplifier off. Radio/Music are not resumed.
    void stop();
    bool started() const
    {
        return _task != nullptr;
    }

    uint32_t startCapture() override;
    uint32_t captured() const override
    {
        return _captured;
    }
    bool overflowed() const override
    {
        return _overflowed;
    }
    void stopCapture() override;
    uint32_t startPlayback() override;
    void finishPlayback() override
    {
        _finishing = true;
    }
    bool playing() const override
    {
        return _sounding;
    }
    bool finished() const override
    {
        return _mode == Mode::Idle;
    }
    void halt() override;

    /// Loudest recent microphone sample, 0..32767.
    int level() const
    {
        return _level;
    }
    uint32_t underruns() const
    {
        return _underruns;
    }

private:
    enum class Mode : uint8_t { Idle, Capture, Playback, Quit };

    SampleRing& _ring;
    Resampler24To16 _resampler;
    TaskHandle_t _task = nullptr;
    bool _owner        = false;
    std::atomic<Mode> _mode{Mode::Idle};
    std::atomic<bool> _finishing{false};
    std::atomic<bool> _overflowed{false};
    std::atomic<bool> _sounding{false};
    std::atomic<bool> _quit_done{false};
    std::atomic<uint32_t> _captured{0};
    std::atomic<int> _level{0};
    std::atomic<uint32_t> _underruns{0};
    uint32_t _epoch = 0;
    int16_t _in[kChunk * 3 / 2];
    int16_t _out[kChunk + 4];

    bool acquireOutput();
    void releaseOutput();
    void begin(Mode mode);
    void waitIdle();
    void run();
    void capture();
    bool keep(const int16_t* samples, std::size_t count);
    void play();
};

}  // namespace gemini
