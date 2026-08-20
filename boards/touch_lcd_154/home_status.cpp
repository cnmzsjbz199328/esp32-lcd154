#include "home_status.h"

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include "nvs_settings.h"
#include "services/weather_service.h"

namespace {

core::TimeManager s_time;
core::WeatherData s_weather{};
core::NetworkManager s_network;
companion::services::WeatherService s_weather_service;
bool s_started = false;
bool s_sntp_started = false;
uint32_t s_last_epoch = 0;
uint32_t s_last_step_ms = 0;

void sync_clock_if_ready() {
    if (WiFi.status() != WL_CONNECTED) return;
    if (!s_sntp_started) {
        configTzTime("ACST-9:30ACDT,M10.1.0,M4.1.0/3", "pool.ntp.org", "time.nist.gov");
        s_sntp_started = true;
    }

    time_t now = time(nullptr);
    struct tm local{};
    if (now < 1700000000 || localtime_r(&now, &local) == nullptr) return;
    if (!s_time.isSynced() || s_last_epoch == 0 ||
        static_cast<uint32_t>(now) - s_last_epoch >= 1) {
        s_time.syncFrom(static_cast<uint16_t>(local.tm_year + 1900),
                        static_cast<uint8_t>(local.tm_mon + 1),
                        static_cast<uint8_t>(local.tm_mday),
                        static_cast<uint8_t>(local.tm_hour),
                        static_cast<uint8_t>(local.tm_min),
                        static_cast<uint8_t>(local.tm_sec));
        s_last_epoch = static_cast<uint32_t>(now);
    }
}

} // namespace

void home_status_begin() {
    if (s_started) return;
    s_weather_service.begin();
    s_network.beginConnect();
    s_last_step_ms = millis();
    s_started = true;
}

void home_status_step() {
    if (!s_started) home_status_begin();

    const uint32_t now = millis();
    float delta = static_cast<float>(now - s_last_step_ms) / 1000.0f;
    s_last_step_ms = now;
    if (delta < 0.0f) delta = 0.0f;
    if (delta > 0.25f) delta = 0.25f;
    s_time.update(delta);

    const bool connected = WiFi.status() == WL_CONNECTED;
    const int rssi = connected ? WiFi.RSSI() : 0;
    s_network.update(delta);
    if (connected) {
        if (!s_network.isConnected()) s_network.onConnected();
    } else if (s_network.isConnected()) {
        s_network.onDisconnected();
    }
    if (s_network.shouldRetry()) {
        ecp::settings::WifiCredentials credentials{};
        if (ecp::settings::get_wifi_credentials(credentials)) {
            WiFi.disconnect();
            WiFi.begin(credentials.ssid.c_str(), credentials.password.c_str());
            s_network.beginConnect();
        }
    }
    s_network.setRssi(static_cast<int8_t>(rssi));
    s_weather_service.update(connected);
    core::WeatherData weather{};
    if (s_weather_service.consume(weather)) s_weather = weather;
    sync_clock_if_ready();
}

const core::TimeManager& home_status_time() { return s_time; }
const core::WeatherData& home_status_weather() { return s_weather; }
core::LinkState home_status_link_state() { return s_network.getState(); }
uint8_t home_status_signal_bars() { return s_network.signalBars(); }
