#pragma once

#define BSP_BOARD_ID            "touch_lcd_154"
#define BSP_BOARD_NAME          "Waveshare ESP32-S3-Touch-LCD-1.54"
#define BSP_BOARD_MODULE        "ESP32-S3R8 (16MB Flash / 8MB PSRAM)"

#define BSP_BOARD_VER_MAJOR     0
#define BSP_BOARD_VER_MINOR     23
#define BSP_BOARD_VER_PATCH     0

#define BSP_BOARD_API_MAJOR     1
#define BSP_BOARD_MATURITY      "draft"

#define BSP_HAS_DISPLAY         1
#define BSP_HAS_BACKLIGHT       1
#define BSP_UI_REALTIME         1
#define BSP_HAS_TOUCH           1
#define BSP_HAS_AUDIO_OUT       1
#define BSP_HAS_AUDIO_IN        1
#define BSP_HAS_RGB_LED         0
#define BSP_HAS_SDCARD          1
#define BSP_HAS_BATTERY         1
#define BSP_HAS_PWR_LATCH       1
#define BSP_HAS_IMU             1
#define BSP_HAS_WIFI            1

// BLE v0.4 Capabilities
#define BSP_CAP_INPUT_REMOTE_KEY  1
#define BSP_CAP_INPUT_REMOTE_IMU  1
#define BSP_CAP_INPUT_REMOTE_TEXT 1
#define BSP_CAP_CONFIG_WIFI       1
#define BSP_CAP_CONFIG_VOLUME     1
#define BSP_CAP_CONFIG_BRIGHTNESS 1
#define BSP_CAP_UI_NAV            1
#define BSP_CAP_APP_DEMO          1

#define BSP_DEMO_GRAVITY        1
#define BSP_DEMO_BENCH          1
#define BSP_BENCH_ONLY          0
#define BSP_UI_STATUS_LINE      16

// Settings screen + BLE remote control (docs/BLE_INPUT_AND_UI_ROADMAP.md
// Phase 5), same shared src/main.cpp switch amoled_206/lcd_085/epaper_154
// use. Absorbs the pre-existing BSP_DEMO_GRAVITY tool as a Home entry --
// see boards/touch_lcd_154/interactive_test.cpp's file header for why that
// was necessary (bsp_interactive_test_active() being permanently true makes
// the old BOOT-edge #if BSP_DEMO_GRAVITY block in src/main.cpp unreachable,
// same failure mode the PWR-power-off fix addressed).
#define BSP_INTERACTIVE_LAUNCHER 1
