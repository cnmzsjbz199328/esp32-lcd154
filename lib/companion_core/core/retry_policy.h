#ifndef CORE_RETRY_POLICY_H
#define CORE_RETRY_POLICY_H

#include <cstdint>

namespace core {

// Capped exponential backoff, shared by anything that reconnects (the radio
// stream, the WiFi link). Holds no timers of its own: the owner feeds it elapsed
// time, so it stays host-testable with no clock attached.
class RetryPolicy {
public:
    RetryPolicy() = default;
    RetryPolicy(float firstDelayS, float maxDelayS)
        : m_firstDelayS(firstDelayS), m_maxDelayS(maxDelayS) {}

    void reset() {
        m_attempts = 0;
        m_elapsedS = 0.0f;
    }

    // Call when an attempt fails. Starts the clock on the next backoff window.
    void recordFailure() {
        if (m_attempts < 255) m_attempts++;
        m_elapsedS = 0.0f;
    }

    void tick(float deltaTime) {
        m_elapsedS += deltaTime;
        // Saturate rather than wrap: an unreachable station left overnight must
        // not roll over into "retry immediately, forever".
        if (m_elapsedS > 100000.0f) m_elapsedS = 100000.0f;
    }

    uint8_t attempts() const { return m_attempts; }
    float elapsed() const { return m_elapsedS; }

    // 1s, 2s, 4s ... capped. Zero attempts means nothing has failed yet.
    float delaySeconds() const {
        if (m_attempts == 0) return 0.0f;
        float delay = m_firstDelayS;
        for (uint8_t i = 1; i < m_attempts && delay < m_maxDelayS; ++i) {
            delay *= 2.0f;
        }
        return (delay > m_maxDelayS) ? m_maxDelayS : delay;
    }

    bool ready() const { return m_attempts > 0 && m_elapsedS >= delaySeconds(); }
    float remainingSeconds() const {
        const float left = delaySeconds() - m_elapsedS;
        return left > 0.0f ? left : 0.0f;
    }

private:
    float   m_firstDelayS{1.0f};
    float   m_maxDelayS{30.0f};
    uint8_t m_attempts{0};
    float   m_elapsedS{0.0f};
};

} // namespace core

#endif // CORE_RETRY_POLICY_H
