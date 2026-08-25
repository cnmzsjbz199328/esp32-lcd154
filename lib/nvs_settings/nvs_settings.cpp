#include "nvs_settings.h"

#include <Preferences.h>

namespace ecp {
namespace settings {

namespace {
constexpr const char* NVS_NAMESPACE = "ecp_cfg";
constexpr const char* REMINDER_NAMESPACE = "ecp_rem";
constexpr const char* RACER_NAMESPACE = "ecp_racer";
constexpr const char* STARSHIP_NAMESPACE = "ecp_starship";
constexpr const char* KEY_WIFI_SSID = "wifi_ssid";
constexpr const char* KEY_WIFI_PASS = "wifi_pass";
constexpr const char* KEY_REMINDERS = "rem_v1";
constexpr const char* KEY_RACER_RANKING = "racer_rank_v1";
constexpr const char* KEY_STARSHIP_RANKING = "star_rank_v1";
constexpr const char* KEY_VOLUME    = "vol";
constexpr const char* KEY_BRIGHTNESS = "bright";
constexpr const char* KEY_MELON_HIGH = "melon_hi";

Preferences s_prefs;
Preferences s_reminder_prefs;
Preferences s_racer_prefs;
Preferences s_starship_prefs;
bool s_inited = false;
bool s_reminder_inited = false;
bool s_racer_inited = false;
bool s_starship_inited = false;

void init_reminders()
{
    if (s_reminder_inited) return;
    s_reminder_prefs.begin(REMINDER_NAMESPACE, false);
    s_reminder_inited = true;
}

void init_racer()
{
    if (s_racer_inited) return;
    s_racer_prefs.begin(RACER_NAMESPACE, false);
    s_racer_inited = true;
}

void init_starship()
{
    if (s_starship_inited) return;
    s_starship_prefs.begin(STARSHIP_NAMESPACE, false);
    s_starship_inited = true;
}
}  // namespace

void init(void)
{
    if (s_inited) return;
    s_prefs.begin(NVS_NAMESPACE, false);
    s_inited = true;
}

bool get_wifi_credentials(WifiCredentials& creds)
{
    init();
    creds.ssid = s_prefs.getString(KEY_WIFI_SSID, "");
    creds.password = s_prefs.getString(KEY_WIFI_PASS, "");
    creds.valid = (creds.ssid.length() > 0);
    return creds.valid;
}

bool set_wifi_credentials(const char* ssid, const char* password)
{
    if (!ssid || strlen(ssid) == 0) return false;
    init();
    s_prefs.putString(KEY_WIFI_SSID, ssid);
    s_prefs.putString(KEY_WIFI_PASS, password ? password : "");
    return true;
}

bool clear_wifi_credentials(void)
{
    init();
    s_prefs.remove(KEY_WIFI_SSID);
    s_prefs.remove(KEY_WIFI_PASS);
    return true;
}

bool get_reminder_blob(uint8_t* dst, size_t cap, size_t& length)
{
    init_reminders();
    length = s_reminder_prefs.getBytesLength(KEY_REMINDERS);
    if (length == 0) {
        // One-time migration for the short-lived implementation that stored
        // rem_v1 beside Wi-Fi and UI settings. New writes never use ecp_cfg.
        init();
        const size_t legacy_length = s_prefs.getBytesLength(KEY_REMINDERS);
        if (legacy_length > 0) {
            length = legacy_length;
            if (!dst || cap < length) {
                length = 0;
                return false;
            }
            if (s_prefs.getBytes(KEY_REMINDERS, dst, length) != length) {
                length = 0;
                return false;
            }
            s_reminder_prefs.putBytes(KEY_REMINDERS, dst, length);
            s_prefs.remove(KEY_REMINDERS);
            return true;
        }
    }
    if (length == 0) return false;
    if (!dst || cap < length) {
        length = 0;
        return false;
    }
    return s_reminder_prefs.getBytes(KEY_REMINDERS, dst, length) == length;
}

bool set_reminder_blob(const uint8_t* data, size_t length)
{
    if (!data || length == 0 || length > 512) return false;
    init_reminders();
    return s_reminder_prefs.putBytes(KEY_REMINDERS, data, length) == length;
}

bool clear_reminder_blob(void)
{
    init_reminders();
    return s_reminder_prefs.remove(KEY_REMINDERS);
}

bool get_racer_ranking_blob(uint8_t* dst, size_t cap, size_t& length)
{
    init_racer();
    length = s_racer_prefs.getBytesLength(KEY_RACER_RANKING);
    if (length == 0) return false;
    if (length > RACER_RANKING_BLOB_MAX_BYTES || !dst || cap < length) {
        length = 0;
        return false;
    }
    if (s_racer_prefs.getBytes(KEY_RACER_RANKING, dst, length) != length) {
        length = 0;
        return false;
    }
    return true;
}

bool set_racer_ranking_blob(const uint8_t* data, size_t length)
{
    if (!data || length == 0 || length > RACER_RANKING_BLOB_MAX_BYTES) return false;
    init_racer();
    return s_racer_prefs.putBytes(KEY_RACER_RANKING, data, length) == length;
}

bool clear_racer_ranking_blob(void)
{
    init_racer();
    return s_racer_prefs.remove(KEY_RACER_RANKING);
}

bool get_starship_ranking_blob(uint8_t* dst, size_t cap, size_t& length)
{
    init_starship();
    length = s_starship_prefs.getBytesLength(KEY_STARSHIP_RANKING);
    if (length == 0) return false;
    if (length > STARSHIP_RANKING_BLOB_MAX_BYTES || !dst || cap < length) {
        length = 0;
        return false;
    }
    if (s_starship_prefs.getBytes(KEY_STARSHIP_RANKING, dst, length) != length) {
        length = 0;
        return false;
    }
    return true;
}

bool set_starship_ranking_blob(const uint8_t* data, size_t length)
{
    if (!data || length == 0 || length > STARSHIP_RANKING_BLOB_MAX_BYTES) return false;
    init_starship();
    return s_starship_prefs.putBytes(KEY_STARSHIP_RANKING, data, length) == length;
}

bool clear_starship_ranking_blob(void)
{
    init_starship();
    return s_starship_prefs.remove(KEY_STARSHIP_RANKING);
}

uint8_t get_volume(uint8_t default_val)
{
    init();
    return static_cast<uint8_t>(s_prefs.getUChar(KEY_VOLUME, default_val));
}

bool set_volume(uint8_t volume)
{
    if (volume > 100) return false;
    init();
    s_prefs.putUChar(KEY_VOLUME, volume);
    return true;
}

uint8_t get_brightness(uint8_t default_val)
{
    init();
    return static_cast<uint8_t>(s_prefs.getUChar(KEY_BRIGHTNESS, default_val));
}

bool set_brightness(uint8_t brightness)
{
    if (brightness > 100) return false;
    init();
    s_prefs.putUChar(KEY_BRIGHTNESS, brightness);
    return true;
}

uint32_t get_melon_high_score(uint32_t default_val)
{
    init();
    return s_prefs.getUInt(KEY_MELON_HIGH, default_val);
}

bool set_melon_high_score(uint32_t score)
{
    init();
    s_prefs.putUInt(KEY_MELON_HIGH, score);
    return true;
}

}  // namespace settings
}  // namespace ecp
