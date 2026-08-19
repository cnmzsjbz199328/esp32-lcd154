#include "bench.h"
#include "bsp.h"
#include "bsp_pins.h"
#include "display.h"
#include "audio.h"
#include "mic.h"
#include "sdcard.h"
#include "touch.h"
#include "imu.h"

#include <SD_MMC.h>
#include <math.h>
#include <string.h>

/* ── 录音回放 ──────────────────────────────────────────────
 * 判据分两层，管的是两件不同的事：
 *   机器：语音段 RMS 必须显著高于**先量一遍的本底** —— 这是自检 Mic 项
 *         做不到的。那一项只报单次 peak，而底噪与串扰同样非 0
 *         （v0.12.0 就是在这里栽的，见 bsp_pins.h 的 BSP_PIN_I2S_DIN）。
 *   人  ：放出来的是不是刚才那句话 —— 这一条机器永远判不了。
 *         录到的若是电流声，机器那一层照样能通过（噪声也有能量）。
 *
 * 一次跑完同时压三条链路：DIN(录) / SD(存) / DOUT+PA(放)。
 * 之所以中间一定要落盘而不是留在内存里，是因为**留在内存里就证不到 SD**，
 * 而 SD 的既有证据（v0.12.0 那 6 次冷启动）与音频是两回事，值得一次串起来。 */

#define BENCH_REC_PATH      "/bench_rec.pcm"
#define BENCH_REC_MS        3000
#define BENCH_AMBIENT_MS    600
#define BENCH_CHUNK         512     /* 每次 I2S 读写的采样数 */

typedef struct {
    char        cmd;
    const char* label;
    int16_t     x, y, w, h;
} bench_button_t;

static const bench_button_t k_buttons[] = {
    { 'g', "GEST",  10,  54, 220, 42 },
    { 'y', "GYRO",  10, 108, 220, 42 },
    { 'o', "ROT",   10, 162, 220, 42 },
};

static void bench_screen(const char* l0, const char* l1 = "", const char* l2 = "")
{
    bsp_ui_clear();
    bsp_ui_status(0, "[bench]");
    bsp_ui_status(2, "%s", l0);
    bsp_ui_status(4, "%s", l1);
    bsp_ui_status(6, "%s", l2);
}

void bsp_bench_menu(void)
{
    lcd.setRotation(0);
    lcd.fillScreen(TFT_BLACK);
    lcd.setTextSize(1);
    lcd.setTextColor(TFT_WHITE, TFT_BLACK);
    lcd.setCursor(8, 8);
    lcd.print("BENCH ONLY - remaining");
    lcd.setCursor(8, 24);
    lcd.print("REC + BL done");

    for (size_t i = 0; i < sizeof(k_buttons) / sizeof(k_buttons[0]); i++) {
        const bench_button_t& b = k_buttons[i];
        lcd.fillRoundRect(b.x, b.y, b.w, b.h, 4, TFT_DARKGREY);
        lcd.drawRoundRect(b.x, b.y, b.w, b.h, 4, TFT_WHITE);
        lcd.setTextSize(2);
        lcd.setTextColor(TFT_WHITE, TFT_DARKGREY);
        const int tx = b.x + (b.w - (int)strlen(b.label) * 12) / 2;
        lcd.setCursor(tx, b.y + 13);
        lcd.print(b.label);
    }

    lcd.setTextSize(1);
    lcd.setTextColor(TFT_WHITE, TFT_BLACK);
    lcd.setCursor(8, 224);
    lcd.print("PWR hold 2s = power off");
}

static char bench_button_at(uint16_t x, uint16_t y)
{
    if (x < 5 || x > 235 || y < 44 || y > 222) return 0;
    if (y < 102) return 'g';
    if (y < 156) return 'y';
    return 'o';
}

static bool bench_button_rect(char cmd, bench_button_t* out)
{
    for (size_t i = 0; i < sizeof(k_buttons) / sizeof(k_buttons[0]); i++) {
        const bench_button_t& b = k_buttons[i];
        if (b.cmd == cmd) {
            if (out) *out = b;
            return true;
        }
    }
    return false;
}

/* 采一段，返回 RMS。sink 非空时同时落盘。 */
static uint32_t capture_rms(uint32_t ms, File* sink, size_t* bytes_out)
{
    static int16_t buf[BENCH_CHUNK];
    uint64_t acc   = 0;
    uint32_t n_tot = 0;
    size_t   bytes = 0;

    const uint32_t t0 = millis();
    while (millis() - t0 < ms) {
        const size_t n = bsp_mic_read(buf, BENCH_CHUNK, 100);
        if (n == 0) continue;
        for (size_t i = 0; i < n; i++) acc += (int32_t)buf[i] * (int32_t)buf[i];
        n_tot += n;
        if (sink) bytes += sink->write((const uint8_t*)buf, n * sizeof(int16_t));
    }

    if (bytes_out) *bytes_out = bytes;
    if (n_tot == 0) return 0;
    return (uint32_t)sqrt((double)acc / (double)n_tot);
}

static void bench_record_playback(void)
{
    if (!bsp_audio_ready() || !bsp_mic_ready()) {
        Serial.println("[bench] 音频或录音未就绪，本项跳过");
        return;
    }
    if (!bsp_sd_init()) {
        Serial.println("[bench] SD 挂载失败（插卡了吗？）—— 本项需要卡，跳过");
        return;
    }

    /* 先量本底。**顺序不能反**：先录人声再量本底的话，量到的是话音的尾巴
     * 与回声，本底会被抬高，比值随之变小 —— 判据会朝「更容易失败」的方向偏，
     * 那种偏差比朝「更容易通过」偏更隐蔽，因为它不会产生假阳性，只会让人
     * 反复重试并以为是硬件不稳。 */
    bench_screen("REC TEST", "QUIET 0.6s", "");
    Serial.println("[bench] 正在量本底，请保持安静 0.6 秒...");
    const uint32_t ambient = capture_rms(BENCH_AMBIENT_MS, NULL, NULL);

    /* 先判存在再删。直接 remove() 一个不存在的文件，vfs 会打一条红色的
     * `E (...) vfs_api.cpp: remove(): ... does not exists` —— 那在日志里
     * 与真故障长得一模一样，而它其实是完全正常的首次运行。
     * **判读工具自己制造的噪声，比它解决的问题更贵。** */
    if (SD_MMC.exists(BENCH_REC_PATH)) SD_MMC.remove(BENCH_REC_PATH);
    File f = SD_MMC.open(BENCH_REC_PATH, FILE_WRITE);
    if (!f) {
        Serial.println("[bench] 建文件失败，本项跳过");
        return;
    }

    bench_screen("REC TEST", "SPEAK NOW", "3 seconds");
    Serial.println("[bench] >>> 现在请正常音量说一句话（3 秒）<<<");
    size_t bytes = 0;
    const uint32_t speech = capture_rms(BENCH_REC_MS, &f, &bytes);
    f.close();
    bench_screen("REC DONE", "writing SD", "");

    Serial.printf("[bench] 录完：本底RMS=%u 语音RMS=%u 倍数=%.1f 落盘=%u字节\n",
                  (unsigned)ambient, (unsigned)speech,
                  ambient ? (double)speech / ambient : 0.0, (unsigned)bytes);

    /* 机器判据：4 倍。取 4 而不是 2，是因为呼吸声、桌面震动这类
     * 「不是说话但也不是本底」的东西能轻松做到 2 倍。 */
    if (ambient && speech >= ambient * 4) {
        Serial.println("[bench] 机器判据 PASS：语音段能量显著高于本底");
    } else {
        Serial.println("[bench] 机器判据 未过：可能没说话、太轻，或 DIN 没数据");
    }

    /* 回放。从卡里读回来放，而不是放内存里那份 —— 内存那份放出来
     * 证不到「写进卡里的字节是对的」。 */
    File r = SD_MMC.open(BENCH_REC_PATH, FILE_READ);
    if (!r) {
        Serial.println("[bench] 回读失败 —— 写进去了但读不回来，这是 SD 的问题");
        return;
    }
    bench_screen("PLAYBACK", "listen now", "");
    Serial.printf("[bench] >>> 回放中（%u 字节）请听 <<<\n", (unsigned)r.size());

    static int16_t pb[BENCH_CHUNK];
    size_t played = 0;
    bsp_audio_amp(true);
    while (r.available()) {
        const size_t got = r.read((uint8_t*)pb, sizeof(pb));
        if (got < sizeof(int16_t)) break;
        bsp_audio_write_mono(pb, got / sizeof(int16_t));
        played += got;
    }
    memset(pb, 0, sizeof(pb));
    bsp_audio_write_mono(pb, BENCH_CHUNK);
    bsp_audio_amp(false);
    r.close();

    Serial.printf("[bench] 回放完毕，读出 %u 字节（写入 %u）\n",
                  (unsigned)played, (unsigned)bytes);
    bench_screen("PLAYBACK DONE", "same sentence?", "tell Codex");
    Serial.println("[bench] ❓ 人判据：放出来的是你刚说的那句话吗？");
    Serial.println("[bench]    是 → DIN/SD/DOUT 三条链路一次串通");
    Serial.println("[bench]    只有沙沙声 → 机器判据可能被噪声蒙过，DIN 存疑");
    delay(1200);
    bsp_bench_menu();
}

/* ── 手势捕获 ──────────────────────────────────────────────
 * CST816S 的手势码在寄存器声明书里有定义，但**本板只实机见过 single click(0x05)**。
 * 其余码值一直是「照手册写的映射」，没被任何观察检验过。
 * 这一项就是去检验那张映射表 —— 与坐标映射四角判读同一性质：
 * 手册说 0x01 是上滑，只有人真的上滑一次、看它是不是报 0x01，这句话才算数。 */
static void bench_gestures(void)
{
    if (!bsp_touch_ready()) {
        Serial.println("[bench] 触摸未就绪，本项跳过");
        return;
    }

    bench_screen("GESTURES 45s", "need: 01 02 03 04", "05 0B 0C");
    bsp_ui_status(8, "01up 02dn 03lf 04rt");
    bsp_ui_status(9, "05clk 0Bdbl 0Clong");
    Serial.println("[bench] >>> 45 秒手势捕获：上滑/下滑/左滑/右滑/单击/双击/长按各做一次 <<<");

    uint16_t tally[256] = { 0 };
    uint8_t  last_g   = 0xFF;
    bool     was_down = false;
    int      shown    = 0;
    uint32_t last_sec = 999;
    bool seen_up = false, seen_down = false, seen_left = false, seen_right = false;
    bool seen_click = false, seen_dclick = false, seen_long = false;

    const uint32_t t0 = millis();
    while (millis() - t0 < 45000) {
        const uint32_t elapsed = millis() - t0;
        const uint32_t sec_left = 45 - elapsed / 1000;
        if (sec_left != last_sec) {
            last_sec = sec_left;
            bsp_ui_status(7, "left %2lus", (unsigned long)sec_left);
        }

        bsp_touch_point_t p;
        const bool down = bsp_touch_read(&p);

        if (down && p.gesture != 0 && p.gesture != last_g) {
            last_g = p.gesture;
            tally[p.gesture]++;
            if (p.gesture == 0x01) seen_up = true;
            if (p.gesture == 0x02) seen_down = true;
            if (p.gesture == 0x03) seen_left = true;
            if (p.gesture == 0x04) seen_right = true;
            if (p.gesture == 0x05) seen_click = true;
            if (p.gesture == 0x0B) seen_dclick = true;
            if (p.gesture == 0x0C) seen_long = true;
            bsp_ui_status(11 + (shown % 5), "%02X %-6s x%3u y%3u",
                          p.gesture, bsp_touch_gesture_name(p.gesture), p.x, p.y);
            bsp_ui_status(8, "%c01up %c02dn %c03lf %c04rt",
                          seen_up ? '*' : '.', seen_down ? '*' : '.',
                          seen_left ? '*' : '.', seen_right ? '*' : '.');
            bsp_ui_status(9, "%c05clk %c0Bdbl %c0Clong",
                          seen_click ? '*' : '.', seen_dclick ? '*' : '.',
                          seen_long ? '*' : '.');
            shown++;
            Serial.printf("[bench] 手势 0x%02X = %-6s  (x=%3u y=%3u)\n",
                          p.gesture, bsp_touch_gesture_name(p.gesture), p.x, p.y);
        }
        if (!down && was_down) last_g = 0xFF;   /* 抬手后允许同一手势再计一次 */
        was_down = down;
        delay(15);
    }

    bench_screen("GESTURES DONE", seen_dclick ? "0B double seen" : "0B double MISSING",
                 "tell Codex");
    Serial.println("[bench] 30 秒结束，汇总：");
    int kinds = 0;
    for (int g = 1; g < 256; g++) {
        if (!tally[g]) continue;
        kinds++;
        Serial.printf("[bench]   0x%02X %-6s ×%u\n",
                      g, bsp_touch_gesture_name((uint8_t)g), tally[g]);
    }
    Serial.printf("[bench] 共 %d 种手势码。**码值与动作的对应要你自己核**：\n", kinds);
    Serial.println("[bench] 上面每一行印出来的名字是「按手册映射翻译的」，");
    Serial.println("[bench] 你做的动作和翻译对不上，说明那张映射表错了 —— 那正是本项要查的。");
    if (!seen_dclick) {
        Serial.println("[bench] ⚠️ 本轮未见 0x0B(dclick)。若你确实双击了，双击映射不能标 OK。");
    }
    delay(1200);
    bsp_bench_menu();
}

/* ── 背光 PWM ──────────────────────────────────────────────
 * SOURCES §4.4 早就从原理图确认「GPIO46 → R8 10K → Q1 栅极，接 LEDC 即可调光」，
 * 但 board.cpp 一直走 digitalWrite，是**选择不做**（v0.11.1 已把注释理由改对）。
 * 这一项只验「电路确实能调」，不改 board.cpp 的默认行为 —— 要不要常态上 LEDC
 * 是产品决定，不是验证结论。 */
#define BENCH_BL_CH    0
#define BENCH_BL_FREQ  5000
#define BENCH_BL_BITS  8

static void bench_backlight(void)
{
    bench_screen("BACKLIGHT", "watch 6s", "smooth?");
    Serial.println("[bench] >>> 背光扫描：暗 → 亮 → 暗，约 6 秒，请盯着屏幕 <<<");

    ledcSetup(BENCH_BL_CH, BENCH_BL_FREQ, BENCH_BL_BITS);
    ledcAttachPin(BSP_PIN_LCD_BL, BENCH_BL_CH);

    for (int d = 0; d <= 255; d += 5) { ledcWrite(BENCH_BL_CH, d); delay(55); }
    for (int d = 255; d >= 0; d -= 5) { ledcWrite(BENCH_BL_CH, d); delay(55); }

    /* 恢复成 board.cpp 的默认状态：常亮、纯 GPIO。
     * **不恢复的话背光会停在扫描结束时的占空比上**，而那是 0 —— 屏幕全黑，
     * 看起来和「显示链路坏了」一模一样。 */
    ledcDetachPin(BSP_PIN_LCD_BL);
    pinMode(BSP_PIN_LCD_BL, OUTPUT);
    digitalWrite(BSP_PIN_LCD_BL, HIGH);

    bench_screen("BACKLIGHT DONE", "smooth?", "tell Codex");
    Serial.println("[bench] 扫描结束，背光已恢复常亮");
    Serial.println("[bench] ❓ 人判据：亮度是**连续**变化的吗？");
    Serial.println("[bench]    连续渐变 → LEDC 调光成立，原理图那条推断得到实机背书");
    Serial.println("[bench]    只有全亮/全灭两档 → 该脚不是这么驱动的，回去看原理图");
    delay(1200);
    bsp_bench_menu();
}

/* ── 陀螺积分自洽 ──────────────────────────────────────────
 * ⚠️ **这一项验的是链路与量级，不是刻度。** 转 90° 再转回来，积分应当
 * 峰值 ≈90°、终值 ≈0°。它能排除「量程差一档」（差一档是 2 倍或 8 倍，
 * 不是几度的误差），排除不掉 ±10% 这一档的偏差 ——
 * 那需要转台或已知角速度源，本板没有。
 *
 * 所以本项通过之后 BSP_QMI8658_GYR_LSB_PER_DPS **仍然是 [REF]**，
 * 只是从「手册说的，没碰过」变成「手册说的，量级对得上」。
 * 把它当成转 [OK] 的依据，就是 v0.9.1「两处错误恰好抵消」那类错误的翻版。
 *
 * 死区：|ω| < 3 dps 的样本丢弃。零偏会让静止时的积分一路漂走，
 * 8 秒足够漂出几十度 —— 那会把「转了 90°」淹掉。
 * ⚠️ 死区本身也是本项测不准刻度的原因之一：它同时吃掉了慢速段的真实角度。 */
static void bench_gyro(void)
{
    if (!bsp_imu_ready()) {
        Serial.println("[bench] IMU 未就绪，本项跳过");
        return;
    }

    bench_screen("GYRO 8s", "turn 90 deg", "then return");
    Serial.println("[bench] >>> 8 秒：把板子绕**一根轴**慢慢转 90°，再转回原位 <<<");
    Serial.println("[bench]     （慢一点，2 秒转过去、停一下、2 秒转回来）");

    double cum[3] = { 0, 0, 0 };
    double peak[3] = { 0, 0, 0 };
    int    maxw[3] = { 0, 0, 0 };
    uint32_t last_sec = 999;
    uint32_t last_lcd = 0;

    uint32_t last = micros();
    const uint32_t t0 = millis();
    while (millis() - t0 < 8000) {
        const uint32_t elapsed = millis() - t0;
        const uint32_t sec_left = 8 - elapsed / 1000;
        if (sec_left != last_sec) {
            last_sec = sec_left;
            bsp_ui_status(8, "left %lus", (unsigned long)sec_left);
            bsp_ui_status(10, "turn, stop, return");
        }

        bsp_imu_raw_t r;
        if (!bsp_imu_read(&r)) { delay(5); continue; }

        const uint32_t now = micros();
        const double   dt  = (now - last) / 1000000.0;
        last = now;
        if (dt <= 0 || dt > 0.5) continue;      /* 丢掉异常大的间隔 */

        const int16_t g[3] = { r.gx, r.gy, r.gz };
        for (int a = 0; a < 3; a++) {
            const double dps = (double)g[a] / (double)BSP_QMI8658_GYR_LSB_PER_DPS;
            if (fabs(dps) > fabs((double)maxw[a])) maxw[a] = (int)dps;
            if (fabs(dps) < 3.0) continue;      /* 死区，压零偏漂移 */
            cum[a] += dps * dt;
            if (fabs(cum[a]) > fabs(peak[a])) peak[a] = cum[a];
        }
        if (millis() - last_lcd > 120) {
            last_lcd = millis();
            bsp_ui_status(12, "X%+5.0f Y%+5.0f", cum[0], cum[1]);
            bsp_ui_status(14, "Z%+5.0f deg", cum[2]);
        }
        delay(5);
    }

    const char* axis = "XYZ";
    int dom = 0;
    for (int a = 1; a < 3; a++) if (fabs(peak[a]) > fabs(peak[dom])) dom = a;

    for (int a = 0; a < 3; a++) {
        Serial.printf("[bench] g%c 峰值%+7.1f° 终值%+7.1f° 最大角速度%+5d dps%s\n",
                      axis[a], peak[a], cum[a], maxw[a], a == dom ? "  <- 主轴" : "");
    }

    bsp_ui_status(12, "main g%c peak %.0f", axis[dom], peak[dom]);
    bsp_ui_status(14, "final %.0f deg", cum[dom]);

    const double pk = fabs(peak[dom]), fin = fabs(cum[dom]);
    if (pk >= 60.0 && pk <= 130.0 && fin <= 30.0) {
        bench_screen("GYRO PASS", "scale roughly OK", "still REF");
        Serial.println("[bench] 机器判据 PASS：主轴峰值落在 90°±，且转回后归零");
        Serial.println("[bench] ⚠️ 这只把 GYR_LSB_PER_DPS 从「没碰过」变成「量级对得上」，");
        Serial.println("[bench]    它仍然是 [REF] —— 排除得掉差一档，排除不掉 ±10%。");
    } else {
        bench_screen("GYRO NOT PASS", "can retry y", "");
        Serial.println("[bench] 机器判据 未过。峰值远大于 90° → 比例偏小（量程档位存疑）；");
        Serial.println("[bench]    峰值远小于 90° → 比例偏大，或转得太慢被死区吃掉了；");
        Serial.println("[bench]    终值不归零 → 没转回原位，或零偏太大。可重跑。");
    }
    delay(1200);
    bsp_bench_menu();
}

/* ── LCD rotation ─────────────────────────────────────────
 * BSP_LCD_MEM_W/H（240x320）自 v0.7.0 起标 [DOC]，理由是「rotation 0 下未被检验」——
 * GRAM 比屏大的那 80 行，只有转屏之后才会暴露出来：窗口设错的话
 * 转 90° 会看到整体平移或一侧被切掉。
 *
 * ⚠️ **本项只验显示，不验触摸。** 转屏之后触摸坐标映射就不再是 v0.14.0
 * 四角判读过的那一套了，两者要分开做。跑完自动转回 rotation 0。 */
static void bench_rotation(void)
{
    Serial.println("[bench] >>> rotation 1/2/3，每档 4 秒，请看标定图 <<<");
    Serial.println("[bench]     期望：四色边框仍贴满四边、白十字居中、无平移无切边");

    for (uint8_t r = 1; r <= 3; r++) {
        lcd.setRotation(r);
        bsp_display_calibration_pattern();
        Serial.printf("[bench] rotation=%u  尺寸 %dx%d\n", r, lcd.width(), lcd.height());
        delay(4000);
    }

    lcd.setRotation(0);
    bsp_display_calibration_pattern();
    Serial.println("[bench] 已转回 rotation=0（触摸坐标映射只在这一档验过）");
    Serial.println("[bench] ❓ 人判据：三档里有没有哪一档出现平移、切边或花屏？");
    Serial.println("[bench]    都正常 → BSP_LCD_MEM_W/H 的 240x320 得到实机背书");
    Serial.println("[bench]    某档被切掉一条 → GRAM 几何或 offset 在该档下不对");
    delay(1200);
    bsp_bench_menu();
}

static void bench_help(void)
{
    Serial.println("[bench] ── 阶段 2 判读台（发单个字符）──");
    Serial.println("[bench]  r  录音3秒→写SD→回放   你：说一句话，然后听");
    Serial.println("[bench]  g  手势捕获 30 秒       你：上/下/左/右滑、双击、长按");
    Serial.println("[bench]  b  背光 PWM 扫描        你：看亮度是否连续");
    Serial.println("[bench]  y  陀螺积分 8 秒        你：绕一轴转 90° 再转回");
    Serial.println("[bench]  o  rotation 1/2/3       你：看标定图有无平移/切边");
    Serial.println("[bench]  ?  再打印这张表");
}

void bsp_bench_banner(void)
{
    Serial.println("[bench] 阶段 2 判读台就绪，串口发 ? 看命令表");
}

void bsp_bench_poll(void)
{
    /* 一次性提示。**放在这里而不是 setup()**：setup() 在 main.cpp 里，
     * 那是五块板共用的文件，现在动不得（见 bsp_caps.h 的 BSP_DEMO_BENCH）。
     * 挂在首次 poll 上还有个好处 —— 它必然打在自检汇总行之后，
     * 而汇总行是 EVALUATION.md B2/B3 的判读锚点，前面多一行就要多解释一行。 */
    static bool announced = false;
    if (!announced) {
        announced = true;
        bsp_bench_banner();
    }

    int c = -1;
    if (Serial.available()) {
        c = Serial.read();
    } else {
        static bool was_down = false;
        bsp_touch_point_t p;
        const bool down = bsp_touch_read(&p);
        if (down && !was_down) {
            c = bench_button_at(p.x, p.y);
            bench_button_t b;
            if (c && bench_button_rect((char)c, &b)) {
                lcd.drawRoundRect(b.x - 2, b.y - 2, b.w + 4, b.h + 4, 5, TFT_GREEN);
            }
            Serial.printf("[bench] touch x=%u y=%u -> %c\n",
                          p.x, p.y, c ? (char)c : '-');
        }
        was_down = down;
        if (c <= 0) return;
    }

    switch (c) {
        case 'r': bench_record_playback(); break;
        case 'g': bench_gestures();        break;
        case 'b': bench_backlight();       break;
        case 'y': bench_gyro();            break;
        case 'o': bench_rotation();        break;
        case '?': bench_help();            break;
        case '\r': case '\n': case ' ':    break;   /* 回车换行不当成未知命令 */
        default:
            Serial.printf("[bench] 未知命令 '%c'，发 ? 看命令表\n", (char)c);
            break;
    }
}
