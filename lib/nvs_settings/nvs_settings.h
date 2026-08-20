#pragma once

#include <Arduino.h>
#include <stdint.h>
#include <stddef.h>

namespace ecp {
namespace settings {

struct WifiCredentials {
    String ssid;
    String password;
    bool valid;
};

void init(void);

// WiFi provisioning
bool get_wifi_credentials(WifiCredentials& creds);
bool set_wifi_credentials(const char* ssid, const char* password);
bool clear_wifi_credentials(void);

// Versioned opaque storage for board-owned companion data in the independent
// ecp_rem namespace. The caller keeps the wire format (currently
// core::ReminderManager::serialize()) out of this generic settings layer; this
// API only owns bounded NVS I/O.
bool get_reminder_blob(uint8_t* dst, size_t cap, size_t& length);
bool set_reminder_blob(const uint8_t* data, size_t length);
bool clear_reminder_blob(void);

// Racer owns the ranking wire format; this layer only provides bounded NVS
// storage in its own namespace and never touches SD/TF APIs.
constexpr size_t RACER_RANKING_BLOB_MAX_BYTES = 192;
bool get_racer_ranking_blob(uint8_t* dst, size_t cap, size_t& length);
bool set_racer_ranking_blob(const uint8_t* data, size_t length);
bool clear_racer_ranking_blob(void);

// Volume setting (0..100)
uint8_t get_volume(uint8_t default_val = 80);
bool set_volume(uint8_t volume);

// Brightness setting (0..100)
uint8_t get_brightness(uint8_t default_val = 100);
bool set_brightness(uint8_t brightness);

}  // namespace settings
}  // namespace ecp
