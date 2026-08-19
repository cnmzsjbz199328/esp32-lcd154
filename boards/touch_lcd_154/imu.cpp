#include "imu.h"
#include "bsp_pins.h"

#include <Wire.h>
#include <math.h>
#include <string.h>

/* ── 寄存器 ────────────────────────────────────────────────
 * 来源：QMI8658C Datasheet（QST, Rev 0.6, 63 页），入仓于
 * archive/touch_lcd_154/QMI8658C.pdf，直链在官方 Resources 子页第 2 页。
 * 引用的表：Table 20（寄存器总表）、Table 23（通用寄存器）、
 * Table 24（配置寄存器）、Table 27（数据输出寄存器）、Table 7（灵敏度）。
 *
 * v0.15.0 写这组值时手册还没入档，六条全是推定，唯一的背书是
 * 「配成这样能读出 1g」。v0.16.0 手册到位后逐条核对，**无一处需要修正**。
 * 但这不追认当初那句话是多余的：实测能证「配成这样之后结果是什么」，
 * 证不了「这个 bit 叫什么」。两件事现在都有据了，名字才不再只是助记。
 */
#define QMI_REG_WHOAMI      0x00   /* Table 23：期望值 0x05 */
#define QMI_REG_REVISION    0x01   /* ⚠️ 手册自相矛盾，不可用作身份判据，见 SOURCES §4.12 */
#define QMI_REG_CTRL1       0x02   /* Table 24：SPI 接口设置与地址自增 */
#define QMI_REG_CTRL2       0x03   /* Table 24：加速度计 aFS<6:4> / aODR<3:0> */
#define QMI_REG_CTRL3       0x04   /* Table 24：陀螺仪 gFS<6:4> / gODR<3:0> */
#define QMI_REG_CTRL7       0x08   /* Table 24：bit0 aEN、bit1 gEN、bit7 syncSmpl */
#define QMI_REG_CTRL9       0x0A   /* Table 24：主机命令，见 Datasheet §5.8 */
#define QMI_REG_STATUS0     0x2E   /* Table 20/§5.4：bit0 aDA = 有新的加速度数据 */
#define QMI_REG_STATUS1     0x2F   /* Table 20/§5.4：bit0 CmdDone，读它会拉低 INT1 */
#define QMI_REG_TEMP        0x33   /* Table 27：TEMP_L@0x33 / TEMP_H@0x34 */
#define QMI_REG_ACC_X       0x35   /* Table 27：AX_L@0x35 … GZ_H@0x40，连续 12 字节，小端二补码 */

/* 每个值的每一位现在都能对到手册的表：
 *   CTRL1 = 0x60 → bit6 ADDR_AI = 1（地址自增，rd() 一次连读 12 字节的前提）
 *                   bit5 SPI_BE  = 1（只影响 SPI 读，本板走 I2C，无关）
 *   CTRL2 = 0x23 → aFS = 010 = ±8 g（⇒ 4096 LSB/g，Table 7）；aODR = 0011 = 1000 Hz
 *   CTRL3 = 0x53 → gFS = 101 = ±512 dps（⇒ 64 LSB/dps）；    gODR = 0011 = 1000 Hz
 *   CTRL7 = 0x03 → aEN = 1, gEN = 1（加速度计 + 陀螺仪同时使能）
 * 改任何一个值，必须同步改 bsp_pins.h 里对应的换算比例宏 —— 那两处是一体的。 */
#define QMI_CTRL1_VALUE     0x60
#define QMI_CTRL2_VALUE     0x23
#define QMI_CTRL3_VALUE     0x53
#define QMI_CTRL7_VALUE     0x03

/* ── IMU_INT 测试专用的临时配置（bsp_imu_int_pulse_test 用完就恢复）──
 * 只动 aODR 这一个变量，aFS 维持 010(±8g)：判据是**两个窗口的计数之比**，
 * 同时改量程会引入第二个变量，比值就不再只由 ODR 决定。
 *   0x27 → aFS=010, aODR=0111 = 62.5 Hz（Table 24 的 ODR 表）
 *   0x25 → aFS=010, aODR=0101 = 250  Hz
 * 两者相差正好 4 倍 —— 这个 4 是判据本身，不是凑出来的窗口宽度。 */
#define QMI_CTRL2_ODR_62HZ   0x27
#define QMI_CTRL2_ODR_250HZ  0x25
#define QMI_INT_ODR_SLOW_MHZ 62500   /* 毫赫兹，避免为 62.5 引入浮点 */
#define QMI_INT_ODR_FAST_MHZ 250000
#define QMI_INT_WIN_MS       400
/* Datasheet Table 26 的 CTRL9 命令。
 * 用 COPY_USID 而不是 NOP：NOP 字面意思是「无操作」，**它到底走不走完整握手、
 * 抬不抬 INT1，手册没说**。拿它做 INT1 探测的话，数不到沿有两种解释
 * （IO6 不是 INT1 / 这条命令本来就不抬 INT1），等于什么都没测到。
 * COPY_USID 是 Ctrl9R 类，明确「跟在 Ctrl9 协议之后向主机交数据」，
 * 必然走完整握手；且它只读器件序列号与固件版本，不改任何配置。 */
#define QMI_CMD_NOP          0x00
#define QMI_CMD_COPY_USID    0x10

static bool s_ready = false;

static bool rd(uint8_t reg, uint8_t* buf, size_t n)
{
    Wire.beginTransmission(BSP_QMI8658_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)BSP_QMI8658_ADDR, (int)n) != (int)n) return false;
    for (size_t i = 0; i < n; i++) buf[i] = Wire.read();
    return true;
}

static bool wr(uint8_t reg, uint8_t val)
{
    Wire.beginTransmission(BSP_QMI8658_ADDR);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
}

static inline int16_t le16(const uint8_t* p)
{
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

bool bsp_imu_init(void)
{
    if (s_ready) return true;

    /* 幂等：audio.cpp 与 test_i2c() 也各调一次，Arduino 的 Wire 允许重复 begin */
    Wire.begin(BSP_PIN_I2C_SDA, BSP_PIN_I2C_SCL, BSP_I2C_FREQ);

    Wire.beginTransmission(BSP_QMI8658_ADDR);
    if (Wire.endTransmission() != 0) return false;      /* 地址上没人，别往下配 */

    if (!wr(QMI_REG_CTRL1, QMI_CTRL1_VALUE)) return false;
    if (!wr(QMI_REG_CTRL2, QMI_CTRL2_VALUE)) return false;
    if (!wr(QMI_REG_CTRL3, QMI_CTRL3_VALUE)) return false;
    if (!wr(QMI_REG_CTRL7, QMI_CTRL7_VALUE)) return false;

    /* 配置写下去到第一组有效数据之间需要时间。没有手册给的建立时间，
     * 这个 200ms 是实测「够用」的经验值，不是手册值。 */
    delay(200);

    s_ready = true;
    return true;
}

bool bsp_imu_ready(void) { return s_ready; }

bool bsp_imu_read(bsp_imu_raw_t* out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!s_ready) return false;

    uint8_t b[12];
    if (!rd(QMI_REG_ACC_X, b, sizeof(b))) return false;

    out->ax = le16(b + 0);
    out->ay = le16(b + 2);
    out->az = le16(b + 4);
    out->gx = le16(b + 6);
    out->gy = le16(b + 8);
    out->gz = le16(b + 10);

    uint8_t t[2];
    if (rd(QMI_REG_TEMP, t, sizeof(t))) out->temp = le16(t);

    return true;
}

bool bsp_imu_chip_ids(uint8_t* id0, uint8_t* id1)
{
    uint8_t d[2];
    if (!rd(QMI_REG_WHOAMI, d, sizeof(d))) return false;
    if (id0) *id0 = d[0];
    if (id1) *id1 = d[1];
    return true;
}

/* ── IMU_INT(IO6) 脉冲测试 ─────────────────────────────────
 * 判据的完整推理见 imu.h 里这组声明上方那段。 */

static volatile uint32_t s_int_edges = 0;

static void IRAM_ATTR imu_int_isr(void)
{
    s_int_edges++;
}

/* 开一个窗口，同时数两样东西：
 *   - 引脚上的上升沿（ISR 计的，走硬件那条路）
 *   - STATUS0 的 aDA 位翻成 1 的次数（I2C 轮询，**完全不经过那根引脚**）
 * 两条路分开数，是为了让「芯片没出数据」与「出了但引脚没接到」可区分。
 * 没有第二条路的话，脉冲为 0 就只能报一个什么都说明不了的 WARN。 */
static uint32_t int_window(uint32_t ms, uint32_t* data_frames, bool* comm_ok)
{
    uint32_t frames = 0;
    s_int_edges = 0;

    const uint32_t t0 = millis();
    while (millis() - t0 < ms) {
        uint8_t st = 0;
        if (rd(QMI_REG_STATUS0, &st, 1)) {
            /* aDA 是「自上次读取以来有无新数据」，读一次即清 ——
             * 所以每读到一次 1 就是一帧，不需要自己做边沿检测。 */
            if (st & 0x01) frames++;
        } else if (comm_ok) {
            *comm_ok = false;
        }
        delayMicroseconds(200);
    }

    if (data_frames) *data_frames = frames;
    return s_int_edges;
}

bool bsp_imu_int_pulse_test(bsp_imu_int_test_t* out)
{
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!s_ready) return false;

    out->comm_ok  = true;
    out->slow_exp = (uint32_t)((uint64_t)QMI_INT_ODR_SLOW_MHZ * QMI_INT_WIN_MS / 1000000ULL);
    out->fast_exp = (uint32_t)((uint64_t)QMI_INT_ODR_FAST_MHZ * QMI_INT_WIN_MS / 1000000ULL);

    /* INPUT_PULLDOWN。**第一版写的是不带上下拉的 INPUT，那是错的**，
     * 实机一次就打脸：对照窗口（传感器全关）在 400ms 里数到 39065 个沿 ≈ 97kHz，
     * 判据被噪声底整个淹掉，报了「分不开」。
     *
     * 当时的理由是「加上下拉会把没接的脚钉住，悬空与接对就都数不到沿」——
     * 这条推理对**开漏**输出成立，对本器件不成立：Datasheet §3 引脚表把
     * INT1/INT2 标为 `O`（推挽），推挽驱动压得过内部那只弱电阻。
     * 于是弱下拉只影响一种情况：**没接的时候**，把线钉在低电平上，噪声消失。
     * 这正是对照窗口要的 —— 让「没接」给出 0，而不是给出四万。
     *
     * 选下拉不选上拉，是因为 INT2 边沿模式**空闲低、脉冲拉高**（§6.1），
     * 下拉与空闲电平同向，接对时连争都不争。 */
    pinMode(BSP_PIN_IMU_INT, INPUT_PULLDOWN);
    attachInterrupt(digitalPinToInterrupt(BSP_PIN_IMU_INT), imu_int_isr, RISING);

    /* ① 对照窗：两个传感器都关掉。没有数据就没有 DRDY，脉冲应当消失。
     *    这一窗测的其实是**噪声底**，与 TpInt 的「静」窗同一个作用。 */
    if (!wr(QMI_REG_CTRL7, 0x00)) out->comm_ok = false;
    delay(50);
    out->quiet = int_window(QMI_INT_WIN_MS, NULL, &out->comm_ok);

    /* ② 慢窗 62.5Hz。只开加速度计（aEN=1, gEN=0）—— 陀螺仪 ODR 与加速度计
     *    ODR 不同时，DRDY 由哪一路决定手册没有明说，那会让期望值失去依据。
     *    把变量减到一个，期望值才算得准。 */
    if (!wr(QMI_REG_CTRL2, QMI_CTRL2_ODR_62HZ)) out->comm_ok = false;
    if (!wr(QMI_REG_CTRL7, 0x01))               out->comm_ok = false;
    delay(100);
    out->slow = int_window(QMI_INT_WIN_MS, &out->data_slow, &out->comm_ok);

    /* ③ 快窗 250Hz。与 ② 只差 aODR 一档，计数应当变成 4 倍。 */
    if (!wr(QMI_REG_CTRL2, QMI_CTRL2_ODR_250HZ)) out->comm_ok = false;
    if (!wr(QMI_REG_CTRL7, 0x01))                out->comm_ok = false;
    delay(100);
    out->fast = int_window(QMI_INT_WIN_MS, &out->data_fast, &out->comm_ok);

    /* ④ 「手册可能漏印了使能位」窗。CTRL1 的 bit4:1 在本手册（Rev 0.6,
     *    ADVANCE INFORMATION）里整段标 Reserved，但 QMI8658 系列的其它文档中
     *    bit3/bit4 正是 INT1_EN/INT2_EN。本手册**已经在 REVISION_ID 上
     *    自相矛盾过一次**（SOURCES §4.12），"Reserved" 未必可信。
     *    试着把这两位置起来再跑一遍 250Hz 窗：出脉冲就说明使能位真实存在。
     *    bit6(ADDR_AI) 必须保留 —— 连读 12 字节靠它。 */
    if (!wr(QMI_REG_CTRL1, QMI_CTRL1_VALUE | 0x18)) out->comm_ok = false;
    if (!wr(QMI_REG_CTRL2, QMI_CTRL2_ODR_250HZ))    out->comm_ok = false;
    if (!wr(QMI_REG_CTRL7, 0x01))                   out->comm_ok = false;
    delay(100);
    out->fast_inten = int_window(QMI_INT_WIN_MS, &out->data_inten, &out->comm_ok);
    if (!wr(QMI_REG_CTRL1, QMI_CTRL1_VALUE)) out->comm_ok = false;

    /* ⑤ INT1 回退探测。走一次 CTRL9 NOP 握手：Datasheet §5.8 说命令执行完
     *    会抬 INT1，主机读 STATUS1(CmdDone) 后它再被拉低。
     *    IO6 若接的是 INT1，这里应当出现一个上升沿；接 INT2 的话这一步
     *    通常也数不到（传感器已关，无 DRDY）。**两根线因此可以分开认领。** */
    if (!wr(QMI_REG_CTRL7, 0x00)) out->comm_ok = false;
    delay(50);
    /* 两次尝试：先在传感器关闭下发命令，不成再带着加速度计发一次。
     * 第一版固定等 50ms 就去读，结果 CmdDone=0 —— 那样「没数到沿」有两种解释
     * （IO6 不是 INT1 / 命令压根没执行完），等于没测。改成轮询等 CmdDone，
     * 让「命令确实执行过」成为可观测的前提，否定结论才立得住。 */
    for (int attempt = 0; attempt < 2 && !out->cmd_done; attempt++) {
        if (attempt == 1) {
            /* 第二次带上加速度计 —— CTRL9 会不会依赖传感器在跑，手册没说。
             * 这一次的代价是 DRDY 也会打脉冲，但 IO6 是不是 INT2 上面已经问过了。 */
            if (!wr(QMI_REG_CTRL2, QMI_CTRL2_ODR_62HZ)) out->comm_ok = false;
            if (!wr(QMI_REG_CTRL7, 0x01))               out->comm_ok = false;
            delay(100);
        }

        s_int_edges = 0;
        if (!wr(QMI_REG_CTRL9, QMI_CMD_COPY_USID)) out->comm_ok = false;

        const uint32_t t0 = millis();
        while (millis() - t0 < 300) {
            uint8_t st1 = 0;
            if (!rd(QMI_REG_STATUS1, &st1, 1)) { out->comm_ok = false; break; }
            if (st1 & 0x01) { out->cmd_done = true; break; }
            delay(5);
        }
        out->int1_edges = s_int_edges;
        out->cmd_tries  = (uint32_t)attempt + 1;
    }
    /* CmdDone 是这次探测的**见证**：它为 1 说明命令确实执行了、按手册 §5.8
     * INT1 应当被抬起过。于是「CmdDone=1 而 IO6 零沿」才构成
     * **证据支持的否定**（IO6 不是 INT1），而不是「这次没测到」。 */

    detachInterrupt(digitalPinToInterrupt(BSP_PIN_IMU_INT));

    /* 恢复 bsp_imu_init() 的配置。**不恢复的话后面的 IMU 项会读到关掉的传感器** ——
     * 自检里 test_imu() 排在本项之后，重力模长会直接变 0。 */
    if (!wr(QMI_REG_CTRL2, QMI_CTRL2_VALUE)) out->comm_ok = false;
    if (!wr(QMI_REG_CTRL3, QMI_CTRL3_VALUE)) out->comm_ok = false;
    if (!wr(QMI_REG_CTRL7, QMI_CTRL7_VALUE)) out->comm_ok = false;
    delay(200);   /* 与 bsp_imu_init() 同一个建立时间 */

    return out->comm_ok;
}

uint32_t bsp_imu_accel_mg(uint8_t samples)
{
    if (!s_ready || samples == 0) return 0;

    /* 先对**向量**求平均再取模，不是对每次的模长求平均。
     * 两者在静止时几乎一样，在晃动时差别很大：前者会因方向抵消而偏小
     * （于是判成 WARN，正确地反映「这次读数不可信」），后者会把晃动
     * 当成更大的重力，反而更容易蒙混过关。 */
    int32_t sx = 0, sy = 0, sz = 0;
    int      n  = 0;

    for (uint8_t i = 0; i < samples; i++) {
        bsp_imu_raw_t r;
        if (bsp_imu_read(&r)) {
            sx += r.ax; sy += r.ay; sz += r.az;
            n++;
        }
        delay(5);
    }
    if (n == 0) return 0;

    const float ax = (float)sx / n;
    const float ay = (float)sy / n;
    const float az = (float)sz / n;
    const float mag = sqrtf(ax * ax + ay * ay + az * az);

    return (uint32_t)(mag * 1000.0f / (float)BSP_QMI8658_ACC_LSB_PER_G + 0.5f);
}
