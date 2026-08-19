#pragma once
#include <Arduino.h>

/* 触摸链路：CST816S 自容式单点触摸控制器，I2C 从机地址 0x15。
 *
 * ⚠️ 硬约束：CST816S 与 ES8311 / ES7210 / QMI8658 共用 IO42/IO41 这条 I2C 总线
 * （bsp_pins.h 的 BSP_PIN_I2C_SDA/SCL），复位脚 TP_RST 是本板独占的 IO47。
 *
 * ⚠️ **任何人拉动 TP_RST 之后都必须重新调用 bsp_touch_init()。** 复位会把
 * DisAutoSleep 的配置清回默认值，芯片会在无触摸 2 秒后进 standby，
 * 于是 bsp_touch_read() 读回来的坐标全是 0 —— 看起来像「触摸坏了」，
 * 实际是「触摸睡了」。自检的 test_i2c() 正好会拉一次 TP_RST，所以
 * test_touch() 排在它后面并重新 init。
 *
 * 寄存器定义全部来自官方寄存器声明书，见 touch.cpp 顶部。
 */

typedef struct {
    bool     down;      /* FingerNum != 0 */
    uint16_t x;         /* 0..239，与 LCD 同坐标系（rotation 0 下未做任何变换） */
    uint16_t y;
    uint8_t  gesture;   /* GestureID@0x01 原值，未解释 */
} bsp_touch_point_t;

/* 复位 + 探测 + 配置。**不做 s_ready 短路**，每次调用都真复位（约 320ms），
 * 理由见上面那条关于 TP_RST 的硬约束。 */
bool bsp_touch_init(void);
bool bsp_touch_ready(void);

/* 有手指时返回 true 并填充 *p；无手指或通信失败返回 false（*p 被清零）。 */
bool bsp_touch_read(bsp_touch_point_t* p);

/* 诊断用：0x01..0x06 六个寄存器的原始读数，I2C 读失败返回 false。
 * 与 bsp_touch_read() 的差别是**不做 FingerNum 过滤** —— 排障时必须能分开
 * 「读得到但 FingerNum 恒 0」（芯片在睡 / 触摸层没接上）和「根本读不到」
 * （I2C 断了）。bsp_touch_read() 对这两种情况都只返回 false，分不出来。 */
bool bsp_touch_raw(uint8_t out[6]);

/* ChipID@0xA7 / ProjID@0xA8 / FwVersion@0xA9 的原始读数。
 * ⚠️ **只能读，不能判** —— 寄存器声明书没有印出 ChipID 的期望值，
 * 这与 ES8311 的 0xFD/0xFE 有一手期望值的情况完全不同。 */
bool bsp_touch_chip_ids(uint8_t* chip, uint8_t* proj, uint8_t* fw);

/* IrqCtl@0xFA 的 EnTest 位自测：置位后芯片会周期性地自己在 IRQ 脚上产生低脉冲，
 * **不需要手指**。这是本板唯一能在运行时机器判定 TP_INT 引脚接得对不对的手段。
 *
 * 带对照组：先关掉全部中断源数一个窗口（写回 *baseline_out），再开 EnTest 数一个
 * 窗口（作为返回值）。**判据是两者的差**，不是活跃窗口的绝对值 ——
 * 一根悬空的脚拾噪声也能数出一堆下降沿。
 * I2C 读写失败返回 -1（此时 *baseline_out 也是 -1）。调用后 IrqCtl 会被还原。 */
int bsp_touch_int_pulse_test(uint32_t window_ms, int* baseline_out);

const char* bsp_touch_gesture_name(uint8_t g);
