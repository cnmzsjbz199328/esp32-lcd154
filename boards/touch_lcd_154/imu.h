#pragma once
#include <Arduino.h>

/* 姿态链路：0x6B 上的 QMI8658C 六轴（三轴加速度 + 三轴陀螺）。
 * v0.16.0 起「称其为」变成「是」—— WHO_AM_I 对上了手册期望值，见下。
 *
 * ⚠️ 硬约束：与 CST816 / ES8311 / ES7210 共用 IO42/IO41 这条 I2C 总线
 * （bsp_pins.h 的 BSP_PIN_I2C_SDA/SCL）。本模块自己调 Wire.begin()，幂等，
 * 与 audio.cpp / test_i2c() 谁先谁后都不影响。
 *
 * v0.16.0：**手册入档，身份判定成立。** QMI8658C Datasheet Table 23 印着
 * `WHO_AM_I 0x05 - to identify the device is a QST sensor`，实机读 0x00 = 0x05。
 * 与 ES8311 走的是完全同一条路：v0.11.0 拿到手册才有期望值，v0.12.0 才对上。
 *
 * ⚠️ **只判 0x00，不判 0x01。** REVISION_ID 的手册自相矛盾 —— Table 20 的默认值列
 * 写 01101000(=0x68)，Table 23 同一个寄存器写 0x79，而实机读到 0x7C。三个数。
 * 拿它去判 PASS/FAIL 会让一块完全正常的板子报 FAIL。`bsp_imu_chip_ids()` 仍把
 * 两个字节都交出来，但第二个只供打印与排障。详见 docs/SOURCES.md §4.12。
 *
 * 本模块另有一条**不依赖手册**的判据：**重力。** 静止时三轴加速度的模长必须是 1g，
 * 它同时校验寄存器映射、量程换算与器件是否真在工作，且不可能靠巧合蒙对。
 * v0.15.0 全靠它；v0.16.0 手册来了也不撤 —— 身份对了不等于链路通，
 * 两条判据管的是不同的失效模式（见 SOURCES.md §4.11）。
 */

typedef struct {
    int16_t ax, ay, az;   /* 加速度原始 LSB，换算见 BSP_QMI8658_ACC_LSB_PER_G */
    int16_t gx, gy, gz;   /* 角速度原始 LSB，量程未标定，仅用于判断「在不在动」 */
    int16_t temp;         /* 温度原始值，未标定 */
} bsp_imu_raw_t;

/* 上电配置加速度计 + 陀螺仪。幂等：已就绪时直接返回 true。 */
bool bsp_imu_init(void);
bool bsp_imu_ready(void);

/* 读一组原始值。通信失败返回 false（*out 被清零）。 */
bool bsp_imu_read(bsp_imu_raw_t* out);

/* 读 0x00/0x01 两个字节原样返回。**不判定身份**，理由见文件头。 */
bool bsp_imu_chip_ids(uint8_t* id0, uint8_t* id1);

/* 采样 n 次取平均后的加速度模长，单位 mg（1000 = 1g）。
 * 静止放置时应接近 1000 —— 这是本模块唯一的机器判据。
 * 未就绪或通信失败返回 0。 */
uint32_t bsp_imu_accel_mg(uint8_t samples = 16);

/* ── IMU_INT(IO6) 的引脚验证 ────────────────────────────────
 * v0.19.0 新增。在此之前这根脚**一次都没被驱动过**（bsp_pins.h 里恒为 [DOC]）。
 *
 * 判据比 TpInt 那套「静默 vs 密集」更强一档：**脉冲率必须跟着 ODR 走。**
 * QMI8658C Datasheet §6.1 明写，syncSmpl=0（CTRL7 bit7，本板一直是 0）时
 * INT2 处于边沿模式、**按 ODR 打上升沿**。于是改 aODR 就能改脉冲率：
 * 62.5Hz 窗与 250Hz 窗的计数应当成 4 倍关系。
 *
 * ⚠️ **为什么不满足于「关掉安静、打开密集」。** 一根悬空的脚拾噪声，能凑出
 * 「安静/密集」的对照（TpInt 就是靠十倍差距才排除掉这种解释），但**凑不出
 * 「计数正比于我配的 ODR」** —— 噪声不知道我往 CTRL2 里写了什么。
 *
 * ⚠️ 三个窗口全静默时**不能直接判 IO6 接错**，有四种成因：
 *   ① IO6 接的是 INT1 不是 INT2  ② 引脚表错了  ③ 没接  ④ 芯片没在出数据
 * 本函数因此额外做两件事把它们分开：
 *   - `int1_edges`：走一次 CTRL9 NOP 握手（Datasheet §5.8，Ctrl9 类，无前置数据），
 *     手册说执行完会**抬 INT1**、读 STATUS1 后拉低。IO6 上因此出现一个沿 → ①
 *   - `data_slow/data_fast`：轮询 STATUS0 的 aDA 位数「芯片出了几帧数据」。
 *     这一路**完全不经过那根引脚**，所以它非 0 而脉冲为 0，就排除了 ④。
 *
 * 本函数会临时改写 CTRL2/CTRL7，返回前恢复成 bsp_imu_init() 的配置。 */
typedef struct {
    bool     comm_ok;      /* 全程 I2C 读写是否都成功 */
    uint32_t quiet;        /* 对照窗：aEN=gEN=0，期望 ~0 */
    uint32_t slow;         /* aODR=62.5Hz 窗的上升沿数 */
    uint32_t fast;         /* aODR=250Hz  窗的上升沿数 */
    uint32_t slow_exp;     /* 上面两个的期望值，由 ODR × 窗宽算出 */
    uint32_t fast_exp;
    uint32_t data_slow;    /* 同窗内 STATUS0.aDA 数到的帧数（不经过引脚） */
    uint32_t data_fast;
    uint32_t fast_inten;   /* 250Hz 窗，但把 CTRL1 的 bit3/bit4 也置起来 */
    uint32_t data_inten;
    uint32_t int1_edges;   /* CTRL9 握手期间 IO6 上的上升沿 */
    bool     cmd_done;     /* STATUS1.CmdDone —— 上面那次握手确实执行过的见证 */
    uint32_t cmd_tries;    /* 握手试了几次（第 2 次会带上加速度计） */
} bsp_imu_int_test_t;

bool bsp_imu_int_pulse_test(bsp_imu_int_test_t* out);
