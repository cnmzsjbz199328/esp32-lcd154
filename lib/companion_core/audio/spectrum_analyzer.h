#pragma once

#include <cmath>
#include <stddef.h>
#include <stdint.h>

#include "core/radio_preset.h"

namespace audio {

class SpectrumAnalyzer {
public:
    static constexpr uint8_t BANDS = core::SPECTRUM_BANDS;
    void init(uint32_t sample_rate) {
        m_sample_rate = sample_rate == 0 ? 44100 : sample_rate;
        const float ratio = 10000.0f / 60.0f;
        for (uint8_t i = 0; i < BANDS; ++i) {
            const float t = BANDS == 1 ? 0.0f : static_cast<float>(i) / (BANDS - 1);
            const float hz = 60.0f * powf(ratio, t);
            m_coeff[i] = 2.0f * cosf(2.0f * 3.14159265358979f * hz / m_sample_rate);
        }
        for (uint8_t i = 0; i < BANDS; ++i) m_bands[i] = 0.0f;
        m_ready = true;
    }
    bool ready() const { return m_ready; }
    float band(uint8_t i) const { return i < BANDS ? m_bands[i] : 0.0f; }
    void process(const int16_t* samples, size_t count, float dt) {
        if (!m_ready || !samples || count == 0) return;
        float k = 10.0f * dt;
        if (k < 0.0f) k = 0.0f;
        if (k > 1.0f) k = 1.0f;
        for (uint8_t b = 0; b < BANDS; ++b) {
            float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f;
            for (size_t n = 0; n < count; ++n) {
                s0 = static_cast<float>(samples[n]) / 32768.0f + m_coeff[b] * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            float power = s1 * s1 + s2 * s2 - m_coeff[b] * s1 * s2;
            if (power < 0.0f) power = 0.0f;
            float value = sqrtf(power) / static_cast<float>(count);
            value = value > 1e-6f ? (20.0f * log10f(value) + 48.0f) / 48.0f : 0.0f;
            if (value < 0.0f) value = 0.0f;
            if (value > 1.0f) value = 1.0f;
            m_bands[b] += (value - m_bands[b]) * k;
        }
    }
    void decay(float dt) {
        float k = 6.0f * dt;
        if (k > 1.0f) k = 1.0f;
        for (uint8_t i = 0; i < BANDS; ++i) {
            m_bands[i] -= m_bands[i] * k;
            if (m_bands[i] < 0.01f) m_bands[i] = 0.0f;
        }
    }

private:
    uint32_t m_sample_rate{44100};
    bool m_ready{false};
    float m_coeff[BANDS]{};
    float m_bands[BANDS]{};
};

}  // namespace audio
