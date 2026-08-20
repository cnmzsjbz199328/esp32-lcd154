#include "apps/reminder/app_reminder.h"
#include <cstdio>

namespace apps {

void ReminderApp::onEnter() {
    m_selectedIndex = 0;
}

void ReminderApp::onUpdate(float deltaTime) {
    if (m_ringTimer > 0.0f) {
        m_ringTimer -= deltaTime;
        if (m_ringTimer <= 0.0f) {
            m_ringingIndex = -1;
            m_ringTimer = 0.0f;
        }
    }
}

void ReminderApp::onExit() {}

void ReminderApp::onIntent(const core::Intent& intent) {
    if (m_reminderMgr.count() == 0) return;

    if (intent.type == core::IntentType::SWIPE_DOWN || intent.type == core::IntentType::BUTTON_CLICK) {
        m_selectedIndex = static_cast<uint8_t>((m_selectedIndex + 1) % m_reminderMgr.count());
    } else if (intent.type == core::IntentType::SWIPE_UP) {
        m_selectedIndex = static_cast<uint8_t>(
            (m_selectedIndex == 0) ? (m_reminderMgr.count() - 1) : (m_selectedIndex - 1));
    } else if (intent.type == core::IntentType::TAP) {
        m_reminderMgr.toggle(m_reminderMgr.at(m_selectedIndex).id);
    }
}

void ReminderApp::onRender(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.drawCyberBackground(0.0f);
    canvas.drawCyberCard(12, 10, 216, 220,
                         canvas.compactUi() ? "REMINDERS" : "DAILY REMINDERS",
                         core::Color565::CYBER_BLUE);

    if (m_reminderMgr.count() == 0) {
        canvas.text(24, 80, "NO REMINDERS", core::Color565::TEXT_MUTED, 1);
        canvas.text(24, 110, canvas.compactUi() ? "SAY REMIND ME" : "SAY \"REMIND ME...\"",
                    core::Color565::CYBER_BLUE, 1);
        canvas.text(24, 212, canvas.compactUi() ? "VOICE" : "[VOICE CONTROL]",
                    core::Color565::TEXT_MUTED, 1);
        return;
    }

    const float ROW_H = 40.0f;
    const float LIST_TOP = 44.0f;
    const size_t maxRows = static_cast<size_t>((206.0f - LIST_TOP) / ROW_H);

    for (size_t i = 0; i < m_reminderMgr.count() && i < maxRows; ++i) {
        const auto& item = m_reminderMgr.at(i);
        float dy = LIST_TOP + static_cast<float>(i) * ROW_H;
        int16_t y = vp.y(dy);

        uint16_t cardBg = (static_cast<int>(i) == m_ringingIndex) ? core::Color565::CYBER_ORANGE
                        : (i == m_selectedIndex) ? core::Color565::CARD_BORDER
                        : core::Color565::CARD_BG;

        canvas.fillRoundRect(vp.x(20), y, vp.px(200.0f), vp.px(34.0f), vp.px(4.0f), cardBg);

        char timeBuf[12];
        std::snprintf(timeBuf, sizeof(timeBuf), "%02u:%02u", item.hour, item.minute);
        canvas.text(28, dy + 10.0f, timeBuf, core::Color565::CYBER_BLUE, 1);

        uint16_t titleColor = item.enabled ? core::Color565::WHITE : core::Color565::TEXT_MUTED;
        canvas.text(80, dy + 10.0f, item.title, titleColor, 1);

        uint16_t statusColor = item.enabled ? core::Color565::CYBER_GREEN : core::Color565::CYBER_RED;
        canvas.fillCircle(vp.x(204), vp.y(dy + 17.0f), vp.px(4.0f), statusColor);
    }

    canvas.text(24, 212, canvas.compactUi() ? "TAP TOGGLE" : "[TAP TO TOGGLE]",
                core::Color565::TEXT_MUTED, 1);
}

} // namespace apps
