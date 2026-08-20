#ifndef CORE_NETWORK_STATE_H
#define CORE_NETWORK_STATE_H

#include <cstdint>
#include "core/retry_policy.h"

namespace core {

enum class LinkState : uint8_t {
    DISCONNECTED = 0,
    CONNECTING,
    CONNECTED,
    FAILED
};

// Board-agnostic WiFi link state. The platform layer drives the transitions; the
// UI only reads. Kept in core/ with no Arduino types so the whole reconnect policy
// is testable on the host, which is the part most likely to be wrong.
class NetworkManager {
public:
    static constexpr float CONNECT_TIMEOUT_S = 20.0f;

    LinkState getState() const { return m_state; }
    bool isConnected() const { return m_state == LinkState::CONNECTED; }

    void beginConnect() {
        m_state = LinkState::CONNECTING;
        m_stateTime = 0.0f;
    }

    void onConnected() {
        m_state = LinkState::CONNECTED;
        m_stateTime = 0.0f;
        m_retry.reset();
    }

    void onFailed() {
        m_state = LinkState::FAILED;
        m_stateTime = 0.0f;
        m_retry.recordFailure();
    }

    void onDisconnected() {
        // A link that drops after being up is a failure for backoff purposes:
        // otherwise a flapping AP is reconnected against with no delay at all.
        if (m_state == LinkState::CONNECTED) {
            onFailed();
        } else {
            m_state = LinkState::DISCONNECTED;
            m_stateTime = 0.0f;
        }
    }

    void update(float deltaTime) {
        m_stateTime += deltaTime;
        if (m_stateTime > 100000.0f) m_stateTime = 100000.0f;

        if (m_state == LinkState::FAILED) {
            m_retry.tick(deltaTime);
        }
        // A join that never completes must not sit on CONNECTING forever.
        if (m_state == LinkState::CONNECTING && m_stateTime >= CONNECT_TIMEOUT_S) {
            onFailed();
        }
    }

    bool shouldRetry() const { return m_state == LinkState::FAILED && m_retry.ready(); }
    float retryDelaySeconds() const { return m_retry.delaySeconds(); }
    uint8_t failedAttempts() const { return m_retry.attempts(); }

    // Raw dBm from the radio, for the dashboard signal icon. 0 means "unknown".
    void setRssi(int8_t rssi) { m_rssi = rssi; }
    int8_t getRssi() const { return m_rssi; }

    // 0-4 bars. Thresholds are the usual WiFi ones; anything below -85 dBm is
    // effectively unusable for a continuous audio stream.
    uint8_t signalBars() const {
        if (m_state != LinkState::CONNECTED || m_rssi == 0) return 0;
        if (m_rssi >= -55) return 4;
        if (m_rssi >= -65) return 3;
        if (m_rssi >= -75) return 2;
        if (m_rssi >= -85) return 1;
        return 0;
    }

private:
    LinkState   m_state{LinkState::DISCONNECTED};
    float       m_stateTime{0.0f};
    int8_t      m_rssi{0};
    RetryPolicy m_retry{1.0f, 30.0f};
};

} // namespace core

#endif // CORE_NETWORK_STATE_H
