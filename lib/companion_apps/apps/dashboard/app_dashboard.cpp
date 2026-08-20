#include "apps/dashboard/app_dashboard.h"
#include "core/constants.h"
#include <cmath>
#include <cstdio>

namespace apps {

DashboardApp::DashboardApp() = default;

void DashboardApp::onEnter() {
    m_status.currentCardIndex = 0;
    m_animPulse = 0.0f;
}

void DashboardApp::onUpdate(float deltaTime) {
    m_timeMgr.update(deltaTime);
    m_status.updateSimulation(deltaTime, m_timeMgr.getUptimeSeconds());

    m_animPulse += deltaTime * 2.0f;
    if (m_animPulse > static_cast<float>(core::TWO_PI)) {
        m_animPulse -= static_cast<float>(core::TWO_PI);
    }
}

void DashboardApp::onExit() {
}

void DashboardApp::onIntent(const core::Intent& intent) {
    if (intent.type == core::IntentType::SWIPE_DOWN || intent.type == core::IntentType::SWIPE_LEFT || intent.type == core::IntentType::BUTTON_CLICK) {
        m_status.currentCardIndex = (m_status.currentCardIndex + 1) % m_status.totalCards;
    } else if (intent.type == core::IntentType::SWIPE_RIGHT) {
        if (m_status.currentCardIndex == 0) {
            m_status.currentCardIndex = m_status.totalCards - 1;
        } else {
            m_status.currentCardIndex--;
        }
    } else if (intent.type == core::IntentType::TAP) {
        // Tap cycles card if tapped near bottom dot area or card header
        if (intent.y > 200) {
            m_status.currentCardIndex = (m_status.currentCardIndex + 1) % m_status.totalCards;
        }
    }
}

void DashboardApp::onRender(render::GfxCanvas& canvas) {
    // Draw base Cyber Grid Background
    canvas.drawCyberBackground(m_timeMgr.getUptimeSeconds());

    // Top Status Header (Battery, WiFi, System Status)
    renderHeader(canvas);

    // Active Card View
    switch (m_status.currentCardIndex) {
        case 0: renderClockCard(canvas); break;
        case 1: renderTelemetryCard(canvas); break;
        case 2: renderWeatherCard(canvas); break;
        case 3: renderLauncherCard(canvas); break;
        default: renderClockCard(canvas); break;
    }

    // Bottom Navigation Dots
    renderCardDots(canvas);
}

void DashboardApp::renderHeader(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    // Top Bar: WiFi & Battery. Reflects the real link now, including the states
    // between "off" and "connected" that the old boolean could not express.
    uint16_t wifiColor = core::Color565::TEXT_MUTED;
    const char* wifiLabel = "WIFI --";
    switch (m_linkState) {
        case core::LinkState::CONNECTED:
            wifiColor = core::Color565::CYBER_BLUE;
            // Signal strength as bars, so a weak link that will stutter is visible
            // before the audio starts dropping out.
            switch (m_signalBars) {
                case 4:  wifiLabel = "WIFI ||||"; break;
                case 3:  wifiLabel = "WIFI |||";  break;
                case 2:  wifiLabel = "WIFI ||";   break;
                case 1:  wifiLabel = "WIFI |";    wifiColor = core::Color565::CYBER_ORANGE; break;
                default: wifiLabel = "WIFI ?";    wifiColor = core::Color565::CYBER_ORANGE; break;
            }
            break;
        case core::LinkState::CONNECTING:
            wifiColor = core::Color565::CYBER_ORANGE;
            wifiLabel = "WIFI ...";
            break;
        case core::LinkState::FAILED:
            wifiColor = core::Color565::CYBER_RED;
            wifiLabel = "WIFI X";
            break;
        case core::LinkState::DISCONNECTED:
        default:
            break;
    }
    canvas.text(12,8, wifiLabel, wifiColor, 1);

    char battBuf[16];
    std::snprintf(battBuf, sizeof(battBuf), "%d%%", m_status.batteryPercent);
    uint16_t battColor = (m_status.batteryPercent > 20) ? core::Color565::CYBER_GREEN : core::Color565::CYBER_RED;
    // Right-anchored: a fixed left anchor picked against 240px lands 6px from
    // the edge of a 128px panel and clips the "100%" case.
    canvas.textRight(228, 8, battBuf, battColor, 1);
}

void DashboardApp::renderCardDots(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    for (uint8_t i = 0; i < m_status.totalCards; ++i) {
        int16_t x = vp.x(96.0f + static_cast<float>(i) * 16.0f);
        int16_t y = vp.y(224.0f);
        if (i == m_status.currentCardIndex) {
            canvas.fillCircle(x, y, vp.px(4.0f), core::Color565::CYBER_BLUE);
        } else {
            canvas.drawCircle(x, y, vp.px(3.0f), core::Color565::CARD_BORDER);
        }
    }
}

void DashboardApp::renderClockCard(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    // Main Card Frame
    canvas.drawCyberCard(12, 28, 216, 184,
                         canvas.compactUi() ? "TIME" : "DESK CHRONO",
                         core::Color565::CYBER_BLUE);

    // Time String HH:MM:SS â€” const char* from pre-built cache, zero allocation
    if (m_timeMgr.isSynced()) {
        canvas.text(36,80, m_timeMgr.getFormattedTime(), core::Color565::CYBER_BLUE, 2);

        // Date & Weekday Badge â€” combined buffer, zero allocation
        char dateBuf[24];
        if (canvas.compactUi()) {
            std::snprintf(dateBuf, sizeof(dateBuf), "%s", m_timeMgr.getFormattedDate());
        } else {
            std::snprintf(dateBuf, sizeof(dateBuf), "%s [%s]",
                          m_timeMgr.getFormattedDate(), m_timeMgr.getWeekdayStr());
        }
        canvas.text(36,120, dateBuf, core::Color565::WHITE, 1);
    } else {
        canvas.text(36,80, "--:--:--", core::Color565::TEXT_MUTED, 2);
        canvas.text(36,120, "NO TIME SYNC", core::Color565::CYBER_ORANGE, 1);
    }

    // Pulse Neon Indicator Ring / Bar
    float pulseGlow = (std::sin(m_animPulse) + 1.0f) * 0.5f;
    uint16_t pulseColor = (pulseGlow > 0.5f) ? core::Color565::CYBER_PURPLE : core::Color565::CYBER_BLUE;
    canvas.drawRect(vp.x(24), vp.y(155), vp.px(192.0f), vp.px(4.0f), pulseColor);
    canvas.fillRect(vp.x(24), vp.y(155), vp.px(192.0f * pulseGlow), vp.px(4.0f), core::Color565::CYBER_BLUE);
}

void DashboardApp::renderTelemetryCard(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.drawCyberCard(12, 28, 216, 184,
                         canvas.compactUi() ? "SYSTEM" : "TELEMETRY",
                         core::Color565::CYBER_PURPLE);

    // Render Load Gauge Bar
    char cpuBuf[32];
    std::snprintf(cpuBuf, sizeof(cpuBuf), canvas.compactUi() ? "LOAD %.1f%%" : "RENDER LOAD: %.1f%%",
                  m_status.cpuUsagePercent);
    canvas.text(24,60, cpuBuf, core::Color565::WHITE, 1);

    canvas.drawRect(vp.x(24), vp.y(76), vp.px(164.0f), vp.px(10.0f), core::Color565::CARD_BORDER);
    uint16_t cpuColor = (m_status.cpuUsagePercent > 80.0f) ? core::Color565::CYBER_RED : core::Color565::CYBER_GREEN;
    canvas.fillRect(vp.x(26), vp.y(78),
                    vp.px((m_status.cpuUsagePercent / 100.0f) * 160.0f), vp.px(6.0f), cpuColor);

    // RAM Free Status
    uint32_t freeKb = m_status.freeRamBytes / 1024;
    char ramBuf[32];
    std::snprintf(ramBuf, sizeof(ramBuf), canvas.compactUi() ? "RAM %u KB" : "FREE RAM: %u KB", freeKb);
    canvas.text(24,105, ramBuf, core::Color565::WHITE, 1);

    float ramRatio = static_cast<float>(m_status.freeRamBytes) / static_cast<float>(m_status.totalRamBytes);
    canvas.drawRect(vp.x(24), vp.y(121), vp.px(164.0f), vp.px(10.0f), core::Color565::CARD_BORDER);
    canvas.fillRect(vp.x(26), vp.y(123), vp.px(ramRatio * 160.0f), vp.px(6.0f), core::Color565::CYBER_BLUE);

    // Uptime
    char upBuf[32];
    std::snprintf(upBuf, sizeof(upBuf), canvas.compactUi() ? "UP %.0fs" : "UPTIME: %.0f s",
                  m_timeMgr.getUptimeSeconds());
    canvas.text(24,150, upBuf, core::Color565::TEXT_MUTED, 1);
}

void DashboardApp::renderWeatherCard(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.drawCyberCard(12, 28, 216, 184,
                         canvas.compactUi() ? "WEATHER" : "ENVIRONMENT",
                         core::Color565::CYBER_GREEN);

    // Nothing measured yet â€” say so rather than drawing the struct's placeholder
    // zeros, which on this card would be indistinguishable from a real reading.
    if (!m_weather.synced) {
        canvas.text(24,60, "SYNCING...", core::Color565::TEXT_MUTED, 1);
        return;
    }

    // City & Condition.
    // Formatted into a stack buffer, not built with std::string concatenation:
    // this runs every frame, and CLAUDE.md forbids heap allocation in the
    // 60 FPS render loop. Every other field on this screen already does this.
    char locBuf[48];
    std::snprintf(locBuf, sizeof(locBuf), "%s | %s",
                  m_weather.city, m_weather.condition);
    canvas.text(24,60, locBuf, core::Color565::CYBER_GREEN, 1);

    // Big Temperature
    char tempBuf[16];
    std::snprintf(tempBuf, sizeof(tempBuf), "%d C", m_weather.tempC);
    canvas.text(24,85, tempBuf, core::Color565::WHITE, 2);

    // Humidity & PM2.5
    char humBuf[32];
    std::snprintf(humBuf, sizeof(humBuf), canvas.compactUi() ? "HUM %d%%" : "HUMIDITY: %d%%",
                  m_weather.humidity);
    canvas.text(24,125, humBuf, core::Color565::TEXT_MUTED, 1);

    char aqiBuf[32];
    std::snprintf(aqiBuf, sizeof(aqiBuf), "AQI: %s (%d)", m_weather.airQuality, m_weather.pm25);
    canvas.text(24,145, aqiBuf, core::Color565::CYBER_BLUE, 1);
}

void DashboardApp::renderLauncherCard(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.drawCyberCard(12, 28, 216, 184,
                         canvas.compactUi() ? "APPS" : "APP LAUNCHER",
                         core::Color565::CYBER_ORANGE);

    struct LauncherItem { float y; const char* fullLabel; const char* compactLabel; uint16_t color; };
    static const LauncherItem ITEMS[] = {
        // Kept to 17 characters: the 128x128 panel fits 18 glyphs from this
        // row's left inset, and the ordinals these labels used to carry were
        // decorative â€” the rows are already in order.
        { 55.0f,  "> SOLAR SYSTEM 2D", "SOLAR SYSTEM", core::Color565::CYBER_BLUE   },
        { 90.0f,  "> DOUBLE PENDULUM", "PENDULUM",     core::Color565::CYBER_PURPLE },
        { 125.0f, "> VOICE ASSISTANT", "VOICE",        core::Color565::CYBER_GREEN  },
        { 160.0f, "> CYBER RADIO",     "RADIO",        core::Color565::CYBER_ORANGE }
    };

    for (const auto& item : ITEMS) {
        const uint16_t rowBg = canvas.compactUi() ? core::Color565::CARD_BG : core::Color565::CARD_BORDER;
        canvas.fillRoundRect(vp.x(20), vp.y(item.y), vp.px(200.0f), vp.px(28.0f), vp.px(4.0f),
                             rowBg);
        canvas.text(26, item.y + 8.0f, canvas.compactUi() ? item.compactLabel : item.fullLabel,
                    item.color, 1);
    }
}

} // namespace apps
