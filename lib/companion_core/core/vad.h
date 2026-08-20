#ifndef CORE_VAD_H
#define CORE_VAD_H

#include <cstdint>
#include <cstddef>
#include <cstdlib>

namespace core {

enum class VadState : uint8_t {
    WAITING = 0,
    SPEAKING,
    DONE
};

// Zero-allocation Voice Activity Detector using Short-Time Energy (STE)
class Vad {
public:
    static constexpr size_t FRAME_SIZE = 320; // 20ms @ 16kHz (320 samples = 640 bytes)

    explicit Vad(uint16_t energyThreshold = 1500)
        : m_energyThresh(energyThreshold) {}

    void setEnergyThreshold(uint16_t thresh) { m_energyThresh = thresh; }
    uint16_t getEnergyThreshold() const { return m_energyThresh; }

    void reset() {
        m_state = VadState::WAITING;
        m_speakingFrames = 0;
        m_silenceFrames = 0;
        m_totalFrames = 0;
    }

    // Process a 20ms frame of 16kHz mono 16-bit PCM.
    VadState processFrame(const int16_t* samples, size_t count) {
        if (m_state == VadState::DONE || samples == nullptr || count == 0) {
            return m_state;
        }

        m_totalFrames++;
        // Hard limit: 15 seconds = 750 frames of 20ms
        if (m_totalFrames >= 750) {
            m_state = VadState::DONE;
            return m_state;
        }

        uint64_t sumEnergy = 0;
        for (size_t i = 0; i < count; ++i) {
            int32_t val = samples[i];
            sumEnergy += static_cast<uint64_t>(abs(val));
        }
        uint32_t avgEnergy = static_cast<uint32_t>(sumEnergy / count);

        bool isSpeech = (avgEnergy >= m_energyThresh);

        switch (m_state) {
            case VadState::WAITING:
                if (isSpeech) {
                    m_speakingFrames++;
                    if (m_speakingFrames >= 3) { // 60ms speech trigger
                        m_state = VadState::SPEAKING;
                        m_silenceFrames = 0;
                    }
                } else {
                    m_speakingFrames = 0;
                }
                break;

            case VadState::SPEAKING:
                if (isSpeech) {
                    m_silenceFrames = 0;
                } else {
                    m_silenceFrames++;
                    // 800ms silence threshold = 40 frames of 20ms
                    if (m_silenceFrames >= 40) {
                        m_state = VadState::DONE;
                    }
                }
                break;

            case VadState::DONE:
                break;
        }

        return m_state;
    }

    VadState state() const { return m_state; }

private:
    uint16_t m_energyThresh{1500};
    VadState m_state{VadState::WAITING};
    uint32_t m_speakingFrames{0};
    uint32_t m_silenceFrames{0};
    uint32_t m_totalFrames{0};
};

} // namespace core

#endif // CORE_VAD_H
