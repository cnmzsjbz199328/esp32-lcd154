#include <Arduino.h>
#include <Wire.h>
#include "bsp_pins.h"
#include "touch.h"

/* ── CST816S 寄存器 ────────────────────────────────────────────────────────
 * 全部抄自官方寄存器声明书 CST816S_register_declaration.pdf
 * （archive/touch_lcd_154/，登记在 docs/refs/archive.json）。
 * **不要凭记忆补寄存器地址** —— 那份 PDF 是本文件唯一的寄存器真值来源，
 * 网上流传的 CST816 驱动里有若干与它对不上的地址。
 */
#define CST816_REG_GESTURE        0x01  /* GestureID */
#define CST816_REG_FINGERNUM      0x02  /* 0: 无手指  1: 一根手指 */
#define CST816_REG_XPOS_H         0x03  /* [3:0] = Xpos[11:8]，后接 XL/YH/YL 可连读 */
#define CST816_REG_CHIP_ID        0xA7  /* 后接 ProjID@0xA8 / FwVersion@0xA9 */
#define CST816_REG_IRQ_CTL        0xFA
#define CST816_REG_DIS_AUTOSLEEP  0xFE

/* IrqCtl@0xFA 位定义 */
#define CST816_IRQ_EN_TEST        0x80  /* 使能后周期性自发低脉冲，与触摸无关 */
#define CST816_IRQ_EN_TOUCH       0x40
#define CST816_IRQ_EN_CHANGE      0x20
#define CST816_IRQ_EN_MOTION      0x10

static bool    s_ready = false;
static uint8_t s_chip  = 0;
static uint8_t s_proj  = 0;
static uint8_t s_fw    = 0;

/* 手册 §4.7 e/f 的时序图里，写完寄存器地址后**没有 Stop**，直接第二个 Start
 * 转读 —— 即重复起始条件。endTransmission(false) 才是这个波形，
 * 传 true 会插一个 Stop 进去。 */
static bool reg_read(uint8_t reg, uint8_t* buf, size_t n)
{
    Wire.beginTransmission(BSP_CST816_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)BSP_CST816_ADDR, (int)n) != (int)n) return false;
    for (size_t i = 0; i < n; i++) buf[i] = Wire.read();
    return true;
}

static bool reg_write(uint8_t reg, uint8_t val)
{
    Wire.beginTransmission(BSP_CST816_ADDR);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission(true) == 0;
}

bool bsp_touch_init(void)
{
    s_ready = false;

    /* TP_INT 只读不驱动。手册 §5 的 IOCtl@0xFD 有个 SOFT_RST 位，
     * 使能后主控拉低 IRQ 脚就等于软复位 —— 我们不碰它，也就不去驱动这根线。 */
    pinMode(BSP_PIN_TP_INT, INPUT_PULLUP);

    pinMode(BSP_PIN_TP_RST, OUTPUT);
    digitalWrite(BSP_PIN_TP_RST, LOW);
    delay(20);
    digitalWrite(BSP_PIN_TP_RST, HIGH);
    /* 300ms 不是拍脑袋：v0.3.0 实机上等 100ms 时 0x15 仍不应答，
     * 扫完一轮之后再单独探反而应答得了 —— 那次的差值就是这 300ms。 */
    delay(300);

    Wire.begin(BSP_PIN_I2C_SDA, BSP_PIN_I2C_SCL, BSP_I2C_FREQ);

    uint8_t id[3];
    if (!reg_read(CST816_REG_CHIP_ID, id, sizeof(id))) {
        Serial.printf("[touch] CST816 @0x%02X 读 ChipID 失败\n", BSP_CST816_ADDR);
        return false;
    }
    s_chip = id[0];
    s_proj = id[1];
    s_fw   = id[2];

    /* 关掉自动休眠。手册 §4.1：无触摸 2 秒自动进 standby。
     * 我们是**轮询**读坐标而不是等 IRQ，芯片一睡就只能读回全 0 ——
     * 那会被误判成「触摸坏了」。DisAutoSleep 非 0 即禁用自动低功耗。
     * 代价是待机电流从 6uA 抬到 dynamic 模式的 1.6mA，自检板可以接受；
     * 将来若要做省电，正确做法是改用 TP_INT 中断唤醒而不是把这句删掉。 */
    if (!reg_write(CST816_REG_DIS_AUTOSLEEP, 0x01)) {
        Serial.println("[touch] DisAutoSleep 写入失败");
        return false;
    }

    s_ready = true;
    Serial.printf("[touch] CST816 ready: id=%02X proj=%02X fw=%02X\n", s_chip, s_proj, s_fw);
    return true;
}

bool bsp_touch_ready(void)
{
    return s_ready;
}

bool bsp_touch_chip_ids(uint8_t* chip, uint8_t* proj, uint8_t* fw)
{
    if (chip) *chip = s_chip;
    if (proj) *proj = s_proj;
    if (fw)   *fw   = s_fw;
    return s_ready;
}

bool bsp_touch_raw(uint8_t out[6])
{
    if (!s_ready) return false;
    return reg_read(CST816_REG_GESTURE, out, 6);
}

bool bsp_touch_read(bsp_touch_point_t* p)
{
    if (p) { p->down = false; p->x = 0; p->y = 0; p->gesture = 0; }
    if (!s_ready) return false;

    /* 0x01..0x06 连读：Gesture / FingerNum / XposH / XposL / YposH / YposL */
    uint8_t b[6];
    if (!reg_read(CST816_REG_GESTURE, b, sizeof(b))) return false;
    if (b[1] == 0) return false;                     /* FingerNum == 0，没手指 */

    if (p) {
        p->gesture = b[0];
        /* XposH/YposH 只有 [3:0] 有效，高 4 位手册留空 —— 不掩掉会读出鬼坐标 */
        p->x    = (uint16_t)((b[2] & 0x0F) << 8 | b[3]);
        p->y    = (uint16_t)((b[4] & 0x0F) << 8 | b[5]);
        p->down = true;
    }
    return true;
}

/* 紧凑轮询而不是 attachInterrupt()：脉冲宽度由 IrqPluseWidth@0xED 决定，
 * 默认 10 x 0.1ms = 1ms，一圈 digitalRead 只要几微秒，抓得住；
 * 而中断回调里再去碰 I2C 会更麻烦。窗口内数下降沿。 */
static int count_falling(uint32_t window_ms)
{
    int  n    = 0;
    bool prev = true;                   /* 空闲高：IRQ 是低脉冲输出（手册 §3） */
    const uint32_t t0 = millis();
    while (millis() - t0 < window_ms) {
        const bool now = digitalRead(BSP_PIN_TP_INT) != LOW;
        if (prev && !now) n++;
        prev = now;
    }
    return n;
}

int bsp_touch_int_pulse_test(uint32_t window_ms, int* baseline_out)
{
    if (baseline_out) *baseline_out = -1;
    if (!s_ready) return -1;

    uint8_t saved = 0;
    if (!reg_read(CST816_REG_IRQ_CTL, &saved, 1)) return -1;

    /* ① 对照组：先把中断源全关掉，数同样长的窗口。
     *
     * **这一步是这个测法能不能算数的关键。** 只测 EnTest 打开时的脉冲数，
     * 「IO48 上有 55 个下降沿」既可以是芯片在打脉冲，也可以是一根没接的
     * 悬空脚在拾噪声 —— 两者给出的数字长得一模一样。
     * 有对照才分得开：关掉时安静、打开时密集，才谈得上「这根线通到那颗芯片」。
     * 这正是 Mic 那一项栽过的跟头：peak 非 0 被当成了 DIN 接对的证据，
     * 而底噪与串扰同样非 0。 */
    if (!reg_write(CST816_REG_IRQ_CTL, 0x00)) return -1;
    delay(20);                                   /* 让最后一个未完成的脉冲走完 */
    const int quiet = count_falling(window_ms);

    /* ② 实验组：EnTest 一位，芯片自己周期性打低脉冲，与有没有手指无关 */
    if (!reg_write(CST816_REG_IRQ_CTL, CST816_IRQ_EN_TEST)) return -1;
    delay(20);
    const int active = count_falling(window_ms);

    reg_write(CST816_REG_IRQ_CTL, saved);

    if (baseline_out) *baseline_out = quiet;
    return active;
}

const char* bsp_touch_gesture_name(uint8_t g)
{
    /* 取值表来自寄存器声明书 GestureID@0x01。表里没有的值一律 "?"，
     * 不要猜 —— 手册只印了这 7 个。 */
    switch (g) {
        case 0x00: return "none";
        case 0x01: return "up";
        case 0x02: return "down";
        case 0x03: return "left";
        case 0x04: return "right";
        case 0x05: return "click";
        case 0x0B: return "dclick";
        case 0x0C: return "long";
        default:   return "?";
    }
}
