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

// Starship owns its own SHP1 ranking wire format (lib/starship_core/
// starship_rankings.h) and lives in an independent "ecp_starship" NVS
// namespace/"star_rank_v1" key -- fully isolated from Racer's ecp_racer/
// racer_rank_v1 blob (plan section 4.7/8.5). A corrupted Starship blob must
// never touch or fail Racer's storage; this layer only provides bounded
// NVS I/O for the fixed-length "SHP1" blob (172 bytes) and never touches
// SD/TF APIs.
constexpr size_t STARSHIP_RANKING_BLOB_MAX_BYTES = 192;
bool get_starship_ranking_blob(uint8_t* dst, size_t cap, size_t& length);
bool set_starship_ranking_blob(const uint8_t* data, size_t length);
bool clear_starship_ranking_blob(void);

// Volume setting (0..100)
uint8_t get_volume(uint8_t default_val = 80);
bool set_volume(uint8_t volume);

// Melon Bullet high score (boards/touch_lcd_154/demo_gravity.cpp)
uint32_t get_melon_high_score(uint32_t default_val = 0);
bool set_melon_high_score(uint32_t score);

// Brightness setting (0..100)
uint8_t get_brightness(uint8_t default_val = 100);
bool set_brightness(uint8_t brightness);

}  // namespace settings
}  // namespace ecp
