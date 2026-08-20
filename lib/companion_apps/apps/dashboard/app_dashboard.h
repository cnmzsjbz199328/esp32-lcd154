#ifndef APPS_DASHBOARD_H
#define APPS_DASHBOARD_H

#include "apps/iapp.h"
#include "core/types.h"
#include "core/time_manager.h"
#include "core/system_status.h"
#include "core/weather_data.h"
#include "core/network_state.h"
#include "render/viewport.h"
#include "render/gfx_canvas.h"

namespace apps {

class DashboardApp : public IApp {
public:
    DashboardApp();
    ~DashboardApp() override = default;

    void onEnter() override;
    void onUpdate(float deltaTime) override;
    void onRender(render::GfxCanvas& canvas) override;
    void onIntent(const core::Intent& intent) override;
    void onExit() override;

    // Getters for status & state
    const core::SystemStatus& getStatus() const { return m_status; }
    const core::TimeManager& getTimeManager() const { return m_timeMgr; }
    core::TimeManager& getTimeManagerMutable() { return m_timeMgr; }
    const core::WeatherData& getWeather() const { return m_weather; }
    void setWeather(const core::WeatherData& weather) { m_weather = weather; }
    void setTelemetry(uint8_t renderLoad, uint32_t freeRamKb, uint32_t uptimeSec,
                      float batVolt, uint8_t batPct, bool charging) {
        (void)uptimeSec;
        (void)batVolt;
        m_status.setTelemetry(freeRamKb * 1024U, m_status.totalRamBytes,
                              batPct, charging, m_status.wifiRssi,
                              static_cast<float>(renderLoad));
    }
    uint8_t getActiveCardIndex() const { return m_status.currentCardIndex; }

    // Real link state, pushed in by the platform layer via AppRouter. Before this
    // existed the header drew a WiFi label from a flag nothing ever set.
    void setLinkState(core::LinkState state, uint8_t signalBars) {
        m_linkState = state;
        m_signalBars = signalBars;
        m_status.wifiConnected = (state == core::LinkState::CONNECTED);
    }

    void setWifiRssi(int8_t rssi) { m_status.wifiRssi = rssi; }

private:
    void renderHeader(render::GfxCanvas& canvas);
    void renderCardDots(render::GfxCanvas& canvas);

    // Cards
    void renderClockCard(render::GfxCanvas& canvas);
    void renderTelemetryCard(render::GfxCanvas& canvas);
    void renderWeatherCard(render::GfxCanvas& canvas);
    void renderLauncherCard(render::GfxCanvas& canvas);

    core::TimeManager m_timeMgr;
    core::SystemStatus m_status;
    core::WeatherData m_weather;

    float m_animPulse{0.0f};
    bool m_cardTransitioning{false};

    core::LinkState m_linkState{core::LinkState::DISCONNECTED};
    uint8_t         m_signalBars{0};
};

} // namespace apps

#endif // APPS_DASHBOARD_H
