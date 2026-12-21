/**
 * @file bsp.h
 * @brief Board Support Package – Abstract C API
 *
 * Every board must implement these functions in its board.cpp.
 * The ecosystem libraries (BLE transport, protocol dispatcher)
 * call them to interact with board-specific hardware without
 * knowing which board they are running on.
 *
 * @note All functions use C linkage (extern "C") for cross-TU
 *       compatibility regardless of C/C++ compilation.
 *
 * @see bsp_types.h for shared type definitions
 * @see bsp_version.h for compile-time version validation
 */
#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stdarg.h>

#include "bsp_types.h"
#include "bsp_version.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ── 板级基础与电源 ───────────────────────────────────────── */
/** @brief Initialize board hardware (power rails, GPIO, PMIC).
 *  Must be called first in setup(). */
void        bsp_board_init(void);

/** @brief Trigger hardware power-off (deep sleep or PMIC shutdown). */
void        bsp_power_off(void);

/** @brief Set audio output volume.
 *  @param volume 0–100 percentage. Boards without audio ignore this. */
void        bsp_audio_set_volume(uint8_t volume);

/** @brief Set display backlight brightness.
 *  @param brightness 0–100 percentage. E-paper boards ignore this. */
void        bsp_display_set_brightness(uint8_t brightness);

/** @brief Root certificates every TLS client on the board verifies servers
 *  against (ESP x509 bundle format, the Mozilla list in boards/<board>/certs).
 *
 *  Before returning, the board installs the bundle once as the trust store of
 *  WiFiClientSecure's bundle check (arduino_esp_crt_bundle_*); later calls only
 *  return the pointer. That index is a single global that each
 *  arduino_esp_crt_bundle_set() / WiFiClientSecure::setCACertBundle() call
 *  frees and rebuilds while another task's handshake may be reading it, so
 *  nothing but this function may install, replace or detach it.
 *
 *  @return The bundle, or NULL if the board has none. A caller that gets NULL
 *          must fail its request: never fall back to setInsecure() or to a
 *          connection without a CA. */
const uint8_t* bsp_tls_ca_bundle(void);

/** @brief Check if a button is currently pressed.
 *  @param b Button identifier (BSP_BTN_BOOT, BSP_BTN_A, etc.)
 *  @return true if pressed, false if released or button doesn't exist. */
bool        bsp_button_pressed(bsp_btn_t b);

/** @brief Get the silk-screen label of a button.
 *  @param b Button identifier.
 *  @return Button name string, or NULL if the board lacks this button. */
const char* bsp_button_name(bsp_btn_t b);

/* ── 自检汇报（实现在 lib/bsp_core/selftest.cpp，板级共用） ──
 * 所有自检项必须走 bsp_selftest_report()，不要直接 bsp_ui_printf 打 [PASS] ——
 * 否则计数器统计不到，串口日志末尾的 "N PASS / M WARN / K FAIL" 就会失真，
 * 而那一行正是 EVALUATION.md B2 的判读依据。
 */
void bsp_selftest_begin(void);
void bsp_selftest_set_silent(bool silent);
void bsp_selftest_report(bsp_selftest_result_t r, const char* name, const char* fmt, ...);
void bsp_selftest_summary(void);   /* 打印汇总行 */
int  bsp_selftest_count(bsp_selftest_result_t r);

/* 板级专属自检项，由各板 selftest.cpp 实现 */
void bsp_selftest_board_specific(void);

/* ── UI抽象层（共享层自检汇报使用，板级做具体实现） ───────── */
void     bsp_ui_init(void);
void     bsp_ui_clear(void);
void     bsp_ui_printf(const char* fmt, ...);              /* 追加一行，自动滚动 */
void     bsp_ui_status(int line, const char* fmt, ...);    /* 定位行覆盖写 */
void     bsp_ui_bar(int slot, uint16_t value, uint16_t max);
void     bsp_ui_flush(void);       /* 墨水屏在此真正刷屏；LCD 上是空实现 */
uint16_t bsp_ui_cols(void);
uint16_t bsp_ui_rows(void);

/* Optional RGB LED surface. Calls are guarded by BSP_HAS_RGB_LED. */
void     bsp_led_init(uint8_t brightness);
void     bsp_led_brightness(uint8_t brightness);
void     bsp_led_set(uint8_t index, uint8_t r, uint8_t g, uint8_t b);
void     bsp_led_all(uint8_t r, uint8_t g, uint8_t b);
void     bsp_led_clear(void);
void     bsp_led_rainbow_step(void);
void     bsp_led_selftest_sweep(void);

/* Optional ECP remote-IMU surfaces. The BLE transport provides weak no-op
 * defaults; a board app may override these without coupling the transport to
 * board pin headers or game code. */
void bsp_remote_imu_event(int16_t ax, int16_t ay, int16_t az);
void bsp_remote_imu6_event(uint32_t seq,
                           int16_t ax, int16_t ay, int16_t az,
                           int16_t gx, int16_t gy, int16_t gz);
void bsp_remote_imu_disconnected(void);

#ifdef __cplusplus
}
#endif
