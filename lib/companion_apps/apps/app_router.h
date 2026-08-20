#ifndef APPS_APP_ROUTER_H
#define APPS_APP_ROUTER_H

#include "apps/iapp.h"
#include "apps/dashboard/app_dashboard.h"
#include "apps/science/app_science.h"
#include "apps/reminder/app_reminder.h"
#include "apps/voice_assistant/app_voice_assistant.h"
#include "apps/radio/app_radio.h"
#include "apps/music/app_music.h"
#include "apps/net_diag/app_net_diag.h"
#include "core/network_state.h"

namespace apps {

enum class AppID {
    DASHBOARD = 0,
    SCIENCE_LAB,
    REMINDER,
    VOICE_ASSISTANT,
    RADIO,
    MUSIC,
    NET_DIAG
};

/**
 * @brief Central application router that manages sub-app lifecycle.
 *
 * Owns all sub-app instances and routes update/render/intent calls
 * through the IApp polymorphic interface. Adding a new sub-app only
 * requires: (1) new folder in apps/, (2) IApp implementation,
 * (3) add enum entry + member instance + case in switchApp().
 */
class AppRouter {
public:
    AppRouter() {
        m_activeAppID = AppID::DASHBOARD;
        m_activeApp = &m_dashboardApp;
        m_activeApp->onEnter();
    }

    void switchApp(AppID newAppID) {
        // The switch below has no default on purpose, so adding an AppID without a
        // case is a compiler warning. That leaves an out-of-range value silently
        // keeping the old m_activeApp while m_activeAppID goes invalid, so reject
        // it up front — the serial CLI can hand us any integer.
        if (static_cast<uint8_t>(newAppID) >= APP_COUNT) return;

        if (m_activeApp) {
            m_activeApp->onExit();
        }

        m_activeAppID = newAppID;
        switch (newAppID) {
            case AppID::DASHBOARD:       m_activeApp = &m_dashboardApp; break;
            case AppID::SCIENCE_LAB:     m_activeApp = &m_scienceApp;   break;
            case AppID::REMINDER:        m_activeApp = &m_reminderApp;   break;
            case AppID::VOICE_ASSISTANT: m_activeApp = &m_voiceApp;      break;
            case AppID::RADIO:           m_activeApp = &m_radioApp;      break;
            case AppID::MUSIC:           m_activeApp = &m_musicApp;      break;
            case AppID::NET_DIAG:        m_activeApp = &m_netDiagApp;   break;
        }

        if (m_activeApp) {
            m_activeApp->onEnter();
        }
    }

    // --- Unified polymorphic dispatch ---
    // All three methods delegate through IApp*, eliminating per-app if-else chains.

    void onUpdate(float deltaTime) {
        if (m_activeApp) m_activeApp->onUpdate(deltaTime);
    }

    void onRender(render::GfxCanvas& canvas) {
        if (m_activeApp) m_activeApp->onRender(canvas);
    }

    // The active app's LED ring, or nullptr if it does not use one. The platform
    // layer copies this to the hardware each frame; apps that return nullptr
    // leave the ring dark rather than inheriting the previous app's animation.
    const core::LedRing* ledRing() const {
        return m_activeApp ? m_activeApp->ledRing() : nullptr;
    }

    // Number of entries in AppID. Kept next to the enum so nextApp()/prevApp()
    // stay correct when a sub-app is added.
    static constexpr uint8_t APP_COUNT = 7;

    void nextApp() {
        switchApp(static_cast<AppID>((static_cast<uint8_t>(m_activeAppID) + 1) % APP_COUNT));
    }

    void prevApp() {
        const uint8_t i = static_cast<uint8_t>(m_activeAppID);
        switchApp(static_cast<AppID>((i == 0) ? (APP_COUNT - 1) : (i - 1)));
    }

    void onIntent(const core::Intent& intent) {
        // APP_PREV/APP_NEXT are the router's own; forwarding them to the active
        // app would let a sub-app that ignores them trap the user inside it.
        if (intent.type == core::IntentType::APP_PREV) { prevApp(); return; }
        if (intent.type == core::IntentType::APP_NEXT) { nextApp(); return; }

        if (m_activeApp) m_activeApp->onIntent(intent);
    }

    AppID getActiveAppID() const { return m_activeAppID; }

    DashboardApp& getDashboardApp() { return m_dashboardApp; }
    const DashboardApp& getDashboardApp() const { return m_dashboardApp; }

    RadioApp& getRadioApp() { return m_radioApp; }
    const RadioApp& getRadioApp() const { return m_radioApp; }

    MusicApp& getMusicApp() { return m_musicApp; }
    const MusicApp& getMusicApp() const { return m_musicApp; }

    NetDiagApp& getNetDiagApp() { return m_netDiagApp; }
    const NetDiagApp& getNetDiagApp() const { return m_netDiagApp; }

    ReminderApp& getReminderApp() { return m_reminderApp; }
    const ReminderApp& getReminderApp() const { return m_reminderApp; }

    VoiceAssistantApp& getVoiceAssistantApp() { return m_voiceApp; }
    const VoiceAssistantApp& getVoiceAssistantApp() const { return m_voiceApp; }

    ScienceApp& getScienceLabApp() { return m_scienceApp; }
    const ScienceApp& getScienceLabApp() const { return m_scienceApp; }

    // Pushed in from the platform layer once per frame. Held here rather than
    // read from a WiFi API directly so apps stay hardware-free and the host build
    // can drive any link state it wants.
    void setLinkState(core::LinkState state, uint8_t signalBars) {
        m_linkState = state;
        m_signalBars = signalBars;
        m_dashboardApp.setLinkState(state, signalBars);
        m_netDiagApp.setLinkState(state, signalBars);
    }

    core::LinkState getLinkState() const { return m_linkState; }
    uint8_t getSignalBars() const { return m_signalBars; }

private:
    AppID  m_activeAppID{AppID::DASHBOARD};
    IApp*  m_activeApp{nullptr};

    core::LinkState m_linkState{core::LinkState::DISCONNECTED};
    uint8_t         m_signalBars{0};

    DashboardApp       m_dashboardApp;
    ScienceApp         m_scienceApp;
    ReminderApp        m_reminderApp;
    VoiceAssistantApp  m_voiceApp;
    RadioApp           m_radioApp;
    MusicApp           m_musicApp;
    NetDiagApp         m_netDiagApp;
};

} // namespace apps

#endif // APPS_APP_ROUTER_H
