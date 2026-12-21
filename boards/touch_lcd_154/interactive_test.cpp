// touch_lcd_154 background-selftest + Settings-screen + BLE-remote-control app.
//
// Ports the amoled_206/lcd_085/epaper_154 pattern to this board. Closest in
// shape to lcd_085 (same immediate-draw LovyanGFX model, BSP_UI_REALTIME=1,
// same WiFi scan/list/char-password-box design, same real
// bsp_selftest_count() About page) -- the two differences worth calling out:
//   - 240x240 screen (vs lcd_085's 128x128): rows are roomier, no need for
//     lcd_085's tight-budget compact layout.
//   - This board already had a real, well-documented tool wired to BOOT
//     (boards/touch_lcd_154/demo_gravity.cpp -- originally an IMU-axis
//     diagnostic, repurposed 2026-08-25 into "Melon Bullet," a tilt-steered
//     bounce-and-catch game; the axis-mapping verification story that made
//     the diagnostic trustworthy is preserved in that file's header comment
//     and still backs the game's steering). Adding
//     BSP_INTERACTIVE_LAUNCHER means bsp_interactive_test_active() is now
//     permanently true, so loop()'s old `#if BSP_DEMO_GRAVITY` BOOT-edge
//     block (src/main.cpp) becomes unreachable exactly the same way the
//     PWR-power-off code did (see src/main.cpp's fix history) -- so this
//     file absorbs it as a second Home entry instead of silently orphaning
//     it. The demo's own toggle()/step() functions are unchanged; this file
//     only decides when they get called.
//
// Standard Input Equivalence Principle (docs/BLE_INPUT_AND_UI_ROADMAP.md
// §0.2): both the local 2-button fallback (BOOT/KEY -- PWR is reserved
// repo-wide for long-press power-off, src/main.cpp) and the BLE remote path
// funnel through the same dispatch_key() transition function.
#include <Arduino.h>
#include <string.h>
#include <WiFi.h>
#include <ArduinoJson.h>

#include "bsp.h"
#include "display.h"
#include "audio.h"
#include "ecosystem_ble.h"
#include "nvs_settings.h"
#include "imu.h"
#include "touch.h"
#include "home_carousel.h"
#include "gemini_app.h"
#include "gemini_device.h"
#include "companion_ui.h"
#include "home_status.h"
#include "apps/app_router.h"
#include "racer_app.h"
#include "starship_app.h"
#include <esp_system.h>

// Optional local-only build defaults.  The file is ignored by git and is
// intentionally absent from clean checkouts; saved Settings credentials take
// precedence when it is present.
#if __has_include("wifi_secret.h")
#include "wifi_secret.h"
#endif

// boards/touch_lcd_154/demo_gravity.cpp -- no header, same forward-declare
// style src/main.cpp already uses for it.
bool bsp_demo_gravity_active(void);
void bsp_demo_gravity_toggle(void);
void bsp_demo_gravity_step(void);
void bsp_demo_gravity_key(const char* key);
void bsp_demo_gravity_remote_imu(uint32_t seq, int16_t ax_mg, int16_t ay_mg, int16_t az_mg,
                                  int16_t gx_dps, int16_t gy_dps, int16_t gz_dps, uint32_t received_ms);
void bsp_demo_gravity_remote_disconnect(void);

// boards/touch_lcd_154/board.cpp -- no header for these either
// (selftest.cpp forward-declares the same trio the same way).
uint32_t bsp_battery_mv(void);
int      bsp_battery_level(void);

namespace {

enum class Page {
    Home,
    Settings,
    WifiModal,
    AboutModal,
    StatusModal,
    GravityDemo,
    ScienceLab,
    Reminder,
    NetDiagPage,
    Radio,
    Music,
    Gemini,
    Racer,
    Starship,
};

enum HomeItem {
    HOME_SETTINGS = 0,
    HOME_GRAVITY,
    HOME_SCIENCE,
    HOME_REMINDER,
    HOME_RADIO,
    HOME_MUSIC,
    HOME_GEMINI,  // was XiaoZhi: same position, Gemini replaces it
    HOME_RACER,
    HOME_STARSHIP,
    HOME_ITEM_COUNT,
};

static_assert(HOME_ITEM_COUNT == HOME_CAROUSEL_ITEM_COUNT,
              "Home business items and carousel items must stay aligned");

constexpr int SETTINGS_FIRST_Y = 18;
constexpr int SETTINGS_ROW_H = 19;
constexpr int WIFI_FIRST_Y = 18;
constexpr int WIFI_ROW_H = 18;

void start_saved_or_default_wifi()
{
    ecp::settings::WifiCredentials credentials{};
    if (ecp::settings::get_wifi_credentials(credentials)) {
        WiFi.mode(WIFI_STA);
        WiFi.begin(credentials.ssid.c_str(), credentials.password.c_str());
        Serial.printf("[wifi] using saved credentials, connecting to SSID: %s\n",
                      credentials.ssid.c_str());
        return;
    }

#if defined(BSP_WIFI_SSID) && defined(BSP_WIFI_PASS)
    ecp::settings::set_wifi_credentials(BSP_WIFI_SSID, BSP_WIFI_PASS);
    WiFi.mode(WIFI_STA);
    WiFi.begin(BSP_WIFI_SSID, BSP_WIFI_PASS);
    Serial.printf("[wifi] default credentials configured, connecting to SSID: %s\n",
                  BSP_WIFI_SSID);
#else
    Serial.println("[wifi] no saved or local default credentials");
#endif
}

enum SettingsItem {
    SET_WIFI = 0,
    SET_BRIGHTNESS,
    SET_VOLUME,
    SET_ABOUT,
    SET_NETDIAG,
    SET_STATUS,
    SET_ITEM_COUNT,
};

Page s_page = Page::Home;
Page s_companion_return_page = Page::Home;
int s_home_focus = 0;
int s_settings_focus = 0;
uint8_t s_brightness = 100;
uint8_t s_volume = 75;
bool s_need_redraw = true;
bool s_status_rendered = false;
char s_music_query[32]{};

enum class WifiPhase { List, Password, Connecting };
constexpr int kWifiScanMax = 8;  // 240x240 has plenty of room

struct WifiScanEntry {
    char ssid[33];
    bool secure;
};

WifiPhase     s_wifi_phase = WifiPhase::List;
bool          s_wifi_scanning = false;
WifiScanEntry s_wifi_scan[kWifiScanMax];
int           s_wifi_scan_count = 0;
int           s_wifi_scan_selected = 0;
char          s_wifi_selected_ssid[33] = "";
char          s_wifi_password_plain[64] = "";  // plaintext by design -- board's own screen, not a remote UI

uint32_t s_wifi_connect_started_ms = 0;
constexpr uint32_t WIFI_CONNECT_POLL_MS = 400;
constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 15000;

enum class WifiConnectResult { Connecting, Connected, Failed };
char s_wifi_fail_reason[24] = "";

WifiConnectResult wifi_connect_result() {
    const wl_status_t st = WiFi.status();
    if (st == WL_CONNECTED) return WifiConnectResult::Connected;
    if (st == WL_NO_SSID_AVAIL) {
        strncpy(s_wifi_fail_reason, "network not found", sizeof(s_wifi_fail_reason) - 1);
        return WifiConnectResult::Failed;
    }
    if (st == WL_CONNECT_FAILED) {
        strncpy(s_wifi_fail_reason, "rejected (bad pass?)", sizeof(s_wifi_fail_reason) - 1);
        return WifiConnectResult::Failed;
    }
    if (millis() - s_wifi_connect_started_ms > WIFI_CONNECT_TIMEOUT_MS) {
        strncpy(s_wifi_fail_reason, "timeout", sizeof(s_wifi_fail_reason) - 1);
        return WifiConnectResult::Failed;
    }
    return WifiConnectResult::Connecting;
}

void wifi_start_scan() {
    WiFi.mode(WIFI_STA);
    WiFi.scanNetworks(/*async=*/true);
    s_wifi_scanning = true;
    s_wifi_phase = WifiPhase::List;
    s_wifi_scan_count = 0;
    s_wifi_scan_selected = 0;
}

void wifi_poll_scan() {
    if (!s_wifi_scanning) return;
    const int n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return;
    if (n == WIFI_SCAN_FAILED) {
        s_wifi_scanning = false;
        s_need_redraw = true;
        return;
    }
    s_wifi_scan_count = n < kWifiScanMax ? n : kWifiScanMax;
    for (int i = 0; i < s_wifi_scan_count; i++) {
        strncpy(s_wifi_scan[i].ssid, WiFi.SSID(i).c_str(), sizeof(s_wifi_scan[i].ssid) - 1);
        s_wifi_scan[i].ssid[sizeof(s_wifi_scan[i].ssid) - 1] = '\0';
        s_wifi_scan[i].secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    }
    WiFi.scanDelete();
    s_wifi_scanning = false;
    s_wifi_scan_selected = 0;
    s_need_redraw = true;
}

// ---- rendering helpers -------------------------------------------------

enum class ListIcon {
    None,
    Settings,
    Gravity,
    Dashboard,
    Xiaozhi,
    About,
    Wifi,
    Brightness,
    Volume,
};

void draw_header(const char* title) {
    lcd.fillRect(0, 0, lcd.width(), 16, TFT_NAVY);
    lcd.setTextColor(TFT_WHITE, TFT_NAVY);
    lcd.setCursor(4, 4);
    lcd.setTextSize(1);
    lcd.print(title);
    lcd.drawFastHLine(0, 16, lcd.width(), TFT_DARKGREY);
}

void draw_footer(const char* hint) {
    const int y = lcd.height() - 14;
    lcd.fillRect(0, y, lcd.width(), 14, TFT_BLACK);
    lcd.drawFastHLine(0, y, lcd.width(), TFT_DARKGREY);
    lcd.setTextColor(TFT_DARKGREY, TFT_BLACK);
    lcd.setCursor(4, y + 3);
    lcd.print(hint);
}

void draw_list_icon(int x, int y, ListIcon icon, uint16_t color) {
    if (icon == ListIcon::None) return;

    const int cy = y + 9;
    switch (icon) {
        case ListIcon::Settings:
            lcd.drawCircle(x, cy, 6, color);
            lcd.fillCircle(x, cy, 2, color);
            break;
        case ListIcon::Gravity:
            lcd.fillCircle(x, cy, 5, color);
            break;
        case ListIcon::Dashboard:
            lcd.fillRect(x - 6, cy - 2, 3, 7, color);
            lcd.fillRect(x - 1, cy - 5, 3, 10, color);
            lcd.fillRect(x + 4, cy - 8, 3, 13, color);
            break;
        case ListIcon::Xiaozhi:
            lcd.drawRoundRect(x - 6, cy - 6, 12, 10, 3, color);
            lcd.fillTriangle(x + 2, cy + 4, x + 6, cy + 1, x + 5, cy + 6, color);
            break;
        case ListIcon::About:
            lcd.drawCircle(x, cy, 6, color);
            lcd.drawFastVLine(x, cy - 2, 5, color);
            lcd.fillCircle(x, cy - 4, 1, color);
            break;
        case ListIcon::Wifi:
            lcd.drawFastHLine(x - 6, cy + 4, 12, color);
            lcd.drawFastHLine(x - 4, cy, 8, color);
            lcd.drawFastHLine(x - 2, cy - 4, 4, color);
            break;
        case ListIcon::Brightness:
            lcd.drawCircle(x, cy, 3, color);
            lcd.drawFastHLine(x - 6, cy, 3, color);
            lcd.drawFastHLine(x + 4, cy, 3, color);
            lcd.drawFastVLine(x, cy - 6, 3, color);
            lcd.drawFastVLine(x, cy + 4, 3, color);
            break;
        case ListIcon::Volume:
            lcd.fillTriangle(x - 6, cy - 2, x - 2, cy - 2, x + 2, cy - 6, color);
            lcd.fillRect(x - 6, cy - 2, 4, 5, color);
            lcd.drawFastVLine(x + 5, cy - 4, 9, color);
            break;
        case ListIcon::None:
            break;
    }
}

void draw_list_row(int y, const char* label, bool focused, ListIcon icon = ListIcon::None) {
    const int h = 18;
    lcd.fillRect(0, y, lcd.width(), h, focused ? TFT_DARKGREEN : TFT_BLACK);
    const uint16_t foreground = focused ? TFT_WHITE : TFT_LIGHTGREY;
    lcd.setTextColor(foreground, focused ? TFT_DARKGREEN : TFT_BLACK);
    draw_list_icon(22, y, icon, foreground);
    lcd.setCursor(icon == ListIcon::None ? 4 : 36, y + 4);
    lcd.print(focused ? "> " : "  ");
    lcd.print(label);
}

void render_home() {
    home_carousel_render(s_home_focus);
}

void render_settings() {
    lcd.fillScreen(TFT_BLACK);
    draw_header("Settings");

    char line[32];
    snprintf(line, sizeof(line), "WiFi: %s",
             WiFi.status() == WL_CONNECTED ? "connected" : "not set");
    draw_list_row(SETTINGS_FIRST_Y, line, s_settings_focus == SET_WIFI, ListIcon::Wifi);

    snprintf(line, sizeof(line), "Brightness: %u%%", s_brightness);
    draw_list_row(SETTINGS_FIRST_Y + SETTINGS_ROW_H, line,
                  s_settings_focus == SET_BRIGHTNESS, ListIcon::Brightness);

    snprintf(line, sizeof(line), "Volume: %u%%", s_volume);
    draw_list_row(SETTINGS_FIRST_Y + SETTINGS_ROW_H * 2, line,
                  s_settings_focus == SET_VOLUME, ListIcon::Volume);

    draw_list_row(SETTINGS_FIRST_Y + SETTINGS_ROW_H * 3, "About & HW Diag",
                  s_settings_focus == SET_ABOUT, ListIcon::About);
    draw_list_row(SETTINGS_FIRST_Y + SETTINGS_ROW_H * 4, "Net Diag",
                  s_settings_focus == SET_NETDIAG, ListIcon::Wifi);
    draw_list_row(SETTINGS_FIRST_Y + SETTINGS_ROW_H * 5, "Status",
                  s_settings_focus == SET_STATUS, ListIcon::Dashboard);

    draw_footer("KEY:sel hold:back tap:select L/R:adjust");
}

void draw_wifi_connect_status() {
    const int y = s_wifi_password_plain[0] ? 90 : 66;
    lcd.fillRect(0, y, lcd.width(), 16, TFT_BLACK);
    lcd.setCursor(4, y);

    switch (wifi_connect_result()) {
        case WifiConnectResult::Connected:
            lcd.setTextColor(TFT_GREEN, TFT_BLACK);
            lcd.print("Connected! ");
            lcd.print(WiFi.localIP().toString());
            break;
        case WifiConnectResult::Failed:
            lcd.setTextColor(TFT_RED, TFT_BLACK);
            lcd.print("Failed: ");
            lcd.print(s_wifi_fail_reason);
            break;
        case WifiConnectResult::Connecting:
            lcd.setTextColor(TFT_YELLOW, TFT_BLACK);
            lcd.print("Connecting...");
            break;
    }
}

void render_wifi_modal() {
    lcd.fillScreen(TFT_BLACK);
    draw_header("WiFi Setup");

    if (s_wifi_phase == WifiPhase::List) {
        if (s_wifi_scanning) {
            lcd.setTextColor(TFT_YELLOW, TFT_BLACK);
            lcd.setCursor(4, 40);
            lcd.print("Scanning...");
        } else if (s_wifi_scan_count == 0) {
            lcd.setTextColor(TFT_DARKGREY, TFT_BLACK);
            lcd.setCursor(4, 40);
            lcd.print("No networks found");
            lcd.setCursor(4, 56);
            lcd.print("KEY: rescan");
        } else {
            for (int i = 0; i < s_wifi_scan_count; i++) {
                char line[32];
                snprintf(line, sizeof(line), "%s%s", s_wifi_scan[i].ssid,
                         s_wifi_scan[i].secure ? " *" : "");
                draw_list_row(WIFI_FIRST_Y + i * WIFI_ROW_H, line, i == s_wifi_scan_selected);
            }
        }
        draw_footer(s_wifi_scan_count > 0 ? "KEY:sel hold:back tap:select" : "KEY:scan hold:back");
        return;
    }

    if (s_wifi_phase == WifiPhase::Password) {
        lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        lcd.setCursor(4, 22);
        lcd.print("SSID:");
        lcd.setCursor(4, 34);
        lcd.setTextColor(TFT_WHITE, TFT_BLACK);
        lcd.print(s_wifi_selected_ssid);

        lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        lcd.setCursor(4, 60);
        lcd.print("Password:");

        // Live text box built on input.key (char/backspace), not input.text
        // -- see file header for the Standard Input Equivalence rationale.
        lcd.drawRect(2, 74, lcd.width() - 4, 20, TFT_DARKGREY);
        lcd.setTextColor(TFT_WHITE, TFT_BLACK);
        lcd.setCursor(6, 80);
        lcd.print(s_wifi_password_plain);
        lcd.print("_");

        draw_footer("Enter:connect hold:back");
        return;
    }

    // Connecting / result
    lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    lcd.setCursor(4, 22);
    lcd.print("SSID:");
    lcd.setCursor(4, 34);
    lcd.setTextColor(TFT_WHITE, TFT_BLACK);
    lcd.print(s_wifi_selected_ssid);

    if (s_wifi_password_plain[0]) {
        lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        lcd.setCursor(4, 58);
        lcd.print("Pass:");
        lcd.setCursor(4, 70);
        lcd.setTextColor(TFT_WHITE, TFT_BLACK);
        lcd.print(s_wifi_password_plain);
    }

    draw_wifi_connect_status();
    draw_footer("KEY hold: back");
}

void render_about_modal() {
    lcd.fillScreen(TFT_BLACK);
    draw_header("About & HW Diag");

    lcd.setTextColor(TFT_WHITE, TFT_BLACK);
    lcd.setCursor(4, 22);
    lcd.print(bsp_version_string());

    lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    lcd.setCursor(4, 44);
    lcd.print("Selftest:");

    char line[32];
    const int pass = bsp_selftest_count(BSP_SELFTEST_PASS);
    const int warn = bsp_selftest_count(BSP_SELFTEST_WARN);
    const int fail = bsp_selftest_count(BSP_SELFTEST_FAIL);
    snprintf(line, sizeof(line), "%d PASS", pass);
    lcd.setTextColor(TFT_GREEN, TFT_BLACK);
    lcd.setCursor(4, 62);
    lcd.print(line);
    snprintf(line, sizeof(line), "%d WARN", warn);
    lcd.setTextColor(warn > 0 ? TFT_YELLOW : TFT_DARKGREY, TFT_BLACK);
    lcd.setCursor(4, 78);
    lcd.print(line);
    snprintf(line, sizeof(line), "%d FAIL", fail);
    lcd.setTextColor(fail > 0 ? TFT_RED : TFT_DARKGREY, TFT_BLACK);
    lcd.setCursor(4, 94);
    lcd.print(line);

    draw_footer("KEY hold: back");
}

// Standalone status page: everything on it is read straight from this
// board's own peripherals (battery ADC, IMU, WiFi, selftest tally) --
// nothing here depends on a BLE peer being attached. The one line that
// does (`BLE: connected`) is read through ecp_ble_connected(), a thin
// getConnectedCount()>0 wrapper (lib/ecosystem_ble) added alongside this
// app; it reflects live link state the same way regardless of whether the
// value is polled from this Home entry or forwarded to a remote client via
// state.get -- there's no separate "remote" code path to keep in sync with.
void render_status_modal() {
    constexpr int content_top = 18;
    const int content_bottom = lcd.height() - 14;
    if (!s_status_rendered) {
        lcd.fillScreen(TFT_BLACK);
        draw_header("Status");
        draw_footer("KEY hold: back");
        s_status_rendered = true;
    } else {
        // Keep the stable header/footer on screen while refreshing values.
        lcd.fillRect(0, content_top, lcd.width(),
                     content_bottom - content_top, TFT_BLACK);
    }

    char line[40];

    lcd.setTextColor(ecp_ble_connected() ? TFT_GREEN : TFT_DARKGREY, TFT_BLACK);
    lcd.setCursor(4, 20);
    lcd.print(ecp_ble_connected() ? "BLE: connected" : "BLE: waiting...");

    lcd.setTextColor(WiFi.status() == WL_CONNECTED ? TFT_GREEN : TFT_DARKGREY, TFT_BLACK);
    lcd.setCursor(4, 36);
    lcd.print(WiFi.status() == WL_CONNECTED ? "WiFi: connected" : "WiFi: not set");

    snprintf(line, sizeof(line), "Battery: %umV (%d%%)", bsp_battery_mv(), bsp_battery_level());
    lcd.setTextColor(TFT_WHITE, TFT_BLACK);
    lcd.setCursor(4, 52);
    lcd.print(line);

    bsp_imu_raw_t imu{};
    const bool imu_ok = bsp_imu_ready() && bsp_imu_read(&imu);
    lcd.setTextColor(imu_ok ? TFT_WHITE : TFT_DARKGREY, TFT_BLACK);
    lcd.setCursor(4, 68);
    if (imu_ok) {
        snprintf(line, sizeof(line), "Acc: %d %d %d", imu.ax, imu.ay, imu.az);
    } else {
        snprintf(line, sizeof(line), "Acc: n/a");
    }
    lcd.print(line);

    const uint32_t up_s = millis() / 1000;
    snprintf(line, sizeof(line), "Uptime: %um %02us", up_s / 60, up_s % 60);
    lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    lcd.setCursor(4, 84);
    lcd.print(line);

    snprintf(line, sizeof(line), "Selftest: %d/%d/%d P/W/F",
              bsp_selftest_count(BSP_SELFTEST_PASS),
              bsp_selftest_count(BSP_SELFTEST_WARN),
              bsp_selftest_count(BSP_SELFTEST_FAIL));
    lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
    lcd.setCursor(4, 100);
    lcd.print(line);

}

void render_page(void) {
    switch (s_page) {
        case Page::Home:       render_home(); break;
        case Page::Settings:   render_settings(); break;
        case Page::WifiModal:  render_wifi_modal(); break;
        case Page::AboutModal: render_about_modal(); break;
        case Page::StatusModal: render_status_modal(); break;
        case Page::GravityDemo: break;  // demo_gravity.cpp owns its own screen
        case Page::ScienceLab:
        case Page::Reminder:
        case Page::NetDiagPage:
        case Page::Radio:
        case Page::Music: companion_ui_render(); break;
        case Page::Gemini:     break;  // gemini_app.cpp owns its own screen
        case Page::Racer:      break;  // racer_app owns its frame timing and drawing
        case Page::Starship:   break;  // starship_app owns its frame timing and drawing
    }
    s_need_redraw = false;
}

// Opens one Home item. Shared by the Home page's "enter" and by Gemini's
// open_app tool, so an app opened by voice starts exactly as if tapped.
void enter_home_item(int item) {
    if (item == HOME_SETTINGS) {
        s_page = Page::Settings;
    } else if (item == HOME_GRAVITY) {
        s_page = Page::GravityDemo;
        if (!bsp_demo_gravity_active()) bsp_demo_gravity_toggle();
    } else if (item == HOME_SCIENCE) {
        s_companion_return_page = Page::Home;
        s_page = Page::ScienceLab;
        companion_ui_enter(apps::AppID::SCIENCE_LAB);
    } else if (item == HOME_REMINDER) {
        s_companion_return_page = Page::Home;
        s_page = Page::Reminder;
        companion_ui_enter(apps::AppID::REMINDER);
    } else if (item == HOME_RADIO) {
        s_companion_return_page = Page::Home;
        s_page = Page::Radio;
        companion_ui_enter(apps::AppID::RADIO);
    } else if (item == HOME_MUSIC) {
        s_companion_return_page = Page::Home;
        s_music_query[0] = '\0';
        s_page = Page::Music;
        companion_ui_enter(apps::AppID::MUSIC);
        companion_ui_music_set_query_draft(s_music_query);
    } else if (item == HOME_GEMINI) {
        if (gemini_app_enter()) s_page = Page::Gemini;
    } else if (item == HOME_RACER) {
        s_page = Page::Racer;
        racer_app_begin(millis());
    } else if (item == HOME_STARSHIP) {
        s_page = Page::Starship;
        starship_app_begin(millis());
    }
}

// Gemini's open_app names apps by these labels (lib/gemini_core/gemini/tool_dispatcher.cpp).
int home_item_for_app(const char* app) {
    static const struct {
        const char* app;
        int item;
    } kApps[] = {
        {"Settings", HOME_SETTINGS}, {"Melon", HOME_GRAVITY}, {"Science", HOME_SCIENCE},
        {"Reminder", HOME_REMINDER}, {"Radio", HOME_RADIO},   {"Music", HOME_MUSIC},
        {"Racer", HOME_RACER},       {"Starship", HOME_STARSHIP},
    };
    if (!app) return -1;
    for (const auto& entry : kApps) {
        if (strcmp(entry.app, app) == 0) return entry.item;
    }
    return -1;
}

// ---- state machine -------------------------------------------------
void dispatch_key(const char* key, const char* char_val = "", int16_t x = -1, int16_t y = -1) {
    const Page old_page = s_page;
    const int old_focus = s_settings_focus;
    const int old_home_focus = s_home_focus;
    const uint8_t old_brightness = s_brightness;
    const uint8_t old_volume = s_volume;

    switch (s_page) {
        case Page::Home:
            if (strcmp(key, "down") == 0 || strcmp(key, "right") == 0) {
                s_home_focus = home_carousel_navigate(s_home_focus, 1, millis());
            } else if (strcmp(key, "up") == 0 || strcmp(key, "left") == 0) {
                s_home_focus = home_carousel_navigate(s_home_focus, -1, millis());
            } else if (strcmp(key, "enter") == 0) {
                enter_home_item(s_home_focus);
            }
            break;

        case Page::Settings:
            if (strcmp(key, "down") == 0) {
                s_settings_focus = (s_settings_focus + 1) % SET_ITEM_COUNT;
            } else if (strcmp(key, "up") == 0) {
                s_settings_focus = (s_settings_focus + SET_ITEM_COUNT - 1) % SET_ITEM_COUNT;
            } else if (strcmp(key, "left") == 0) {
                if (s_settings_focus == SET_BRIGHTNESS && s_brightness >= 10) {
                    s_brightness -= 10;
                    bsp_display_set_brightness(s_brightness);
                } else if (s_settings_focus == SET_VOLUME && s_volume >= 10) {
                    s_volume -= 10;
                    bsp_audio_set_volume(s_volume);
                }
            } else if (strcmp(key, "right") == 0) {
                if (s_settings_focus == SET_BRIGHTNESS && s_brightness <= 90) {
                    s_brightness += 10;
                    bsp_display_set_brightness(s_brightness);
                } else if (s_settings_focus == SET_VOLUME && s_volume <= 90) {
                    s_volume += 10;
                    bsp_audio_set_volume(s_volume);
                }
            } else if (strcmp(key, "enter") == 0) {
                if (s_settings_focus == SET_WIFI) {
                    s_page = Page::WifiModal;
                    wifi_start_scan();
                } else if (s_settings_focus == SET_BRIGHTNESS) {
                    s_brightness = (uint8_t)((s_brightness + 10) % 110);
                    bsp_display_set_brightness(s_brightness);
                } else if (s_settings_focus == SET_VOLUME) {
                    s_volume = (uint8_t)((s_volume + 10) % 110);
                    bsp_audio_set_volume(s_volume);
                } else if (s_settings_focus == SET_ABOUT) {
                    s_page = Page::AboutModal;
                } else if (s_settings_focus == SET_NETDIAG) {
                    s_companion_return_page = Page::Settings;
                    s_page = Page::NetDiagPage;
                    companion_ui_enter(apps::AppID::NET_DIAG);
                } else if (s_settings_focus == SET_STATUS) {
                    s_status_rendered = false;
                    s_page = Page::StatusModal;
                }
            } else if (strcmp(key, "back") == 0) {
                s_page = Page::Home;
            }
            break;

        case Page::WifiModal:
            s_need_redraw = true;
            if (strcmp(key, "back") == 0) {
                if (s_wifi_phase == WifiPhase::List) {
                    s_page = Page::Settings;
                } else {
                    s_wifi_phase = WifiPhase::List;
                    ecp_ble_notify_state_now();
                }
            } else if (s_wifi_phase == WifiPhase::List) {
                if (strcmp(key, "down") == 0) {
                    if (s_wifi_scan_count > 0) s_wifi_scan_selected = (s_wifi_scan_selected + 1) % s_wifi_scan_count;
                } else if (strcmp(key, "up") == 0) {
                    if (s_wifi_scan_count > 0) s_wifi_scan_selected = (s_wifi_scan_selected + s_wifi_scan_count - 1) % s_wifi_scan_count;
                } else if (strcmp(key, "enter") == 0) {
                    if (s_wifi_scan_count == 0 && !s_wifi_scanning) {
                        wifi_start_scan();
                    } else if (s_wifi_scan_count > 0) {
                        const WifiScanEntry& entry = s_wifi_scan[s_wifi_scan_selected];
                        strncpy(s_wifi_selected_ssid, entry.ssid, sizeof(s_wifi_selected_ssid) - 1);
                        s_wifi_selected_ssid[sizeof(s_wifi_selected_ssid) - 1] = '\0';
                        if (entry.secure) {
                            s_wifi_phase = WifiPhase::Password;
                            s_wifi_password_plain[0] = '\0';
                            ecp_ble_notify_state_now();
                        } else {
                            s_wifi_password_plain[0] = '\0';
                            WiFi.begin(s_wifi_selected_ssid);
                            ecp::settings::set_wifi_credentials(s_wifi_selected_ssid, "");
                            s_wifi_phase = WifiPhase::Connecting;
                            s_wifi_connect_started_ms = millis();
                        }
                    }
                }
            } else if (s_wifi_phase == WifiPhase::Password) {
                const size_t len = strlen(s_wifi_password_plain);
                if (strcmp(key, "char") == 0 && char_val[0] != '\0' && len < sizeof(s_wifi_password_plain) - 1) {
                    strncat(s_wifi_password_plain, char_val, 1);
                } else if (strcmp(key, "backspace") == 0 && len > 0) {
                    s_wifi_password_plain[len - 1] = '\0';
                } else if (strcmp(key, "enter") == 0) {
                    WiFi.begin(s_wifi_selected_ssid, s_wifi_password_plain);
                    ecp::settings::set_wifi_credentials(s_wifi_selected_ssid, s_wifi_password_plain);
                    s_wifi_phase = WifiPhase::Connecting;
                    s_wifi_connect_started_ms = millis();
                }
            }
            break;

        case Page::AboutModal:
            if (strcmp(key, "back") == 0) s_page = Page::Settings;
            break;

        case Page::StatusModal:
            if (strcmp(key, "back") == 0) s_page = Page::Settings;
            break;

        case Page::ScienceLab:
        case Page::Reminder:
        case Page::NetDiagPage:
        case Page::Radio:
            companion_ui_handle_key(key, x, y);
            if (companion_ui_exit_requested()) {
                companion_ui_end();
                s_page = s_companion_return_page;
            }
            break;

        case Page::Music:
            if (companion_ui_music_awaiting_query()) {
                const size_t len = strlen(s_music_query);
                if (strcmp(key, "char") == 0 && char_val[0] != '\0' &&
                    len < sizeof(s_music_query) - 1) {
                    strncat(s_music_query, char_val, 1);
                    companion_ui_music_set_query_draft(s_music_query);
                } else if (strcmp(key, "backspace") == 0 && len > 0) {
                    s_music_query[len - 1] = '\0';
                    companion_ui_music_set_query_draft(s_music_query);
                } else if (strcmp(key, "enter") == 0 && len > 0) {
                    companion_ui_music_search(s_music_query);
                } else if (strcmp(key, "back") == 0) {
                    companion_ui_handle_key(key);
                }
            } else {
                companion_ui_handle_key(key);
            }
            if (companion_ui_exit_requested()) {
                companion_ui_end();
                s_page = s_companion_return_page;
            }
            break;

        case Page::Gemini:
            // Leaving goes through Gemini's own closing (bsp_interactive_test_step).
            gemini_app_key(key, "press", char_val);
            break;

        case Page::Racer:
            racer_app_handle_key(key, "press");
            if (racer_app_exit_requested()) {
                racer_app_end();
                s_page = Page::Home;
            }
            break;

        case Page::Starship:
            starship_app_handle_key(key, "press");
            if (starship_app_exit_requested()) {
                starship_app_end();
                s_page = Page::Home;
            }
            break;

        case Page::GravityDemo:
            // KEY hold also exits (BOOT-toggle, the demo's own original
            // convention, is handled directly in poll_local_buttons()/
            // bsp_remote_key_event below since it maps to a different key
            // than the rest of this state machine uses). KEY tap and the
            // BLE remote "enter" key both pause/resume the game; the game
            // itself decides what that means.
            if (strcmp(key, "back") == 0) {
                if (bsp_demo_gravity_active()) bsp_demo_gravity_toggle();
                s_page = Page::Home;
            } else if (strcmp(key, "enter") == 0) {
                bsp_demo_gravity_key("enter");
            }
            break;
    }

    if (old_page == Page::Home && s_page != Page::Home) {
        home_carousel_stop(s_home_focus);
    } else if (old_page != Page::Home && s_page == Page::Home) {
        home_carousel_set_focus(s_home_focus);
    }

    if (s_page != old_page || s_settings_focus != old_focus ||
        s_home_focus != old_home_focus ||
        s_brightness != old_brightness || s_volume != old_volume) {
        s_need_redraw = true;
    }
}

int hit_test_row(uint16_t touch_y, int first_y, int row_h, int count) {
    if (touch_y < first_y) return -1;
    const int index = (touch_y - first_y) / row_h;
    return (index >= 0 && index < count) ? index : -1;
}

void poll_touch(void) {
    bsp_touch_point_t p{};
    static bool touch_down_prev = false;
    static bool home_gesture_active = false;
    static uint16_t home_start_x = 0;
    static uint16_t home_start_y = 0;
    static uint16_t home_last_x = 0;
    static uint16_t home_last_y = 0;
    static uint32_t home_started_ms = 0;

    constexpr int HOME_SWIPE_MIN_DX = 28;
    constexpr int HOME_TAP_MAX_MOVE = 12;
    constexpr uint32_t HOME_TAP_MAX_MS = 600;

    const bool touch_down = bsp_touch_read(&p);

    // Radio classifies a full gesture, then uses the same dispatch path as
    // local buttons and BLE. An incomplete swipe must never confirm a row.
    static bool radio_gesture = false;
    static uint16_t radio_x = 0, radio_y = 0, radio_last_x = 0, radio_last_y = 0;
    static uint16_t radio_max_move = 0;
    static uint32_t radio_started = 0;
    if (s_page == Page::Radio) {
        if (touch_down && !touch_down_prev) {
            radio_gesture = true;
            radio_x = radio_last_x = p.x;
            radio_y = radio_last_y = p.y;
            radio_max_move = 0;
            radio_started = millis();
        } else if (touch_down && radio_gesture) {
            radio_last_x = p.x;
            radio_last_y = p.y;
            const int move = max(abs(static_cast<int>(p.x) - radio_x), abs(static_cast<int>(p.y) - radio_y));
            if (move > radio_max_move) radio_max_move = move;
        } else if (!touch_down && touch_down_prev && radio_gesture) {
            radio_gesture = false;
            const int dx = static_cast<int>(radio_last_x) - radio_x;
            const int dy = static_cast<int>(radio_last_y) - radio_y;
            const uint32_t duration = millis() - radio_started;
            if (abs(dx) >= 28 && abs(dx) > abs(dy)) dispatch_key(dx < 0 ? "right" : "left");
            else if (abs(dy) >= 28) dispatch_key(dy < 0 ? "up" : "down");
            else if (radio_max_move <= 12 && duration >= 800) dispatch_key("back");
            else if (radio_max_move <= 12 && duration <= 600) dispatch_key("enter", "", radio_last_x, radio_last_y);
        }
        home_gesture_active = false;
        touch_down_prev = touch_down;
        return;
    }
    radio_gesture = false;

    if (s_page == Page::Gemini) {
        gemini_app_touch(touch_down, p.x, p.y);
        home_gesture_active = false;
        touch_down_prev = touch_down;
        return;
    }

    // Home classifies the complete press/release path so a horizontal swipe
    // cannot accidentally open the item under the finger.  It emits only
    // semantic keys; page transitions remain centralized in dispatch_key().
    if (s_page == Page::Home) {
        if (touch_down && !touch_down_prev) {
            home_gesture_active = true;
            home_start_x = home_last_x = p.x;
            home_start_y = home_last_y = p.y;
            home_started_ms = millis();
        } else if (touch_down && home_gesture_active) {
            home_last_x = p.x;
            home_last_y = p.y;
        } else if (!touch_down && touch_down_prev && home_gesture_active) {
            const int dx = static_cast<int>(home_last_x) - static_cast<int>(home_start_x);
            const int dy = static_cast<int>(home_last_y) - static_cast<int>(home_start_y);
            const int abs_dx = abs(dx);
            const int abs_dy = abs(dy);
            const uint32_t duration = millis() - home_started_ms;
            home_gesture_active = false;

            if (abs_dx >= HOME_SWIPE_MIN_DX && abs_dx > abs_dy) {
                dispatch_key(dx < 0 ? "right" : "left");
            } else if (abs_dx <= HOME_TAP_MAX_MOVE &&
                       abs_dy <= HOME_TAP_MAX_MOVE &&
                       duration <= HOME_TAP_MAX_MS) {
                switch (home_carousel_hit_test(home_last_x, home_last_y)) {
                    case HomeCarouselHit::Previous:
                        dispatch_key("left");
                        break;
                    case HomeCarouselHit::Current:
                        dispatch_key("enter");
                        break;
                    case HomeCarouselHit::Next:
                        dispatch_key("right");
                        break;
                    case HomeCarouselHit::None:
                        break;
                }
            }
        }
        touch_down_prev = touch_down;
        return;
    }

    // Settings and WiFi retain their existing row-tap behavior.  Hold/drag/
    // release do not repeat it.
    if (!touch_down) home_gesture_active = false;
    if (touch_down && !touch_down_prev) {
        int row = -1;
        switch (s_page) {
            case Page::Settings:
                row = hit_test_row(p.y, SETTINGS_FIRST_Y, SETTINGS_ROW_H, SET_ITEM_COUNT);
                if (row >= 0) {
                    s_settings_focus = row;
                    dispatch_key("enter");
                }
                break;

            case Page::WifiModal:
                if (s_wifi_phase == WifiPhase::List && s_wifi_scan_count > 0) {
                    row = hit_test_row(p.y, WIFI_FIRST_Y, WIFI_ROW_H, s_wifi_scan_count);
                    if (row >= 0) {
                        s_wifi_scan_selected = row;
                        dispatch_key("enter");
                    }
                }
                break;

            case Page::AboutModal:
            case Page::StatusModal:
            case Page::GravityDemo:
            case Page::Gemini:
            case Page::Home:
                break;

            case Page::Racer:
                racer_app_handle_touch(p.x, p.y, true);
                break;

            case Page::Starship:
                starship_app_handle_touch(p.x, p.y, true);
                break;

            case Page::ScienceLab:
            case Page::Reminder:
            case Page::NetDiagPage:
            case Page::Radio:
            case Page::Music: {
                core::Intent intent{};
                intent.x = static_cast<int16_t>(p.x);
                intent.y = static_cast<int16_t>(p.y);
                intent.timestamp = millis();
                switch (p.gesture) {
                    case 0x01: intent.type = core::IntentType::SWIPE_UP; break;
                    case 0x02: intent.type = core::IntentType::SWIPE_DOWN; break;
                    case 0x03: intent.type = core::IntentType::SWIPE_LEFT; break;
                    case 0x04: intent.type = core::IntentType::SWIPE_RIGHT; break;
                    case 0x05: intent.type = core::IntentType::TAP; break;
                    case 0x0B: intent.type = core::IntentType::DOUBLE_TAP; break;
                    case 0x0C: intent.type = core::IntentType::LONG_PRESS; break;
                    default: break;
                }
                if (intent.type != core::IntentType::NONE) {
                    companion_ui_handle_intent(intent);
                }
                break;
            }
        }

        if (row >= 0) s_need_redraw = true;
    }
    touch_down_prev = touch_down;
}

// ---- local 2-button fallback -------------------------------------------
// PWR is reserved repo-wide for long-press power-off (src/main.cpp).
//   BOOT tap   -> "down" on Home/Settings/WiFi-list; on GravityDemo, BOOT
//                 instead exits the demo directly (matches the demo's own
//                 pre-existing convention, boards/touch_lcd_154/demo_gravity.cpp,
//                 rather than repurposing it as "down" mid-demo).
//   KEY tap    -> "enter"
//   KEY hold   -> "back"
constexpr uint32_t KEY_HOLD_MS = 600;
constexpr uint32_t DEBOUNCE_MS = 30;

void poll_local_buttons(void) {
    static bool boot_prev = false;
    static uint32_t boot_edge_at = 0;
    const bool boot_now = bsp_button_pressed(BSP_BTN_BOOT);
    if (boot_now != boot_prev && millis() - boot_edge_at > DEBOUNCE_MS) {
        boot_edge_at = millis();
        boot_prev = boot_now;
        if (boot_now) {
            if (s_page == Page::GravityDemo) {
                if (bsp_demo_gravity_active()) bsp_demo_gravity_toggle();
                s_page = Page::Home;
                s_need_redraw = true;
            } else if (s_page == Page::Gemini) {
                gemini_app_key("next", "press", "");
            } else {
                dispatch_key("down");
            }
        }
    }

    static bool key_prev = false;
    static uint32_t key_down_at = 0;
    static bool key_back_fired = false;
    const bool key_now = bsp_button_pressed(BSP_BTN_A);
    if (key_now && !key_prev) {
        key_down_at = millis();
        key_back_fired = false;
    }
    if (key_now && !key_back_fired && millis() - key_down_at > KEY_HOLD_MS) {
        dispatch_key("back");
        key_back_fired = true;
    }
    if (!key_now && key_prev && !key_back_fired) {
        dispatch_key("enter");
    }
    key_prev = key_now;
}

// Gemini step: closing hands over to the next app or to Home; a BLE
// controller that disappears lets go of whatever it held.
void gemini_poll() {
    static bool remote_was_connected = false;
    const bool remote_connected = ecp_ble_connected();
    if (remote_was_connected && !remote_connected) gemini_app_remote_lost();
    remote_was_connected = remote_connected;

    gemini_app_step();
    const char* open_app = nullptr;
    char query[sizeof(s_music_query)];
    if (!gemini_app_take_exit(&open_app, query, sizeof(query))) return;
    gemini_app_exit();
    s_page = Page::Home;
    const int item = home_item_for_app(open_app);
    if (item >= 0) {
        s_home_focus = item;
        enter_home_item(item);
    }
    // open_app with a query: Music searches at once, as if it had been typed
    // and entered there (the same path as the local keys and BLE input).
    if (s_page == Page::Music && query[0] != '\0' && companion_ui_music_awaiting_query()) {
        strncpy(s_music_query, query, sizeof(s_music_query) - 1);
        s_music_query[sizeof(s_music_query) - 1] = '\0';
        companion_ui_music_set_query_draft(s_music_query);
        companion_ui_music_search(s_music_query);
    }
    if (s_page == Page::Home) home_carousel_set_focus(s_home_focus);
    s_need_redraw = true;
    ecp_ble_notify_state_now();
}

void show_startup_splash(void) {
    if (esp_reset_reason() != ESP_RST_POWERON) return;

    const int cx = lcd.width() / 2;
    const int cy = lcd.height() / 2 - 8;
    for (int frame = 0; frame < 5; frame++) {
        lcd.fillScreen(TFT_BLACK);
        lcd.drawCircle(cx, cy, 48, TFT_DARKCYAN);
        lcd.drawCircle(cx, cy, 34 + frame * 2, TFT_CYAN);
        lcd.fillCircle(cx, cy, 10 + frame * 2, TFT_DARKGREEN);

        lcd.setTextColor(TFT_WHITE, TFT_BLACK);
        lcd.setTextSize(1);
        lcd.setCursor(4, lcd.height() - 48);
        lcd.print(BSP_BOARD_ID);
        lcd.setTextColor(TFT_LIGHTGREY, TFT_BLACK);
        lcd.setCursor(4, lcd.height() - 32);
        lcd.print(bsp_version_string());
        delay(100);
    }

#if BSP_HAS_AUDIO_OUT
    if (bsp_audio_ready()) {
        bsp_audio_tone(880, 80);
        bsp_audio_tone(1318, 100);
    }
#endif
    delay(250);
}

}  // namespace

// ---- BLE remote hooks (extern "C", weak-symbol overrides) --------------
// Racer, Starship, and GravityDemo (Melon Bullet) all consume the six-axis
// hook -- GravityDemo used to be the one exception (it was a local-only IMU
// diagnostic), but now that it's gameplay rather than a calibration judge,
// the Standard Input Equivalence Principle applies to it like any other
// page: a BLE controller's tilt must steer the bullet the same way local
// tilt does.

extern "C" void bsp_remote_key_event(const char* key, const char* event, const char* char_val) {
    if (s_page == Page::Gemini) {
        gemini_app_key(key, event, char_val);  // needs down/up: "space" is held to talk
        return;
    }
    if (s_page == Page::Racer) {
        racer_app_handle_key(key, event);
        return;
    }
    if (s_page == Page::Starship) {
        starship_app_handle_key(key, event);
        return;
    }
    if (strcmp(event, "press") != 0 && strcmp(event, "down") != 0) return;
    dispatch_key(key, char_val);
}

extern "C" void bsp_remote_text_event(const char* session, const char* text, bool final) {
    if (s_page == Page::Gemini) gemini_app_text(session, text, final);
}

extern "C" void bsp_remote_imu6_event(uint32_t seq, int16_t ax, int16_t ay, int16_t az,
                                       int16_t gx, int16_t gy, int16_t gz) {
    if (s_page == Page::Racer) {
        racer_app_handle_remote_imu(seq, ax, ay, az, gx, gy, gz, millis());
        return;
    }
    if (s_page == Page::Starship) {
        starship_app_handle_remote_imu(seq, ax, ay, az, gx, gy, gz, millis());
        return;
    }
    if (s_page == Page::GravityDemo) {
        bsp_demo_gravity_remote_imu(seq, ax, ay, az, gx, gy, gz, millis());
        return;
    }
}

extern "C" void bsp_remote_imu_disconnected(void) {
    racer_app_handle_remote_disconnect();
    starship_app_handle_remote_disconnect();
    bsp_demo_gravity_remote_disconnect();
}

extern "C" void bsp_remote_volume_event(uint8_t volume) {
    s_volume = volume;
    bsp_audio_set_volume(s_volume);
    s_need_redraw = true;
}

// Gemini's brightness and volume tools (gemini_device.cpp) change the same
// values the Settings page shows. Like Settings, neither is written to NVS.
void launcher_apply_brightness(uint8_t percent) {
    s_brightness = percent > 100 ? 100 : percent;
    bsp_display_set_brightness(s_brightness);
}

void launcher_apply_volume(uint8_t percent) {
    s_volume = percent > 100 ? 100 : percent;
    bsp_audio_set_volume(s_volume);
}

extern "C" void bsp_app_state_json(JsonObject& app) {
    // Kept to just 2 fields (matches amoled_206/lcd_085/epaper_154): this
    // board's overall state.get payload (wifi/battery/settings/app combined)
    // sits close to ecosystem_ble.cpp's 256-byte notify limit -- a 3rd field
    // here (home_focus) pushed a real run over it (268 B), truncating the
    // notify and hanging tools/ble_protocol_regression.py on state.get.
    if ((s_page == Page::ScienceLab || s_page == Page::Reminder ||
         s_page == Page::NetDiagPage || s_page == Page::Radio ||
         s_page == Page::Music) &&
        companion_ui_active_app_name() != nullptr) {
        app.clear();
        app["id"] = companion_ui_active_app_name();
        app["state"] = "active";
        if (s_page == Page::Radio) app["rc"] = companion_ui_radio_category();
        return;
    }
    if (s_page == Page::Racer) {
        app.clear();
        app["id"] = "racer";
        app["state"] = racer_app_state_name();
        return;
    }
    if (s_page == Page::Starship) {
        app.clear();
        app["id"] = "starship";
        app["state"] = starship_app_state_name();
        return;
    }
    if (s_page == Page::Gemini) {
        app.clear();
        app["id"] = "gemini";
        app["state"] = gemini_app_state_name();
        return;
    }
    app["page"] = (int)s_page;
    app["settings_focus"] = s_settings_focus;
}

extern "C" void bsp_text_prompt_state(JsonObject& state) {
    if (s_page == Page::WifiModal && s_wifi_phase == WifiPhase::Password) {
        JsonObject prompt = state["text_prompt"].to<JsonObject>();
        prompt["session"] = "wifi.password";
        prompt["label"] = s_wifi_selected_ssid;
        prompt["password"] = true;
    } else if (s_page == Page::Music && companion_ui_music_awaiting_query()) {
        JsonObject prompt = state["text_prompt"].to<JsonObject>();
        prompt["session"] = "music.search";
        prompt["label"] = "Search";
        prompt["password"] = false;
    } else if (s_page == Page::Gemini) {
        gemini_app_text_prompt(state);
    }
}

// ---- launcher entry points, called generically from src/main.cpp -------
// (gated there on BSP_INTERACTIVE_LAUNCHER, defined for this board in
// bsp_caps.h).

bool bsp_interactive_test_active(void) {
    return true;
}

void bsp_interactive_test_step(void) {
    poll_local_buttons();
    poll_touch();
    home_status_step();

    if (s_page == Page::ScienceLab || s_page == Page::Reminder ||
        s_page == Page::NetDiagPage || s_page == Page::Radio ||
        s_page == Page::Music) {
        if (companion_ui_exit_requested()) {
            companion_ui_end();
            s_page = s_companion_return_page;
            if (s_page == Page::Home) home_carousel_set_focus(s_home_focus);
            s_need_redraw = true;
        } else {
            companion_ui_step();
        }
        return;
    }

    if (s_page == Page::Racer) {
        racer_app_step(millis());
        if (racer_app_exit_requested()) {
            racer_app_end();
            s_page = Page::Home;
            home_carousel_set_focus(s_home_focus);
            s_need_redraw = true;
        }
        return;
    }

    if (s_page == Page::Starship) {
        starship_app_step(millis());
        if (starship_app_exit_requested()) {
            starship_app_end();
            s_page = Page::Home;
            home_carousel_set_focus(s_home_focus);
            s_need_redraw = true;
        }
        return;
    }

    if (s_page == Page::WifiModal && s_wifi_scanning) wifi_poll_scan();

    if (s_page == Page::WifiModal && s_wifi_phase == WifiPhase::Connecting) {
        static uint32_t last_poll = 0;
        if (millis() - last_poll > WIFI_CONNECT_POLL_MS) {
            last_poll = millis();
            draw_wifi_connect_status();
        }
    }

    if (s_page == Page::GravityDemo) {
        bsp_demo_gravity_step();
        return;  // demo owns the screen every frame; skip render() below
    }

    if (s_page == Page::Gemini) {
        gemini_poll();
        if (s_page == Page::Gemini) return;  // Gemini owns the screen
    }

    if (s_page == Page::StatusModal) {
        static uint32_t last_refresh = 0;
        if (millis() - last_refresh > 500) {
            last_refresh = millis();
            s_need_redraw = true;
        }
    }

    if (s_page == Page::Home && home_carousel_active() &&
        home_carousel_tick(millis())) {
        s_need_redraw = true;
    }

    if (s_page == Page::Home) {
        static uint32_t last_home_refresh = 0;
        if (millis() - last_home_refresh >= 1000) {
            last_home_refresh = millis();
            s_need_redraw = true;
        }
    }

    if (s_need_redraw) render_page();
}

void bsp_interactive_test_show_launcher(void) {
    show_startup_splash();
    start_saved_or_default_wifi();
    home_status_begin();
    s_page = Page::Home;
    home_carousel_set_focus(s_home_focus);
    s_need_redraw = true;
    render_page();
}
