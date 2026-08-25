#include <Arduino.h>
#include <esp_task_wdt.h>
#include "bsp.h"
#if !(defined(BSP_AUDIO_PIPELINE_APP) && BSP_AUDIO_PIPELINE_APP)
#include "ecosystem_ble.h"
#endif

// 板级可选能力声明（bsp.h 未收录的部分，供 main 组合）
// 调用点一律包在 #if BSP_HAS_* / #if BSP_UI_REALTIME 内
void bsp_display_calibration_pattern(void);
#if defined(BSP_HAS_EPD_VISIBLE_SMOKE_TEST) && BSP_HAS_EPD_VISIBLE_SMOKE_TEST
void epd_visible_smoke_test(void);
#endif
bool bsp_audio_init(uint32_t sample_rate, int volume);
bool bsp_mic_init(uint8_t gain_db);
bool bsp_audio_ready(void);
void bsp_audio_beep_startup(void);
void bsp_audio_tone(uint32_t freq, uint32_t ms, uint8_t amp = 40);
void bsp_led_selftest_sweep(void);
void bsp_led_rainbow_step(void);
void bsp_led_clear(void);
void bsp_button_monitor(void);
void bsp_mic_meter(void);
bool bsp_touch_init(void);
void bsp_touch_monitor(void);
void bsp_epaper_154_interactive_test_app(void);
#if defined(BSP_AUDIO_PIPELINE_APP) && BSP_AUDIO_PIPELINE_APP
void podcast_app_begin(void);
void podcast_app_loop(void);
#endif
bool bsp_imu_init(void);
bool bsp_interactive_test_active(void);
void bsp_interactive_test_step(void);
void bsp_interactive_test_show_launcher(void);
uint32_t bsp_battery_mv(void);
int bsp_battery_level(void);
bool bsp_charge_raw(void);
void bsp_aac_phase2_probe_step(void);
void bsp_aac_phase3_test_step(void);
#if BSP_DEMO_BENCH
void bsp_bench_poll(void);
void bsp_bench_banner(void);
void bsp_bench_menu(void);
#endif

/* Melon Bullet 小游戏（板级可选，原「重力小球」IMU 轴判读工具，
 * 2026-08-25 改造，见 demo_gravity.cpp 文件头）。BOOT 键进出，默认关闭。
 * 开着的时候它独占屏幕 —— 电平条与电池行会画在游戏画面上面，
 * 而这块屏幕本来就小，盖住了就没法玩。 */
#if BSP_DEMO_GRAVITY
bool bsp_demo_gravity_active(void);
void bsp_demo_gravity_toggle(void);
void bsp_demo_gravity_step(void);
#else
#define bsp_demo_gravity_active() false
#endif

/* 电池状态刷新行的屏幕行号。**必须由板级给出**，因为它取决于该板自检有几项：
 * 版本行 + N 项 + 汇总行占满 line 0..N+1，状态行只能从 N+2 起。
 * 压到汇总行上去，EVALUATION.md B2/B3 的判读锚点就没了。
 *
 * v0.17.0 之前这里写死 14。touch_lcd_154 从 11 项一路加到 13 项，
 * 14 恰好正中汇总行 —— 而这个错在屏幕上表现为「汇总行不见了」，
 * 不是编译错误。板级不定义就退回 14，与改动前行为一致。 */
#ifndef BSP_UI_STATUS_LINE
#define BSP_UI_STATUS_LINE 14
#endif

#ifndef BSP_DISPLAY_BOOT_CALIBRATION
#define BSP_DISPLAY_BOOT_CALIBRATION 1
#endif

/* ── Watchdog ──────────────────────────────────────────────── */
static const uint32_t WDT_TIMEOUT_S = 30;  // 30 seconds watchdog timeout

void setup()
{
    bsp_board_init();      // 必须第一句：拉高电源锁存
    bsp_ui_init();

    // Enable Task Watchdog Timer
    esp_task_wdt_init(WDT_TIMEOUT_S, true);  // true = panic on timeout
    esp_task_wdt_add(NULL);  // Subscribe current task (loopTask)

    Serial.begin(115200);
    uint32_t t0 = millis();
    while (!Serial && millis() - t0 < 2000) delay(10);   // 等 USB CDC

    Serial.println(bsp_version_string());

#if defined(BSP_AUDIO_PIPELINE_APP) && BSP_AUDIO_PIPELINE_APP
    podcast_app_begin();
    return;
#endif

#if BSP_HAS_DISPLAY && BSP_DISPLAY_BOOT_CALIBRATION && !(defined(BSP_EPAPER_INTERACTIVE_TEST_APP) && BSP_EPAPER_INTERACTIVE_TEST_APP)
#if defined(BSP_HAS_EPD_VISIBLE_SMOKE_TEST) && BSP_HAS_EPD_VISIBLE_SMOKE_TEST
    epd_visible_smoke_test();
#else
    bsp_display_calibration_pattern();
#endif
    delay(3000);
#endif

    bsp_ui_clear();
    bsp_ui_printf("%s\n", bsp_version_string());

    /* 音频与录音在这里初始化。**这一句以前不存在** —— 板级 audio.cpp 写好了、
     * 能力宏也置了 1，但全仓库没有任何地方调 bsp_audio_init()，于是 s_ready 恒为
     * false：开机不响、自检 Audio/Mic 两项必 FAIL，而代码看上去一切正常。
     * 隔壁 esp32-system-embedded 项目在实机上撞过同一个坑，那边的注释是
     * 「every "no audio" symptom was this line's absence, not a missing decoder」。
     *
     * 放在 main 而不是 bsp_board_init()：初始化外设是应用的决定（要不要用音频、
     * 用多高采样率），而 bsp_board_init() 的职责是让板子活下来（电源锁存）。
     * 16kHz 是 0.85 实机验证过的速率，也是 ES7210 录音侧需要的；两颗芯片共用
     * MCLK/BCLK/LRCK，这一次调用装的是它们共用的那个全双工 I2S。 */
#if BSP_HAS_AUDIO_OUT
    if (!bsp_audio_init(16000, 75)) {
        Serial.println("[audio] 初始化失败，本次开机不会有声音");
    }
#endif

#if BSP_HAS_AUDIO_IN
    bsp_mic_init(24);      /* 必须在 bsp_audio_init() 之后：I2S 由放音侧安装 */
#endif

#if BSP_HAS_AUDIO_OUT
    if (bsp_audio_ready()) {
        bsp_audio_beep_startup();
    }
#endif

#if BSP_HAS_RGB_LED
    bsp_led_selftest_sweep();
#endif

    /* 触摸。与音频同理，初始化外设是应用的决定，不放进 bsp_board_init()。
     * 这里失败不影响后续：自检的 Touch 项会自己再 init 一次并给出结论。 */
#if BSP_HAS_TOUCH
    if (!bsp_touch_init()) {
        Serial.println("[touch] 初始化失败，本次开机无触摸");
    }
#endif

#if BSP_HAS_IMU
    bsp_imu_init();
#endif

#if defined(BSP_EPAPER_INTERACTIVE_TEST_APP) && BSP_EPAPER_INTERACTIVE_TEST_APP
    /* ePaper 的交互测试应用会占据 setup()，所以在进入它之前启动公共
     * BLE 服务；其无线任务继续由 NimBLE/FreeRTOS 调度。 */
    /* BLE init with retry – up to 3 attempts with exponential backoff.
     * BLE is the primary communication channel; running without it
     * means the device is unreachable. Log clearly so field diagnosis
     * can distinguish "BLE never started" from "BLE started then died". */
    {
        bool ble_ok = false;
#if !(defined(BSP_AUDIO_PIPELINE_APP) && BSP_AUDIO_PIPELINE_APP)
        for (int attempt = 1; attempt <= 3 && !ble_ok; attempt++) {
            ble_ok = ecp_ble_begin();
            if (!ble_ok) {
                Serial.printf("[BLE] init attempt %d/3 FAILED\n", attempt);
                delay(500 * attempt);  // exponential backoff: 500, 1000, 1500ms
            }
        }
#endif
        if (!ble_ok) {
            Serial.println("[BLE] ALL ATTEMPTS FAILED - device unreachable via BLE");
#if BSP_HAS_DISPLAY
            bsp_ui_printf("[WARN] BLE init failed\n");
            bsp_ui_flush();
#endif
        }
    }
    bsp_epaper_154_interactive_test_app();
    return;
#endif

#if defined(BSP_BENCH_ONLY) && BSP_BENCH_ONLY
    bsp_ui_clear();
    bsp_ui_printf("%s\n", bsp_version_string());
    bsp_ui_printf("BENCH ONLY\n");
#if BSP_DEMO_BENCH
    bsp_bench_banner();
    bsp_bench_menu();
#endif
    return;
#endif

#if defined(BSP_INTERACTIVE_LAUNCHER) && BSP_INTERACTIVE_LAUNCHER
    bsp_selftest_set_silent(true);
#endif
    bsp_selftest_begin();
    bsp_selftest_board_specific();
    bsp_selftest_summary();      // Keep "N PASS / M WARN / K FAIL" as the regression anchor.
#if defined(BSP_INTERACTIVE_LAUNCHER) && BSP_INTERACTIVE_LAUNCHER
    bsp_selftest_set_silent(false);
#else
    bsp_ui_flush();
#endif
    /* BLE init with retry – up to 3 attempts with exponential backoff.
     * BLE is the primary communication channel; running without it
     * means the device is unreachable. Log clearly so field diagnosis
     * can distinguish "BLE never started" from "BLE started then died". */
    {
        bool ble_ok = false;
#if !(defined(BSP_AUDIO_PIPELINE_APP) && BSP_AUDIO_PIPELINE_APP)
        for (int attempt = 1; attempt <= 3 && !ble_ok; attempt++) {
            ble_ok = ecp_ble_begin();
            if (!ble_ok) {
                Serial.printf("[BLE] init attempt %d/3 FAILED\n", attempt);
                delay(500 * attempt);  // exponential backoff: 500, 1000, 1500ms
            }
        }
#endif
        if (!ble_ok) {
            Serial.println("[BLE] ALL ATTEMPTS FAILED - device unreachable via BLE");
#if BSP_HAS_DISPLAY
            bsp_ui_printf("[WARN] BLE init failed\n");
            bsp_ui_flush();
#endif
        }
    }

    /* 判读工具得让人知道它在。**放在汇总行之后**，别插进自检行里 ——
     * 汇总行是 EVALUATION.md B2/B3 的锚点，它前面多一行就要多解释一行。
     *
     * 只在没有交互式启动器接管 BOOT 键时打这行：BSP_INTERACTIVE_LAUNCHER
     * 打开时，BOOT 在 Home 页是「移动焦点」，不再是「直接进 demo」——
     * 得从 Home 菜单选中 Gravity Ball Demo 才能进去（见对应板的
     * interactive_test.cpp）。两种入口方式不一样，提示语跟着分开，
     * 免得像 v0.22.0 之前那样把「按 BOOT 进」印出来但其实不成立。 */
#if BSP_DEMO_GRAVITY && !(defined(BSP_INTERACTIVE_LAUNCHER) && BSP_INTERACTIVE_LAUNCHER)
    Serial.println("[demo] 按 BOOT 进入重力小球（点屏生成球，倾斜看它往哪边滚）");
#endif

#if defined(BSP_INTERACTIVE_LAUNCHER) && BSP_INTERACTIVE_LAUNCHER
    Serial.println("[interactive] launcher active - local input and BLE remote both drive the same UI");
    bsp_interactive_test_show_launcher();
#else
    delay(5000);       // Leave time to read the visible self-test results.
#endif
}

void loop()
{
#if defined(BSP_AUDIO_PIPELINE_APP) && BSP_AUDIO_PIPELINE_APP
    podcast_app_loop();
    esp_task_wdt_reset();
    delay(1);
    return;
#endif

#if !(defined(BSP_AUDIO_PIPELINE_APP) && BSP_AUDIO_PIPELINE_APP)
    ecp_ble_loop();
#endif
#if defined(BSP_AAC_MP4_PHASE2_PROBE) && BSP_AAC_MP4_PHASE2_PROBE
    bsp_aac_phase2_probe_step();
#endif
#if defined(BSP_AAC_MP4_PHASE3_TEST) && BSP_AAC_MP4_PHASE3_TEST
    bsp_aac_phase3_test_step();
#endif
    esp_task_wdt_reset();  // Feed the watchdog

    /* PWR long-press power-off. Runs unconditionally, before any app or
     * launcher below gets a chance to `return` early -- battery-powered
     * boards must never lose their only shutdown path to whatever happens
     * to own loop() (see the identical reasoning already given for
     * BSP_DEMO_GRAVITY a little further down: "the only shutdown method
     * being blocked by a demo is not acceptable").
     *
     * This used to live only inside the BSP_UI_REALTIME block below, which
     * was fine as long as nothing upstream of it ever `return`ed early. Once
     * BSP_INTERACTIVE_LAUNCHER boards started doing exactly that (their
     * bsp_interactive_test_active() is permanently true, so the launcher
     * owns loop() for the rest of the session), this code became
     * unreachable on every one of them -- amoled_206 has shipped that way
     * since the launcher was first added, lcd_085 inherited the same gap
     * when it got its own launcher. Hoisting it here, once, fixes it for
     * every board using this pattern instead of requiring each board's
     * interactive_test.cpp to remember to reimplement it. The duplicate
     * blocks further down (inside BSP_UI_REALTIME) are removed by this same
     * change -- this is now the only PWR-power-off implementation. */
    {
        static uint32_t pwr_down_at = 0;
        if (bsp_button_pressed(BSP_BTN_PWR)) {
            if (pwr_down_at == 0) pwr_down_at = millis();
            else if (millis() - pwr_down_at > 2000) {
                bsp_ui_clear();
                bsp_ui_printf("BYE\n");
#if BSP_HAS_RGB_LED
                bsp_led_clear();
#endif
                bsp_ui_flush();  // no-op on realtime LCD boards; the actual flush on e-paper
                delay(400);
                bsp_power_off();
                delay(2000);
                pwr_down_at = 0;
                bsp_ui_clear();
                bsp_ui_printf("USB powered:\nlatch off has\nno effect\n");
                bsp_ui_flush();
                delay(1500);
            }
        } else {
            pwr_down_at = 0;
        }
    }

    /* Deliberately outside the BSP_UI_REALTIME guard below: that flag gates
     * continuous ambient behavior (LED rainbow, mic meter, gravity demo)
     * that doesn't belong on a board like epaper_154 (BSP_UI_REALTIME=0).
     * The launcher itself is event-driven, not continuous -- it only touches
     * the display on an actual state change (button/BLE key), so it's safe
     * and meaningful on non-realtime boards too. epaper_154's own
     * bsp_interactive_test_step() must stay cheap on every idle tick and
     * only call bsp_ui_flush() (a ~1.7s+ blocking EPD refresh) in direct
     * response to a key event, never on a timer -- see
     * docs/BLE_INPUT_AND_UI_ROADMAP.md Phase 4 and the watchdog-starvation
     * history in boards/epaper_154/bsp_caps.h. */
#if defined(BSP_INTERACTIVE_LAUNCHER) && BSP_INTERACTIVE_LAUNCHER
    bsp_interactive_test_step();
    if (bsp_interactive_test_active()) return;
#endif

#if BSP_UI_REALTIME
#if defined(BSP_BENCH_ONLY) && BSP_BENCH_ONLY
{
#if BSP_DEMO_BENCH
    bsp_bench_poll();
#endif
    // PWR long-press power-off is now handled unconditionally above, before
    // this block, so nothing app-specific is needed here anymore.
    return;
}
#endif

#if BSP_DEMO_GRAVITY
    /* BOOT 边沿进出 demo。KEY 已经占给了 1kHz 试音、PWR 长按是关机，
     * BOOT 是三颗里唯一没有别的用途的。
     *
     * ⚠️ **必须去抖。** loop() 每轮不到 1ms，而机械按键弹跳有几毫秒 ——
     * 不去抖的话一次按下会被读成「按下-松开-按下」，demo 开了又立刻关，
     * 现象是「按了没反应」，与「按键根本没读到」长得一模一样。
     * 这里是纯软件的开关，30ms 锁定窗口足够（人手最快也按不出 30ms 两下）。
     *
     * 边沿一律打串口，不管开还是关 —— 排障要能分开
     * 「没按到」（无这行）与「按到了但 demo 没起来」（有这行、无 [demo] 行）。 */
    static bool     boot_prev = false;
    static uint32_t boot_edge_at = 0;
    const bool boot_now = bsp_button_pressed(BSP_BTN_BOOT);
    if (boot_now != boot_prev && millis() - boot_edge_at > 30) {
        boot_edge_at = millis();
        boot_prev    = boot_now;
        Serial.printf("[btn] BOOT %s\n", boot_now ? "DOWN" : "UP");
        if (boot_now) bsp_demo_gravity_toggle();
    }

    if (bsp_demo_gravity_active()) bsp_demo_gravity_step();
#endif

    /* demo 开着时只让出「会画屏幕的那几样」，**按键处理照常往下走** ——
     * 早期版本这里直接 return，顺带把 PWR 长按关机也屏蔽了。
     * 电池供电的板子上，唯一的关机手段被一个 demo 挡住是不能接受的。 */
    if (!bsp_demo_gravity_active()) {
        bsp_button_monitor();
        bsp_mic_meter();

#if BSP_HAS_TOUCH
        bsp_touch_monitor();
#endif
    }

#if BSP_HAS_RGB_LED
    static uint32_t led_last = 0;
    if (millis() - led_last > 60) {
        led_last = millis();
        bsp_led_rainbow_step();
    }
#endif

    static bool key_prev = false;
    bool key_now = bsp_button_pressed(BSP_BTN_A);
    if (key_now && !key_prev) {
#if BSP_HAS_AUDIO_OUT
        if (bsp_audio_ready()) {
            bsp_audio_tone(1000, 250, 40);
        }
#endif
    }
    key_prev = key_now;

    // PWR long-press power-off is now handled unconditionally near the top
    // of loop(), before any app/launcher can return early.

#if BSP_HAS_BATTERY
    static uint32_t last = 0;
    if (!bsp_demo_gravity_active() && millis() - last > 500) {
        last = millis();
        bsp_ui_status(BSP_UI_STATUS_LINE, "%lus %umV %d%% c%d",
                      millis() / 1000,
                      (unsigned)bsp_battery_mv(),
                      bsp_battery_level(),
                      bsp_charge_raw() ? 1 : 0);
    }
#endif

#endif
}
