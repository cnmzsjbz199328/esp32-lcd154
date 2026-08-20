#include "apps/net_diag/app_net_diag.h"

namespace apps {

void NetDiagApp::onEnter() {
    m_selectedIndex = 0;
    requestRun();

#if !defined(ARDUINO)
    // Host build: nothing services the request, so fill canned values instead.
    // Same setter the platform layer uses, so the desktop simulator shows a real
    // layout without this file ever learning what a socket is.
    setItemResult(ITEM_WIFI,     DiagStatus::OK, "192.168.1.100 (Host)");
    setItemResult(ITEM_GATEWAY,  DiagStatus::OK, "GW: 192.168.1.1");
    setItemResult(ITEM_WORKER,   DiagStatus::OK, "HTTP 200 OK");
    setItemResult(ITEM_VOICE_WS, DiagStatus::SKIPPED, "UNVERIFIED");
    setItemResult(ITEM_AUDIO,    DiagStatus::IDLE, "N/A on host");
    consumeRunRequest();
#endif
}

void NetDiagApp::onExit() {}

void NetDiagApp::onUpdate(float deltaTime) {
    (void)deltaTime;
}

void NetDiagApp::onIntent(const core::Intent& intent) {
    if (intent.type == core::IntentType::SWIPE_DOWN) {
        m_selectedIndex = (m_selectedIndex + 1) % ITEM_COUNT;
    } else if (intent.type == core::IntentType::BUTTON_CLICK || intent.type == core::IntentType::TAP) {
        requestRun();
    }
}

void NetDiagApp::onRender(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.fillScreen(core::Color565::DARK_BG);

    canvas.drawCyberCard(10, 8, 220, 224,
                         m_isRunning
                             ? (canvas.compactUi() ? "NET RUN" : "NET DIAG [RUNNING]")
                             : (canvas.compactUi() ? "NET DIAG" : "NET DIAGNOSTICS"),
                         core::Color565::CYBER_BLUE);

    // Five rows between the card title and the footer hint at y=212: 32 + 5*35
    // lands on 207, so the last row still clears the hint.
    const float LIST_TOP = 32.0f;
    const float ROW_H    = 35.0f;
    const float ROW_BOX  = 31.0f;

    for (uint8_t i = 0; i < ITEM_COUNT; ++i) {
        const float dy = LIST_TOP + static_cast<float>(i) * ROW_H;
        const int16_t y = vp.y(dy);
        const bool selected = (i == m_selectedIndex);

        uint16_t statusColor = core::Color565::TEXT_MUTED;
        const char* statusStr = "WAIT";
        switch (m_items[i].status) {
            case DiagStatus::OK:      statusColor = core::Color565::CYBER_GREEN;  statusStr = "PASS"; break;
            case DiagStatus::FAILED:  statusColor = core::Color565::CYBER_RED;    statusStr = "FAIL"; break;
            case DiagStatus::TESTING: statusColor = core::Color565::CYBER_ORANGE; statusStr = "TEST"; break;
            case DiagStatus::SKIPPED: statusColor = core::Color565::TEXT_MUTED;   statusStr = "N/A"; break;
            default: break;
        }

        if (canvas.compactUi()) {
            canvas.fillRect(vp.x(16), y, vp.px(208.0f), vp.px(ROW_BOX),
                            selected ? core::Color565::CARD_BORDER : core::Color565::CARD_BG);
            canvas.drawRect(vp.x(16), y, vp.px(208.0f), vp.px(ROW_BOX),
                            selected ? core::Color565::CYBER_BLUE : core::Color565::CARD_BORDER);
        } else {
            canvas.fillRoundRect(vp.x(16), y, vp.px(208.0f), vp.px(ROW_BOX), vp.px(4.0f),
                                 selected ? core::Color565::CARD_BORDER : core::Color565::CARD_BG);
            canvas.drawRoundRect(vp.x(16), y, vp.px(208.0f), vp.px(ROW_BOX), vp.px(4.0f),
                                 selected ? core::Color565::CYBER_BLUE : core::Color565::CARD_BORDER);
        }

        canvas.text(22.0f, dy + 3.0f, m_items[i].name,
                    selected ? core::Color565::WHITE : core::Color565::CYBER_BLUE, 1);
        canvas.textRight(216.0f, dy + 3.0f, statusStr, statusColor, 1);
        canvas.text(22.0f, dy + 17.0f, m_items[i].detail, core::Color565::TEXT_MUTED, 1);
    }

    canvas.text(20.0f, 212.0f,
                canvas.compactUi() ? "KEY2 NEXT  KEY3 TEST" : "[KEY2:NEXT  KEY3:RETEST]",
                core::Color565::CYBER_ORANGE, 1);
}

} // namespace apps
