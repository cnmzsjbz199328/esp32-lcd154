#include "bsp.h"
#include "bsp_pins.h"
#include "display.h"
#include "audio.h"
#include "mic.h"
#include "sdcard.h"
#include "touch.h"
#include "imu.h"
#if BSP_DEMO_BENCH
#include "bench.h"
#endif

#include <Wire.h>
#include <string.h>

void test_psram(void);
void test_flash(void);
void test_wifi(void);

uint32_t bsp_battery_adc_mv(void);
uint32_t bsp_battery_mv(void);
int      bsp_battery_level(void);

static void test_display(void)
{
    /* 几何全部是 [REF]/[DOC]，一次都没实机标定过。这里只能校验驱动生效的
     * 宽高与 bsp_pins.h 声明一致；偏移与 RGB 顺序要靠标定图用眼睛判读。 */
    const int w = lcd.width();
    const int h = lcd.height();
    bsp_selftest_report((w == BSP_LCD_W && h == BSP_LCD_H) ? BSP_SELFTEST_PASS : BSP_SELFTEST_FAIL,
                        "LCD", "%dx%d off%d,%d", w, h, BSP_LCD_OFFSET_X, BSP_LCD_OFFSET_Y);
}

/* 总线上稳定常驻的地址。触摸(0x15)**不在这里** —— 它有独立的自检项，
 * 且释放复位后需要额外时间才应答，把它并进总线判定会让「总线坏」和
 * 「触摸没醒」共用一个 WARN，正是 v0.3.0 分项要解决的问题。
 *
 * 0x6A 也不在这里：它曾在 v0.2.0/v0.3.0 的扫描中出现并被标成 [OK]，
 * 但那是**单次开机的一次扫描**，v0.5.0 实机就扫不到了。见 SOURCES.md §4.7。 */
static const uint8_t k_expected[] = {
    BSP_ES8311_ADDR,      // 0x18
    BSP_ES7210_ADDR,      // 0x40
    BSP_QMI8658_ADDR,     // 0x6B
};

#define I2C_SCAN_PASSES 3

/* test_i2c() 扫到的 0x15 命中次数，交给 test_touch() 用。
 * 让触摸项自己再扫一遍总线是浪费，且两次扫描结果不一致时更难判读。 */
static uint8_t s_tp_hits = 0;

static void test_i2c(void)
{
    /* TP_RST 必须先驱动：v0.2.0 从没碰过这个脚，0x15 一直被摁在复位里扫不到。
     * v0.3.0 只等 100ms 仍不够（扫完一轮后单独探 0x15 反而应答），300ms 起效。 */
    pinMode(BSP_PIN_TP_INT, INPUT_PULLUP);
    pinMode(BSP_PIN_TP_RST, OUTPUT);
    digitalWrite(BSP_PIN_TP_RST, LOW);
    delay(20);
    digitalWrite(BSP_PIN_TP_RST, HIGH);
    delay(300);

    Wire.begin(BSP_PIN_I2C_SDA, BSP_PIN_I2C_SCL, BSP_I2C_FREQ);

    /* 扫三遍而不是一遍。0x6A 的教训：一次扫到就当它常驻、直接标 [OK]，
     * 是把单次观测当成了结论。三遍能区分「稳定在线」与「时有时无」，
     * 后者必须被看见 —— 它比干脆不在更危险。 */
    uint8_t hits[0x78] = { 0 };
    for (int pass = 0; pass < I2C_SCAN_PASSES; pass++) {
        for (uint8_t addr = 0x08; addr < 0x78; addr++) {
            Wire.beginTransmission(addr);
            if (Wire.endTransmission() == 0) hits[addr]++;
        }
        delay(20);
    }

    char list[64]  = {0};   // 三遍全中
    char flaky[32] = {0};   // 中了但不是三遍全中，附命中次数
    size_t used = 0, fused = 0;
    int stable = 0;

    for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        if (hits[addr] == 0) continue;
        if (hits[addr] == I2C_SCAN_PASSES) {
            stable++;
            if (used < sizeof(list) - 8) {
                used += snprintf(list + used, sizeof(list) - used, "%02X ", addr);
            }
        } else if (fused < sizeof(flaky) - 8) {
            fused += snprintf(flaky + fused, sizeof(flaky) - fused,
                              "%02X:%d ", addr, hits[addr]);
        }
    }

    char miss[32] = {0};
    size_t mused = 0;
    for (size_t i = 0; i < sizeof(k_expected); i++) {
        if (hits[k_expected[i]] == I2C_SCAN_PASSES) continue;
        if (mused < sizeof(miss) - 4) {
            mused += snprintf(miss + mused, sizeof(miss) - mused, "%02X ", k_expected[i]);
        }
    }

    /* 有 flaky 地址也算 WARN —— 不稳定的器件不该被当成通过 */
    bsp_selftest_report(stable == 0 ? BSP_SELFTEST_FAIL
                        : ((mused || fused) ? BSP_SELFTEST_WARN : BSP_SELFTEST_PASS),
                        "I2C", "%s| miss:%s flaky:%s",
                        list, mused ? miss : "-", fused ? flaky : "-");

    /* 触摸芯片在不在，是 test_touch() / test_touch_int() 两项的前提。
     * 这里只把扫描结果留给它们用 —— 判定不在这里做。
     * v0.14.0 之前这一行直接报了个 "驱动未实现" 的 WARN；驱动写完之后
     * 它就成了纯噪声，且会与 test_touch() 的结论重复计数。 */
    s_tp_hits = hits[BSP_CST816_ADDR];
}

/* ── 触摸 ──────────────────────────────────────────────────
 * 必须排在 test_i2c() 之后：那里为了让 0x15 应答会自己拉一次 TP_RST，
 * 而复位会把 bsp_touch_init() 写下的 DisAutoSleep 清回默认值。
 * 顺序反过来的话，自检看着全绿，loop() 里的触摸却会在 2 秒后集体失灵。 */
static void test_touch(void)
{
    if (s_tp_hits == 0) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "Touch", "0x%02X 无应答(复位已释放)",
                            BSP_CST816_ADDR);
        return;
    }

    if (!bsp_touch_init()) {
        /* 地址应答但寄存器读不出来 —— 这两件事分开报是有意义的：
         * 前者只证明总线上有个东西会 ACK，后者才说明它按 CST816S 的协议在讲话。 */
        bsp_selftest_report(BSP_SELFTEST_FAIL, "Touch", "0x%02X 应答但寄存器读写失败",
                            BSP_CST816_ADDR);
        return;
    }

    uint8_t chip = 0, proj = 0, fw = 0;
    bsp_touch_chip_ids(&chip, &proj, &fw);

    /* **只打印，不判定。** ChipID@0xA7 在寄存器声明书里没有印出期望值 ——
     * 这与 ES8311 的 0xFD/0xFE 不同，那两个手册直接给了 0x83/0x11，所以那边
     * 能从「读出来了」升到「认出来了」，这边不能。拿一个记忆里的期望值来判
     * PASS/FAIL，就是 v0.9.0 那个错误的 [OK] 换个形式再犯一次。
     *
     * 本项因此恒为 WARN，且这不是「还没做」的意思：驱动能读寄存器，证明的是
     * I2C 那两根线和协议对；**证不到坐标映射对**。x/y 接反、镜像、偏移，
     * 在这一项里全是绿的。判据是 hardware_config.md §9 那条 ——
     * 手指划过时屏幕上的笔迹跟着手指走。机器判不了，得靠眼睛。 */
    bsp_selftest_report(BSP_SELFTEST_WARN, "Touch",
                        "CST816 id%02X proj%02X fw%02X, 需手指确认", chip, proj, fw);
}

/* ── 触摸中断脚 ────────────────────────────────────────────
 * 与 Touch 分开一项，理由和 v0.3.0 拆 I2C/Touch 是同一条：
 * 「芯片读得到但 IO48 接错」和「芯片根本读不到」是两种故障，
 * 混在一起报会分不出来。
 *
 * 这一项是本板少见的、**不需要人**就能判定的引脚验证：IrqCtl@0xFA 的 EnTest
 * 位一置，芯片自己就会周期性地在 IRQ 脚上打低脉冲，与有没有手指无关。
 *
 * 判据是**关掉时安静、打开时密集**这个差值，不是打开时的绝对计数：
 * 悬空脚拾噪声一样能数出几十个下降沿。带对照的理由见 touch.cpp。 */
static void test_touch_int(void)
{
    if (!bsp_touch_ready()) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "TpInt", "触摸未就绪，跳过");
        return;
    }

    int quiet = -1;
    const int active = bsp_touch_int_pulse_test(600, &quiet);

    if (active < 0) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "TpInt", "IrqCtl@0xFA 读写失败");
        return;
    }

    /* 门槛取 10 倍且至少 10 次。定成倍数而不是「active>0 && quiet==0」，
     * 是因为对照窗口偶尔蹭到一两个沿并不说明线是错的，而十倍的差距
     * 没有哪种噪声解释得了。 */
    if (active >= 10 && active > quiet * 10) {
        bsp_selftest_report(BSP_SELFTEST_PASS, "TpInt", "IO%d 静%d/测%d 沿",
                            BSP_PIN_TP_INT, quiet, active);
    } else {
        /* 分不开有三个成因，这一层区分不了，所以是 WARN 不是 FAIL：
         *   ① IO48 根本不是这颗芯片的 IRQ 脚（引脚表错了）
         *   ② 这批固件没实现 EnTest 位
         *   ③ 这根脚在拾噪声，对照窗口也是满的
         * 报 FAIL 会把②③说成硬件故障 —— 那是把「测不出」冒充成「测出是坏的」。 */
        bsp_selftest_report(BSP_SELFTEST_WARN, "TpInt", "IO%d 静%d/测%d 分不开",
                            BSP_PIN_TP_INT, quiet, active);
    }
}

static void test_buttons_idle(void)
{
    /* 三键均低电平有效，空闲应全为 1；有一个是 0 说明粘键或引脚认错。
     * 注意这一项**查不出 KEY/PWR 接反** —— v0.3.0 它报 PASS，而两个键实际是反的。
     * 逻辑键与物理键的对应只能靠 bsp_button_monitor() 逐个按下判读。 */
    const int b = digitalRead(BSP_PIN_BTN_BOOT);
    const int k = digitalRead(BSP_PIN_BTN_KEY);
    const int p = digitalRead(BSP_PIN_BTN_PWR);
    bsp_selftest_report((b && k && p) ? BSP_SELFTEST_PASS : BSP_SELFTEST_WARN,
                        "Btn", "idle B%d K%d P%d", b, k, p);
}

static void test_power(void)
{
    /* 分压比是 [DOC]，所以两个数都打：raw 是 ADC 实测，mV 是按 x3.0 换算的结果。
     * 只打换算值的话，「电池真是这个电压」和「分压比猜错了」分不开 ——
     * 要判读必须能拿 raw 去对万用表量到的电池电压。 */
    const uint32_t raw = bsp_battery_adc_mv();
    const uint32_t mv  = bsp_battery_mv();
    const int      lvl = bsp_battery_level();
    const int      chg = digitalRead(BSP_PIN_CHARGE_STAT);

    bsp_selftest_report((mv >= 3000 && mv <= 4400) ? BSP_SELFTEST_PASS : BSP_SELFTEST_WARN,
                        "Bat", "raw%u x3=%umV %d%% chg%d",
                        (unsigned)raw, (unsigned)mv, lvl, chg);
}

/* ── 音频 ──────────────────────────────────────────────────
 * I2S 六个引脚全是 [DOC]。**「初始化成功」不等于引脚对**：
 * i2s_driver_install / i2s_set_pin 只校验 GPIO 编号合法，不校验那头接着什么；
 * ES8311 的应答走的是 I2C（已知好使），与 I2S 六根线一根都不沾。
 * 所以这一项即使全绿，也只证明「编解码器在 I2C 上活着、I2S 装得上」——
 * 引脚对不对的唯一判据是**能不能听见那声 1kHz**。
 *
 * v0.12.0：那声 1kHz 实机听见了，IO7/8/9/10/12 已转 [OK]。
 * **但本项仍然恒为 WARN，且这不再是「还没验过」的意思。**
 * 上面那段推理一个字都没变：这段代码在运行时依旧判不出 I2S 接没接对。
 * 把它改成 PASS 只会让下一次真的接错时报出一个绿色的假象 ——
 * 那正是 v0.9.0 说的「拿一个记忆里的期望值去判 PASS/FAIL，
 * 就是那个错误的 [OK] 换个形式再犯一次」。
 * WARN 在这里的含义是「机器判不了，得靠耳朵」，不是「没做」。 */
static void test_audio(void)
{
    /* main.cpp 的 setup() 已经初始化过一次，这里再调是幂等的（s_ready 直接返回 true）。
     * 保留这一句是为了让自检不依赖调用方做过什么 —— 单独跑自检也要能得出结论。 */
    const bool ok = bsp_audio_init(16000, 75);

    uint8_t id1 = 0, id2 = 0;
    bsp_audio_chip_id(&id1, &id2);

    if (!ok) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "Audio", "ES8311 @0x%02X 初始化失败",
                            BSP_ES8311_ADDR);
        return;
    }

    /* 真正发一声。判读靠耳朵，不靠这行字。 */
    bsp_audio_tone(1000, 300, 40);

    /* v0.11.0：chip-id 从「打印」升级为「判定」—— 期望值来自 ES8311 手册
     * REGISTER 0XFD/0XFE，见 bsp_pins.h。对不上说明 0x18 上应答的不是 ES8311，
     * 那是身份问题，比「没听见声音」严重，所以单独报 FAIL 而不是并进 WARN。 */
    if (id1 != BSP_ES8311_CHIP_ID1 || id2 != BSP_ES8311_CHIP_ID2) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "Audio",
                            "id %02X%02X != 期望 %02X%02X (非 ES8311?)",
                            id1, id2, BSP_ES8311_CHIP_ID1, BSP_ES8311_CHIP_ID2);
        return;
    }

    bsp_selftest_report(BSP_SELFTEST_WARN, "Audio", "ES8311 id %02X%02X 确认, 已发声, 需耳朵确认",
                        id1, id2);
}

static void test_mic(void)
{
    if (!bsp_mic_init(24)) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "Mic", "ES7210 @0x%02X 初始化失败",
                            BSP_ES7210_ADDR);
        return;
    }

    /* 采一次峰值。全 0 说明 I2S 输入侧（DIN=IO11）没数据 —— 那是引脚
     * 或时钟的问题，与 ES7210 寄存器写没写进去无关，值得单独看见。
     *
     * v0.12.0 实机：peak 在 10~83 之间，非 0。**这不足以让 IO11 转 [OK]** ——
     * 底噪与串扰同样是非 0，「有数据」证不到「传的是麦克风拾到的声音」。
     * 判据仍是 hardware_config.md §7 那条：屏幕底部(y=200)的电平条随说话起伏。 */
    const uint16_t peak = bsp_mic_peak_level();
    bsp_selftest_report(peak ? BSP_SELFTEST_WARN : BSP_SELFTEST_FAIL,
                        "Mic", peak ? "ES7210 peak%u, 需对麦确认" : "ES7210 已配置但无数据",
                        peak);
}

/* ── SD ────────────────────────────────────────────────────
 * 挂不上 = WARN 而不是 FAIL：这一层区分不了「没插卡」和「引脚错」。
 * 报 FAIL 会让「没插卡」这个完全正常的状态污染末行计数。 */
static void test_sd(void)
{
    if (!bsp_sd_init()) {
        bsp_selftest_report(BSP_SELFTEST_WARN, "SD", "挂载失败(未插卡?)");
        return;
    }

    const uint64_t mb = bsp_sd_size_mb();
    const bool     rw = bsp_sd_rw_check();
    bsp_selftest_report(rw ? BSP_SELFTEST_PASS : BSP_SELFTEST_WARN,
                        "SD", "%s %lluMB rw%s", bsp_sd_type(),
                        (unsigned long long)mb, rw ? "OK" : "失败");
    bsp_sd_deinit();
}

/* ── IMU ───────────────────────────────────────────────────
 * **本项是全板唯一同时具备两条独立判据的外设项**，而且两条都不需要人判读。
 *
 *   ① 身份 —— WHO_AM_I 必须是 0x05（QMI8658C Datasheet Table 23，v0.16.0 入档）。
 *   ② 链路 —— 静止时三轴模长必须是 1g（物理常量，不在任何手册里）。
 *
 * **手册来了也不撤掉 ②。** 两条判据管的是不同的失效模式：
 *   身份对、模长错 → 芯片没换，是配置或读取错了；
 *   身份错、模长对 → 0x6B 上换成了别的加速度计，它也会测重力。
 * 把 ② 当成「① 的临时替代品」而在 ① 到位后删掉，是这一版最容易犯的错。
 *
 * ② 的强度在于不可能蒙对：寄存器映射错、量程换算错、器件没在工作、读到噪声，
 * 四种错法没有一种能让模长落在 1g，换个姿态更不会还是 1g。
 * v0.15.0 实机两个姿态分别读到 0.99g / 0.97g，正是如此。
 *
 * ⚠️ **只判 0x00，不判 0x01。** REVISION_ID 的手册自相矛盾 —— Table 20 作 0x68、
 * Table 23 作 0x79，实机是 0x7C。三个数，拿它判会让正常板子报 FAIL。
 * 它仍然打印出来供排障，但不参与判定。见 SOURCES.md §4.12。
 *
 * ⚠️ 判读前提是**板子静止**。手持晃动时模长会偏离，本项会如实报 WARN ——
 * 那不是故障，是这一项在正确地说「这次读数不可信」。
 */
static void test_imu(void)
{
    if (!bsp_imu_init()) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "IMU", "0x%02X 初始化失败",
                            BSP_QMI8658_ADDR);
        return;
    }

    uint8_t id0 = 0, id1 = 0;
    bsp_imu_chip_ids(&id0, &id1);

    /* 身份对不上说明 0x6B 上应答的不是 QMI8658C。那是身份问题，比「模长不对」
     * 严重 —— 后者可能只是板子在动，前者说明硬件根本不是我们以为的东西。
     * 所以单独报 FAIL 并提前返回，与 test_audio() 对 ES8311 的处理一致。 */
    if (id0 != BSP_QMI8658_CHIP_ID) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "IMU",
                            "WHO_AM_I %02X != 期望 %02X (非 QMI8658C?)",
                            id0, BSP_QMI8658_CHIP_ID);
        return;
    }

    const uint32_t mg = bsp_imu_accel_mg(16);
    if (mg == 0) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "IMU", "身份已确认但读不到数据");
        return;
    }

    /* ±15% 的窗口：留给零偏、温漂与桌面轻微振动，同时窄到足以排除
     * 「量程差一档」（差一档是 2 倍，不是 15%）与「读到的根本不是加速度」。 */
    const bool ok = (mg >= 850 && mg <= 1150);
    bsp_selftest_report(ok ? BSP_SELFTEST_PASS : BSP_SELFTEST_WARN,
                        "IMU", "QMI8658C 确认(rev%02X) |a|=%umg%s",
                        id1, (unsigned)mg,
                        ok ? " 重力自洽" : " 偏离1g(板子在动?)");
}

/* ── IMU 中断脚 ────────────────────────────────────────────
 * 与 IMU 分开一项，理由与 v0.3.0 拆 I2C/Touch、v0.14.0 拆 Touch/TpInt 完全一致：
 * 「姿态读得到」与「IO6 是那根中断脚」是两件事，混在一起报会分不出来。
 * 事实上 IMU 项 PASS 了四个版本，而 IO6 在 v0.19.0 之前**一次都没被驱动过**。
 *
 * 判据比 TpInt 强一档 —— 不是「静默 vs 密集」，而是**脉冲率正比于我配的 ODR**。
 * 悬空脚拾噪声能凑出前者（TpInt 因此必须靠十倍差距去排除它），
 * 凑不出后者：噪声不知道我往 CTRL2 里写了 62.5Hz 还是 250Hz。
 * 完整推理见 imu.h。 */
static void test_imu_int(void)
{
    if (!bsp_imu_ready()) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "ImuInt", "IMU 未就绪，跳过");
        return;
    }

    bsp_imu_int_test_t t;
    if (!bsp_imu_int_pulse_test(&t)) {
        bsp_selftest_report(BSP_SELFTEST_FAIL, "ImuInt", "CTRL2/CTRL7 读写失败");
        return;
    }

    /* ±40% 的窗口：留给 ODR 的实际偏差、ISR 抖动与窗口计时误差，
     * 同时窄到足以排除「差一档 ODR」（相邻档是 2 倍或 4 倍，不是 40%）。 */
    const bool slow_ok = t.slow >= t.slow_exp * 3 / 5 && t.slow <= t.slow_exp * 7 / 5;
    const bool fast_ok = t.fast >= t.fast_exp * 3 / 5 && t.fast <= t.fast_exp * 7 / 5;
    const bool ratio_ok = t.slow > 0 && t.fast >= t.slow * 5 / 2;

    /* 手册标 Reserved 的那两位真的是使能位 —— 这比「引脚接对了」更值得单独说，
     * 因为它是**对手册的一处证伪**，下一个人照手册写会得到一根死中断脚。 */
    const bool inten_ok = t.fast_inten >= t.fast_exp * 3 / 5 &&
                          t.fast_inten <= t.fast_exp * 7 / 5;
    if (t.quiet <= 2 && !fast_ok && inten_ok) {
        bsp_selftest_report(BSP_SELFTEST_PASS, "ImuInt",
                            "IO%d=INT2 需CTRL1 bit4 静%u 关%u 开%u/%u",
                            BSP_PIN_IMU_INT, (unsigned)t.quiet,
                            (unsigned)t.fast, (unsigned)t.fast_inten,
                            (unsigned)t.fast_exp);
        return;
    }

    if (t.quiet <= 2 && slow_ok && fast_ok && ratio_ok) {
        bsp_selftest_report(BSP_SELFTEST_PASS, "ImuInt",
                            "IO%d=INT2 静%u 慢%u/%u 快%u/%u",
                            BSP_PIN_IMU_INT, (unsigned)t.quiet,
                            (unsigned)t.slow, (unsigned)t.slow_exp,
                            (unsigned)t.fast, (unsigned)t.fast_exp);
        return;
    }

    /* 引脚静默但芯片确实在出数据 —— 这是**一个有内容的否定结论**，不是「测不出」。
     * data_* 那一路走的是 I2C 轮询 STATUS0，完全不经过 IO6，所以它非 0
     * 就排除了「芯片没工作」。剩下的解释只有：IO6 不是 INT2。 */
    if (t.fast == 0 && t.data_fast > 0) {
        if (t.int1_edges > 0) {
            /* CTRL9 握手抬 INT1 时 IO6 上有沿 —— 疑似 INT1。**只报 WARN**：
             * 这是单次事件，而单次事件与一个噪声脉冲长得一模一样。
             * 要坐实得让它重复计数，那是下一版的事。 */
            bsp_selftest_report(BSP_SELFTEST_WARN, "ImuInt",
                                "IO%d 疑似INT1(NOP %u沿) 非INT2, 需重复确认",
                                BSP_PIN_IMU_INT, (unsigned)t.int1_edges);
        } else if (t.cmd_done) {
            /* 三条路都走过且都有各自的见证：
             *   DRDY 出了 %u 帧（芯片在工作）、使能位置起也没沿（排除手册漏印）、
             *   CTRL9 握手 CmdDone=1（命令确实执行，INT1 应当被抬过）。
             * 这已经不是「没测出来」，是**有证据的否定**：IO6 上没有 IMU 中断。 */
            bsp_selftest_report(BSP_SELFTEST_WARN, "ImuInt",
                                "IO%d 零沿: DRDY%u帧 使能位%u INT1握手done",
                                BSP_PIN_IMU_INT, (unsigned)t.data_fast,
                                (unsigned)t.fast_inten);
        } else {
            bsp_selftest_report(BSP_SELFTEST_WARN, "ImuInt",
                                "IO%d 零沿 DRDY%u帧, CTRL9握手%u次未done",
                                BSP_PIN_IMU_INT, (unsigned)t.data_fast,
                                (unsigned)t.cmd_tries);
        }
        return;
    }

    /* 剩下的全归 WARN：脉冲对不上 ODR、或对照窗口本身就不干净（拾噪声）。
     * 报 FAIL 会把「测不出」冒充成「测出是坏的」—— 与 TpInt 同一条理由。 */
    bsp_selftest_report(BSP_SELFTEST_WARN, "ImuInt",
                        "静%u 慢%u/%u 快%u/%u 帧%u/%u 分不开",
                        (unsigned)t.quiet,
                        (unsigned)t.slow, (unsigned)t.slow_exp,
                        (unsigned)t.fast, (unsigned)t.fast_exp,
                        (unsigned)t.data_slow, (unsigned)t.data_fast);
}

/* 自检项 = 14：PSRAM / Flash / LCD / I2C / Touch / TpInt / WiFi / Btn / Bat /
 *              Audio / Mic / SD / IMU / ImuInt
 * v0.2.0 是 6 项，v0.3.0 把 I2C 总线与触摸拆成两项 —— 混在一起时
 * 「总线好但触摸不在」和「总线坏」会报出同一个 WARN，分不出来。
 * v0.9.0 补上音频/录音/SD 三项，与 0.85 的 11 项持平（那边多 LED、少 Touch）。
 * v0.14.0 触摸驱动写出来后再拆出 TpInt，是 v0.3.0 那条理由的第三次应用：
 * 「芯片读不到」与「中断脚接错」是两种故障。v0.15.0 补上 IMU。
 * **v0.17.0 两条线合并后是 13 项** —— 触摸线与姿态线各自跑的都是 12 项，
 * 谁的日志都不是这一份固件的证据，见 CHANGELOG [0.17.0]。
 *
 * 音频必须排在电池之后、SD 之前：test_audio() 里那声 1kHz 会阻塞 300ms，
 * 排在前面会让人以为板子卡住了。触摸两项紧跟 I2C，见 test_touch() 的注释。
 *
 * IMU 两项排在最后：bsp_imu_accel_mg() 要采 16 次、每次间隔 5ms，约阻塞 100ms，
 * 而且 IMU 是全场唯一要求**板子别动**的一项 —— 放在末尾，人看完前 12 项
 * 再撒手也来得及。
 *
 * ⚠️ **ImuInt 必须排在 IMU 之后**，两条理由：
 *   ① 它靠 bsp_imu_ready() 作前提，IMU 没跑过就只能报「未就绪」；
 *   ② 它会把 CTRL2/CTRL7 临时改成「只开加速度计 + 低 ODR」，虽然返回前恢复，
 *      但顺序反过来的话 IMU 项就要在一次刚恢复的配置上读重力，
 *      多出一个本可以不存在的耦合。
 * 它自身约阻塞 1.5s（三个 400ms 窗口 + 建立时间），是全场最慢的一项。
 *
 * ⚠️ **行数账（v0.14.0 那条警告在 v0.17.0 兑现过一次）：**
 * **v0.19.0 起是 14 项** + 版本行 + 汇总行 = 16 行，占屏幕 line 0~15。
 * 于是 BSP_UI_STATUS_LINE 由 15 改成 16，触摸坐标行取它 +1 自动跟随。
 * v0.17.0 那次是 13 项/15 行/line 0~14，电池行 15 正好贴在汇总行下面 ——
 * 本版加了一项，15 就压在汇总行上了，而汇总行是 EVALUATION.md B2/B3 的判读锚点。
 * **这个错没有编译报错，表现是屏幕上汇总行不见了。**
 * **再加自检项之前，先改 bsp_caps.h 的 BSP_UI_STATUS_LINE。** */
void bsp_selftest_board_specific(void)
{
    test_psram();
    test_flash();
    test_display();
    test_i2c();
    test_touch();
    test_touch_int();
    test_wifi();
    test_buttons_idle();
    test_power();
    test_audio();
    test_mic();
    test_sd();
    test_imu();
    test_imu_int();
}

/* main.cpp 的 loop() 无条件调用（BSP_UI_REALTIME 内）。
 * 触摸没初始化成功时直接返回，屏幕上就画不出笔迹。
 *
 * **这个函数就是触摸的判据本身。** 自检那两项证不到坐标映射对不对；
 * 手指划过屏幕留下一道笔迹，笔迹跟着手指走 —— x/y 接反、上下镜像、
 * 左右镜像、整体偏移，四种错在这里都是一眼可见的，而任何数值打印都做不到。
 * 所以这里**故意不清屏**：留下的痕迹就是证据。 */
void bsp_touch_monitor(void)
{
    static uint32_t last = 0;
    static bool     was_down = false;

    if (!bsp_touch_ready()) return;
    if (millis() - last < 20) return;
    last = millis();

    bsp_touch_point_t p;
    const bool down = bsp_touch_read(&p);

#ifdef TOUCH_DEBUG
    /* 临时诊断（-DTOUCH_DEBUG 才编进来）。每秒一行，**不管有没有手指都打**。
     * 排障要分开的是三件事，正常那条 [tp] 日志一件都分不开：
     *   loop 没在跑        → 这行心跳压根不出现
     *   I2C 断了           → raw=ERR
     *   芯片说没手指        → raw 读得到但第 2 个字节(FingerNum)恒 00 */
    static uint32_t dbg_last = 0;
    if (millis() - dbg_last >= 1000) {
        dbg_last = millis();
        uint8_t r[6];
        if (bsp_touch_raw(r)) {
            Serial.printf("[dbg] t=%lus raw=%02X %02X %02X %02X %02X %02X int=%d\n",
                          millis() / 1000, r[0], r[1], r[2], r[3], r[4], r[5],
                          digitalRead(BSP_PIN_TP_INT));
        } else {
            Serial.printf("[dbg] t=%lus raw=ERR (I2C 读失败) int=%d\n",
                          millis() / 1000, digitalRead(BSP_PIN_TP_INT));
        }
    }
#endif

    if (down) {
        /* 半径 5 而不是 3：v0.14.0 首轮实机时半径 3 的青点画在自检那 15 行白字
         * 上面，硬件持有者划了屏也没看见，第一反应是「触摸没反应」——
         * 而串口数据证明点一直在画。**判据看不清楚，就不成其为判据。** */
        lcd.fillCircle(p.x, p.y, 5, TFT_CYAN);
        /* line 16 = 电池行(BSP_UI_STATUS_LINE=15) 的下一行。v0.17.0 由 15 挪来：
         * 自检从 12 项变 13 项，两行一起下移，否则坐标行与电池行互相盖。 */
        bsp_ui_status(BSP_UI_STATUS_LINE + 1, "TP %3u,%3u g%02X",
                      p.x, p.y, p.gesture);
    }

    /* 抬起/按下只在跳变时打串口 —— 每 20ms 打一行会把自检日志淹掉，
     * 而自检日志正是要留档比对的那份。 */
    if (down != was_down) {
        was_down = down;
        Serial.printf("[tp] %-4s x=%3u y=%3u g=%s\n", down ? "DOWN" : "UP",
                      p.x, p.y, bsp_touch_gesture_name(p.gesture));
    }
}

/* main.cpp 的 loop() 无条件调用（BSP_UI_REALTIME 内）。
 * 麦克风没初始化成功时直接返回，屏幕上就不会出现那条电平条。 */
void bsp_mic_meter(void)
{
    static uint32_t last = 0;
    static uint16_t peak_hold = 0;

    if (!bsp_mic_ready()) return;
    if (millis() - last < 50) return;
    last = millis();

    const uint16_t peak = bsp_mic_peak_level();
    if (peak > peak_hold) peak_hold = peak;
    else                  peak_hold = (uint16_t)(peak_hold * 0.9f);

    /* 带衰减的峰值保持：瞬时值在 50ms 刷新率下几乎看不见冲高 */
    bsp_ui_bar(0, peak_hold, 32768);
}

struct btn_view_t {
    bsp_btn_t   btn;
    const char* name;
    bool        down;
};

/* 打丝印名而非 GPIO 号 —— 要确认的正是「逻辑 ID ↔ 物理键」的对应关系 */
static btn_view_t s_btns[] = {
    { BSP_BTN_BOOT, "BOOT", false },
    { BSP_BTN_A,    "KEY",  false },
    { BSP_BTN_PWR,  "PWR",  false },
};

void bsp_button_monitor(void)
{
#if BSP_DEMO_BENCH
    /* ⚠️ **判读台挂在这里是临时安排。** 正常位置是 main.cpp 的 loop()，
     * 和 BSP_DEMO_GRAVITY 一样；挪不过去是因为 main.cpp 五块板共用，
     * 而 geek 板正在被并行调试。geek 那条线收工后应当挪回去。
     *
     * 挂在按键监视里而不是别处，是因为它是 loop() 每轮都会调到的板级函数中
     * **唯一与按键/串口这类「人机输入」同类的**一个 —— 放在 bsp_mic_meter()
     * 或 bsp_touch_monitor() 里会更难找。
     *
     * ⚠️ 它跑在 20ms 节流**之前**：判读台的命令处理一旦开始就是阻塞的
     * （录音 3 秒、手势 30 秒），节流对它没有意义，而放在节流之后
     * 会让命令响应平白多等 20ms。 */
    bsp_bench_poll();
#endif

    static uint32_t last = 0;
    if (millis() - last < 20) return;
    last = millis();

    for (size_t i = 0; i < sizeof(s_btns) / sizeof(s_btns[0]); i++) {
        const bool now = bsp_button_pressed(s_btns[i].btn);
        if (now == s_btns[i].down) continue;
        s_btns[i].down = now;
        bsp_ui_printf("Btn %-4s %s\n", s_btns[i].name, now ? "DOWN" : "UP");
    }
}
