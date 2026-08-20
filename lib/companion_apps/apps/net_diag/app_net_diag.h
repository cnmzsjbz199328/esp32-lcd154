#ifndef APPS_NET_DIAG_APP_H
#define APPS_NET_DIAG_APP_H

#include "apps/iapp.h"
#include "core/types.h"
#include "core/network_state.h"

namespace apps {

enum class DiagStatus : uint8_t {
    IDLE = 0,
    TESTING,
    OK,
    FAILED,
    SKIPPED
};

struct DiagItem {
    const char* name;
    DiagStatus status;
    char detail[64];
};

/**
 * @brief Sub-application showing the state of every hop the firmware depends on.
 *
 * Owns the report and nothing else. Probing is real network I/O â€” a TLS handshake
 * alone outlasts the 16ms render budget many times over â€” so it runs on
 * net::DiagTask and the answers are pushed back in through setItemResult(), the
 * same way RadioApp is driven by net::RadioTask. The app itself never touches
 * WiFi, HTTPClient or the audio driver.
 */
class NetDiagApp : public IApp {
public:
    NetDiagApp() = default;
    ~NetDiagApp() override = default;

    void onEnter() override;
    void onUpdate(float deltaTime) override;
    void onRender(render::GfxCanvas& canvas) override;
    void onIntent(const core::Intent& intent) override;
    void onExit() override;

    void setLinkState(core::LinkState state, uint8_t signalBars) {
        m_linkState = state;
        m_signalBars = signalBars;
    }

    // Row order. The platform layer indexes results by these, so the two sides
    // cannot drift apart silently.
    enum Item : uint8_t {
        ITEM_WIFI = 0,
        ITEM_GATEWAY,
        ITEM_WORKER,
        ITEM_VOICE_WS,
        ITEM_AUDIO,
        ITEM_COUNT
    };

    // Rows the network task owns. ITEM_AUDIO is filled straight from the board's
    // codec state instead, so it sits deliberately outside this range.
    static constexpr uint8_t NET_ITEM_COUNT = ITEM_AUDIO;

    // --- Driven by user intent ---

    // Ask for a fresh sweep. Only raises a flag; the platform layer decides when
    // it can afford to act on it.
    void requestRun() { m_runRequested = true; }

    // --- Driven by the platform layer ---

    // True once per requestRun(). Clears the flag, so holding the button cannot
    // queue a second sweep behind the first.
    bool consumeRunRequest() {
        const bool pending = m_runRequested;
        m_runRequested = false;
        return pending;
    }

    void setItemTesting(uint8_t index) {
        if (index >= ITEM_COUNT) return;
        m_items[index].status = DiagStatus::TESTING;
        setDetail(index, "Testing...");
    }

    void setItemResult(uint8_t index, DiagStatus status, const char* detail) {
        if (index >= ITEM_COUNT) return;
        m_items[index].status = status;
        setDetail(index, detail);
    }

    // True between dispatching a sweep and its results landing.
    void setRunning(bool running) { m_isRunning = running; }
    bool isRunning() const { return m_isRunning; }

    DiagStatus itemStatus(uint8_t index) const {
        return (index < ITEM_COUNT) ? m_items[index].status : DiagStatus::IDLE;
    }
    const char* itemDetail(uint8_t index) const {
        return (index < ITEM_COUNT) ? m_items[index].detail : "";
    }

private:
    // Truncates rather than overflowing: details are built from IP strings and
    // library error text whose length we do not control.
    void setDetail(uint8_t index, const char* detail) {
        char* dst = m_items[index].detail;
        const size_t cap = sizeof(m_items[index].detail);
        if (detail == nullptr) { dst[0] = '\0'; return; }
        size_t i = 0;
        for (; i + 1 < cap && detail[i] != '\0'; ++i) dst[i] = detail[i];
        dst[i] = '\0';
    }

    core::LinkState m_linkState{core::LinkState::DISCONNECTED};
    uint8_t         m_signalBars{0};
    uint8_t         m_selectedIndex{0};
    bool            m_isRunning{false};
    bool            m_runRequested{false};

    DiagItem m_items[ITEM_COUNT] = {
        {"1. WiFi Link",    DiagStatus::IDLE, "Not started"},
        {"2. Gateway",      DiagStatus::IDLE, "Not started"},
        {"3. Radio Worker", DiagStatus::IDLE, "Not started"},
        {"4. Voice WS",     DiagStatus::IDLE, "Not started"},
        {"5. Audio Codec",  DiagStatus::IDLE, "Not started"}
    };
};

} // namespace apps

#endif // APPS_NET_DIAG_APP_H
