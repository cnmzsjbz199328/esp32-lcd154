#include "companion_ui.h"

#include <Arduino.h>
#include <string.h>
#include <time.h>
#include <WiFi.h>

#include "apps/app_router.h"
#include "audio.h"
#include "bsp.h"
#include "companion_canvas.h"
#include "core/input_mapping.h"
#include "display.h"
#include "nvs_settings.h"
#include "services/diag_service.h"
#include "services/weather_service.h"

uint32_t bsp_battery_mv(void);
int bsp_battery_level(void);
bool bsp_charge_raw(void);

namespace {

constexpr uint8_t kEnabledAppCount = 4;
const apps::AppID kEnabledApps[kEnabledAppCount] = {
    apps::AppID::DASHBOARD,
    apps::AppID::SCIENCE_LAB,
    apps::AppID::REMINDER,
    apps::AppID::NET_DIAG,
};

class CompanionUi final {
public:
    CompanionUi() : m_canvas(lcd) {}

    void begin() {
        if (!m_started) {
            m_canvas.begin();
            load_reminders_once();
            m_weather.begin();
            m_diag.begin();
            m_started = true;
        }
        m_app_index = 0;
        m_router.switchApp(kEnabledApps[m_app_index]);
        m_last_update_ms = millis();
        m_last_render_ms = 0;
        m_exit_requested = false;
        m_network.beginConnect();
        m_dirty = true;
        render();
    }

    void step() {
        if (!m_started) return;

        const uint32_t now = millis();
        float delta = static_cast<float>(now - m_last_update_ms) / 1000.0f;
        m_last_update_ms = now;
        if (delta < 0.0f) delta = 0.0f;
        if (delta > 0.25f) delta = 0.25f;

        updateTelemetry(delta);
        m_router.onUpdate(delta);
        update_diagnostics(WiFi.status() == WL_CONNECTED);
        check_reminders();
        flush_reminders_if_due(now);

        // Animated apps get a bounded 30 FPS refresh while this page is open.
        // No companion rendering occurs while the legacy launcher owns the LCD.
        if (m_dirty || now - m_last_render_ms >= 33) render();
    }

    void render() {
        if (!m_started) return;
        m_router.onRender(m_canvas);
        m_canvas.present();
        m_last_render_ms = millis();
        m_dirty = false;
    }

    void handleIntent(const core::Intent& intent) {
        if (!m_started) return;

        if (intent.type == core::IntentType::LONG_PRESS) {
            m_exit_requested = true;
            return;
        }
        if (intent.type == core::IntentType::APP_NEXT) {
            m_app_index = static_cast<uint8_t>((m_app_index + 1) % kEnabledAppCount);
            m_router.switchApp(kEnabledApps[m_app_index]);
        } else if (intent.type == core::IntentType::APP_PREV) {
            m_app_index = static_cast<uint8_t>(
                (m_app_index == 0) ? (kEnabledAppCount - 1) : (m_app_index - 1));
            m_router.switchApp(kEnabledApps[m_app_index]);
        } else {
            m_router.onIntent(intent);
        }
        m_dirty = true;
    }

    bool consumeExit() {
        const bool requested = m_exit_requested;
        m_exit_requested = false;
        if (requested) m_started = false;
        return requested;
    }

    int activeAppId() const { return static_cast<int>(m_router.getActiveAppID()); }
    int activeFocus() const { return m_app_index; }
    bool isActive() const { return m_started; }

private:
    void updateTelemetry(float delta) {
        const bool connected = WiFi.status() == WL_CONNECTED;
        const int rssi = connected ? WiFi.RSSI() : 0;
        m_network.update(delta);
        if (connected) {
            if (!m_network.isConnected()) m_network.onConnected();
        } else if (m_network.isConnected()) {
            m_network.onDisconnected();
        }
        if (m_network.shouldRetry()) {
            ecp::settings::WifiCredentials credentials{};
            if (ecp::settings::get_wifi_credentials(credentials)) {
                WiFi.disconnect();
                WiFi.begin(credentials.ssid.c_str(), credentials.password.c_str());
                m_network.beginConnect();
            }
        }

        const core::LinkState state = m_network.getState();
        m_network.setRssi(static_cast<int8_t>(rssi));
        const uint8_t bars = m_network.signalBars();
        m_router.setLinkState(state, bars);
        m_weather.update(connected);
        core::WeatherData weather{};
        if (m_weather.consume(weather)) {
            m_router.getDashboardApp().setWeather(weather);
        }

        sync_clock_if_ready();
        m_router.getDashboardApp().setWifiRssi(static_cast<int8_t>(rssi));
        m_router.getDashboardApp().setTelemetry(
            0,
            ESP.getFreeHeap() / 1024U,
            millis() / 1000U,
            static_cast<float>(bsp_battery_mv()) / 1000.0f,
            static_cast<uint8_t>(bsp_battery_level()),
            bsp_charge_raw());
    }

    void sync_clock_if_ready() {
        if (WiFi.status() != WL_CONNECTED) return;
        if (!m_sntp_started) {
            // Adelaide is the default product timezone. The interface remains
            // local-time based, while the source epoch stays UTC underneath.
            configTzTime("ACST-9:30ACDT,M10.1.0,M4.1.0/3", "pool.ntp.org", "time.nist.gov");
            m_sntp_started = true;
        }

        time_t now = time(nullptr);
        struct tm local{};
        if (now < 1700000000 || localtime_r(&now, &local) == nullptr) return;
        auto& clock = m_router.getDashboardApp().getTimeManagerMutable();
        if (!clock.isSynced() || m_last_epoch == 0 ||
            static_cast<uint32_t>(now) - m_last_epoch >= 1) {
            clock.syncFrom(static_cast<uint16_t>(local.tm_year + 1900),
                           static_cast<uint8_t>(local.tm_mon + 1),
                           static_cast<uint8_t>(local.tm_mday),
                           static_cast<uint8_t>(local.tm_hour),
                           static_cast<uint8_t>(local.tm_min),
                           static_cast<uint8_t>(local.tm_sec));
            m_last_epoch = static_cast<uint32_t>(now);
        }
    }

    void update_diagnostics(bool wifi_connected) {
        auto& app = m_router.getNetDiagApp();
        if (app.consumeRunRequest() && !app.isRunning()) {
            for (uint8_t i = 0; i < apps::NetDiagApp::NET_ITEM_COUNT; ++i) {
                app.setItemTesting(i);
            }
            app.setItemResult(apps::NetDiagApp::ITEM_AUDIO,
                              bsp_audio_ready() ? apps::DiagStatus::OK : apps::DiagStatus::FAILED,
                              bsp_audio_ready() ? "Codec ready" : "Codec unavailable");
            app.setRunning(true);
            m_diag.request(wifi_connected);
            if (!m_diag.available()) {
                for (uint8_t i = 0; i < apps::NetDiagApp::NET_ITEM_COUNT; ++i) {
                    app.setItemResult(i, apps::DiagStatus::FAILED, "Diag task unavailable");
                }
                app.setRunning(false);
            }
        }

        companion::services::DiagResult result{};
        while (m_diag.consume(result)) {
            const apps::DiagStatus status =
                result.outcome == companion::services::DiagOutcome::OK
                    ? apps::DiagStatus::OK
                    : result.outcome == companion::services::DiagOutcome::TESTING
                          ? apps::DiagStatus::TESTING
                          : result.outcome == companion::services::DiagOutcome::SKIPPED
                                ? apps::DiagStatus::SKIPPED : apps::DiagStatus::FAILED;
            app.setItemResult(result.item, status, result.detail);
            if (result.item + 1 >= apps::NetDiagApp::NET_ITEM_COUNT) {
                app.setRunning(false);
            }
        }
    }

    void load_reminders_once() {
        if (m_reminders_loaded) return;
        uint8_t blob[512]{};
        size_t length = 0;
        if (ecp::settings::get_reminder_blob(blob, sizeof(blob), length) &&
            !m_router.getReminderApp().getReminderManagerMutable().deserialize(blob, length)) {
            Serial.println("[companion/reminder] ignored invalid v1 NVS blob");
        }
        m_router.getReminderApp().getReminderManagerMutable().clearDirty();
        m_reminders_loaded = true;
    }

    void check_reminders() {
        const auto& dt = m_router.getDashboardApp().getTimeManager().getDateTime();
        auto& reminders = m_router.getReminderApp();
        reminders.setClock(dt.hours, dt.minutes, dt.seconds);
        if (!m_clock_was_synced && !m_router.getDashboardApp().getTimeManager().isSynced()) return;

        const uint32_t minute_key = (static_cast<uint32_t>(dt.year) * 366U +
                                     static_cast<uint32_t>(dt.month) * 31U + dt.day) *
                                    1440U + dt.hours * 60U + dt.minutes;
        if (minute_key == m_last_reminder_minute) return;
        m_last_reminder_minute = minute_key;
        m_clock_was_synced = true;
        if (reminders.checkAlarmTrigger() >= 0 && bsp_audio_ready()) {
            bsp_audio_tone(880, 120, 30);
        }
    }

    void flush_reminders_if_due(uint32_t now) {
        auto& manager = m_router.getReminderApp().getReminderManagerMutable();
        if (!manager.isDirty()) {
            m_reminder_save_due = 0;
            return;
        }
        if (m_reminder_save_due == 0) m_reminder_save_due = now + 1000;
        if (static_cast<int32_t>(now - m_reminder_save_due) < 0) return;

        uint8_t blob[512]{};
        const size_t length = manager.serialize(blob, sizeof(blob));
        if (length > 0 && ecp::settings::set_reminder_blob(blob, length)) {
            manager.clearDirty();
            Serial.printf("[companion/reminder] persisted v1 blob (%u bytes)\n",
                          static_cast<unsigned>(length));
        } else {
            Serial.println("[companion/reminder] NVS write failed; will retry");
        }
        m_reminder_save_due = 0;
    }

    apps::AppRouter m_router;
    TouchLcdCompanionCanvas m_canvas;
    companion::services::WeatherService m_weather;
    companion::services::DiagService m_diag;
    core::NetworkManager m_network;
    uint8_t m_app_index{0};
    uint32_t m_last_update_ms{0};
    uint32_t m_last_render_ms{0};
    bool m_started{false};
    bool m_dirty{false};
    bool m_exit_requested{false};
    bool m_sntp_started{false};
    bool m_reminders_loaded{false};
    bool m_clock_was_synced{false};
    uint32_t m_last_epoch{0};
    uint32_t m_last_reminder_minute{0xFFFFFFFFU};
    uint32_t m_reminder_save_due{0};
};

CompanionUi s_companion_ui;

core::Intent intent_for_key(const char* key) {
    core::Intent intent{};
    intent.timestamp = millis();
    intent.type = core::intent_type_for_companion_key(key);
    return intent;
}

} // namespace

void companion_ui_begin() { s_companion_ui.begin(); }
void companion_ui_step() { s_companion_ui.step(); }
void companion_ui_render() { s_companion_ui.render(); }
void companion_ui_handle_intent(const core::Intent& intent) { s_companion_ui.handleIntent(intent); }
bool companion_ui_consume_exit() { return s_companion_ui.consumeExit(); }
bool companion_ui_is_active() { return s_companion_ui.isActive(); }
int companion_ui_active_app_id() { return s_companion_ui.activeAppId(); }
int companion_ui_active_focus() { return s_companion_ui.activeFocus(); }

void companion_ui_handle_key(const char* key) {
    s_companion_ui.handleIntent(intent_for_key(key));
}
