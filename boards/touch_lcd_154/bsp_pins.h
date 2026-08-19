/**
 * bsp_pins.h — Waveshare ESP32-S3-Touch-LCD-1.54 引脚与硬件参数总表
 *
 * 这是本板唯一的引脚真值来源。新写任何代码都从这里取值，不要再抄文档。
 *
 * 【状态标记】
 *   [OK]     实机烧录验证通过，可直接信任
 *   [REF]    抄自官方 Arduino 示例（waveshareteam/ESP32-S3-Touch-LCD-1.54），未实测
 *   [DOC]    仅来自 Waveshare 文档，未实测，可信度最低
 *
 * v0.7.0 起，官方 wiki 的 Pinout Definition 表已完整入档（docs/SOURCES.md §1 #5）。
 * 全部 [OK] 项已与该表逐行交叉核对，无一冲突 —— 两个独立来源互相印证。
 */
#pragma once

#include <driver/spi_master.h>

// ============================================================================
// LCD — ST7789 240x240, 4线 SPI
// 官方表：IO21 LCD_CS / IO38 LCD_CLK / IO39 LCD_DIN / IO40 LCD_RST
//         IO45 LCD_DC / IO46 LCD_BL —— 与实机验证结果完全一致
// ============================================================================
#define BSP_PIN_LCD_SCLK    38   // [OK] 标定图正常，显示链路整体验证
#define BSP_PIN_LCD_MOSI    39   // [OK] 标定图正常，显示链路整体验证
#define BSP_PIN_LCD_MISO    -1   // [OK] 只写不接，实机无需读回
#define BSP_PIN_LCD_DC      45   // [OK] 标定图正常，显示链路整体验证
#define BSP_PIN_LCD_RST     40   // [OK] 标定图正常，显示链路整体验证
#define BSP_PIN_LCD_CS      21   // [OK] 标定图正常，显示链路整体验证
#define BSP_PIN_LCD_BL      46   // [OK] 高电平点亮；v0.22.0 实机 PWM 扫描为连续渐变
#define BSP_LCD_SPI_HOST    SPI2_HOST // [OK] 随显示链路整体验证
#define BSP_LCD_SPI_FREQ    40000000 // [OK] 该频率下实机无花屏，未上探极限

// --- ST7789 面板/GRAM 几何 ---
// 官方 wiki：控制器 GRAM 为 240x320，屏本身 240(H)x240(V)，「内部 RAM 未被用满」
#define BSP_LCD_W           240  // [OK] 自检 LCD 项报 240x240
#define BSP_LCD_H           240  // [OK] 自检 LCD 项报 240x240
#define BSP_LCD_MEM_W       240  // [OK] rotation 1/2/3 标定图无平移、切边、花屏
#define BSP_LCD_MEM_H       320  // [OK] rotation 1/2/3 标定图无平移、切边、花屏
#define BSP_LCD_OFFSET_X    0    // [OK] 标定图四色边框贴满四边，无平移
#define BSP_LCD_OFFSET_Y    0    // [OK] 标定图四色边框贴满四边，无平移
#define BSP_LCD_INVERT      true // [OK] 标定图未反色，改 false 会整体反色
#define BSP_LCD_RGB_ORDER   false// [OK] 标定图红绿蓝顺序正确，false = BGR

// ============================================================================
// I2C — 触摸 / 编解码器 / IMU 共用一条总线
// 官方表 IO41/IO42 一格里同时写着 TP_SCL、CODEC_SCL、IMU_SCL、SCL，确认共用
// ============================================================================
#define BSP_PIN_I2C_SDA     42   // [OK] 扫描到 4 个设备，引脚确认
#define BSP_PIN_I2C_SCL     41   // [OK] 扫描到 4 个设备，引脚确认
#define BSP_I2C_FREQ        400000 // [OK] 该频率下扫描正常

// 地址为实机三遍扫描稳定命中；器件身份取自官方板载资源清单（§1 #5）。
// v0.12.0 起 **ES8311 已有寄存器级证实**（见下方 chip-id）；
// ES7210 / QMI8658 仍停在「地址在线 + wiki 载明」—— 两个来源指向同一结论
// 不等于寄存器级证实。这两颗不是没去读，是**没有期望值可判**（SOURCES §4.9）。
#define BSP_ES8311_ADDR     0x18 // [OK] 三遍稳定在线，wiki 载明为 ES8311
// v0.11.0：ES8311 手册入档，chip-id 终于有了**期望值**。在此之前自检只能
// 把 0xFD/0xFE 的读数原样打印（「读出来了」），不敢判 PASS（没做到「认出来了」）。
// v0.12.0：实机读出 0xFD/0xFE = 0x83/0x11，与手册期望值一致 —— 转 [OK]。
// 这是本板第一次做到「认出来了」而不只是「读出来了」：0x18 上应答的那颗
// 确实是 ES8311，不再是「地址对得上所以大概是它」的推断。
#define BSP_ES8311_CHIP_ID1 0x83 // [OK] 实机读 REGISTER 0XFD = 0x83，与 ES8311 Datasheet (DEFAULT 1000 0011) 一致
#define BSP_ES8311_CHIP_ID2 0x11 // [OK] 实机读 REGISTER 0XFE = 0x11，与 ES8311 Datasheet (DEFAULT 0001 0001) 一致
#define BSP_ES7210_ADDR     0x40 // [OK] 三遍稳定在线，wiki 载明为 ES7210
#define BSP_QMI8658_ADDR    0x6B // [OK] 三遍稳定在线，wiki 载明为 QMI8658

// ============================================================================
// 触摸 — CST816
// ============================================================================
#define BSP_PIN_TP_RST      47   // [OK] 拉高后 0x15 才应答，复位脚身份确认
#define BSP_PIN_TP_INT      48   // [OK] IrqCtl@0xFA EnTest 对照实测：关中断 0 个下降沿 / 开 EnTest 54 个
#define BSP_CST816_ADDR     0x15 // [OK] 释放复位后三遍稳定应答 + CST816S Datasheet: 7-bit device address 0x15
// CST816S 有身份寄存器 ChipID@0xA7 / ProjID@0xA8 / FwVersion@0xA9（寄存器声明书已入档），
// 但**手册没有印出 ChipID 的期望值** —— 与 ES8311 不同，这里只能读不能判。
// v0.14.0 实机读出 id=B6 proj=27 fw=01，**照样只是「读出来了」**：没有期望值就
// 判不了它是不是 CST816S。想升到「认出来了」，缺的是一份印着 ChipID 期望值的资料。
//
// TP_INT 转 [OK] 靠的是**对照**而不是「数到了脉冲」：EnTest 关掉时 IO48 一个下降沿
// 都没有，打开时 600ms 内 54 个。只测开的那一边的话，「悬空脚拾噪声」会给出
// 一模一样的数字 —— Mic 的 peak 非 0 就是这么栽的（见 BSP_PIN_I2S_DIN 上方那段）。

// ============================================================================
// 按键（均为低电平有效，需 INPUT_PULLUP）
// 官方表：IO0 KEY_MINUS / IO4 KEY_PLUS / IO5 KEY_PWR
// 外壳丝印是「+/KEY」「PWR」「BOOT/-」—— BOOT 键兼作减号键
// ============================================================================
#define BSP_PIN_BTN_BOOT    0    // [OK] 实测：物理 BOOT 键 = GPIO0，官方名 KEY_MINUS
#define BSP_PIN_BTN_KEY     4    // [OK] 实测：物理 KEY 键 = GPIO4，官方名 KEY_PLUS
#define BSP_PIN_BTN_PWR     5    // [OK] 实测：物理 PWR 键 = GPIO5，官方名 KEY_PWR

// ============================================================================
// 电源 / 电池 —— v0.7.0 从官方表新增，此前本板一直以为「无电池」
// BAT_EN 与 0.85 板的电源锁存(GPIO2)同位置同用途 —— v0.13.0 实机证实：
// USB 供电下开机后拔掉 USB，板子继续运行。bsp_board_init() 第一句拉高它是对的。
// ============================================================================
#define BSP_PIN_BAT_ADC     1    // [OK] 接锂电池后 10 次开机稳定读出 raw≈1370mV，悬空脚不会给出这个值
#define BSP_PIN_BAT_EN      2    // [OK] 拔掉 USB 后板子继续运行，电源锁存成立
#define BSP_PIN_CHARGE_STAT 3    // [DOC] 官方表 IO3 CHG_STAT
// 原理图确认: VBAT - R27(200K) - BAT_ADC - R32(100K) - GND，上臂 R27、下臂 R32 [REF]
//
// v0.13.0 实机：电池为 **3.7V 标称 1000mAh 锂电**，工作区间 3.0~4.2V；实测 raw≈1372mV。
// 由此可定量框出比值范围：3.0 ≤ 1.372×ratio ≤ 4.2 ⇒ **ratio ∈ [2.19, 3.07]**。
//   - 上界 3.07 紧挨 3.0（对应 4.21V 满电），与 chg1（充电完成）、自检报 100% 自洽。
//   - **1.5 被排除**（v0.9.1 把上下臂记反时会算出的那个值）。
// 但标记仍维持 [REF]：**ratio=2.9 同样落在 [2.19, 3.07] 内**，实测数据分不开
// 2.9 与 3.0 —— 把它们分开的是原理图那对 200K/100K，而那正是 [REF] 本身。
// 缺的仍是一个独立测量（万用表量电池正负极）。
// **排除错误答案不等于测到正确答案**，这正是 v0.9.1「两处错误恰好抵消」躲过去的原因。
#define BSP_BAT_ADC_RATIO   3.0f // [REF] 原理图上臂 R27(200K) + 下臂 R32(100K)，(200K+100K)/100K = 3.0

// ============================================================================
// 音频 — ES8311 放音 + ES7210 双麦 + NS4150B 功放
// v0.7.0 从官方表新增，引脚与 0.85 板完全一致。
// v0.12.0 本板实机验证放音链路：听见自检那声 1kHz —— 一次发声同时坐实
// PA_CTRL/MCLK/BCLK/LRCK/DOUT 五根线。**录音侧的 DIN 不在其中**，见下方。
// ============================================================================
#define BSP_PIN_PA_CTRL     7    // [OK] 听见 1kHz，功放使能成立
#define BSP_PIN_I2S_MCLK    8    // [OK] 听见 1kHz，放音链路整体验证
#define BSP_PIN_I2S_BCLK    9    // [OK] 听见 1kHz，放音链路整体验证
#define BSP_PIN_I2S_LRCK    10   // [OK] 听见 1kHz，放音链路整体验证
// DIN 是**输入**方向，「听见 1kHz」一点都证不到它 —— 放音走 DOUT。
// 自检 Mic 项 peak 非 0 也不够：底噪与串扰同样非 0。
// 判据只有 hardware_config.md §7 那一条，v0.13.0 实机执行通过。
#define BSP_PIN_I2S_DIN     11   // [OK] 说话 RMS≥本底×4 且录音写卡回放为原句；电平条也随说话起伏
#define BSP_PIN_I2S_DOUT    12   // [OK] 听见 1kHz，放音链路整体验证

// ============================================================================
// IMU — QMI8658 六轴
// ============================================================================
// ⚠️ v0.19.0 首次实机测这根脚，**结论是否定的**：IO6 上数不到任何 IMU 中断。
// 维持 [DOC] 而不是转 [OK]，也不改成别的值 —— 网络名对得上，行为对不上。
//   引脚表本身有两个独立来源且一致：官方 wiki 表 IO6 IMU_INT，
//   原理图按 y 坐标配对同样给出 `IMU_INT ↔ IO6`（tools/harvest_pdf.py --pairs）。
//   但五轮实机、四种条件下，IO6 的上升沿计数**恒为 0**：
//     ① DRDY 62.5Hz / 250Hz（syncSmpl=0，手册 §6.1 说 INT2 按 ODR 打沿）
//     ② CTRL1 bit3/bit4 置起（手册标 Reserved，怀疑是漏印的 INT_EN，试了也没用）
//     ③ CTRL9 握手抬 INT1（**但握手本身没完成**，这一条至今没测到）
//   同一窗口内芯片确实在出数据：I2C 轮询 STATUS0.aDA 数到 99 帧 / 期望 100 ——
//   那一路完全不经过这根引脚，所以「芯片没工作」已被排除。
// 详见 docs/SOURCES.md §4.13。自检 ImuInt 项因此恒为 WARN。
#define BSP_PIN_IMU_INT     6    // [DOC] 官方表+原理图均为 IO6，但实机零沿，见上

// v0.15.0 这个值是**由重力反推**出来的：静止三轴模长 4042/3987 LSB 两姿态均为 1g。
// v0.16.0 手册入档，Table 7 印着 ±8g → 4,096 LSB/g，**与反推值一字不差**。
// 于是它有了两个互相独立的来源：一个物理常量，一个厂商手册。值未变。
// 顺带把 v0.15.0 说「证不到」的那件事证了：CTRL2=0x23 的 aFS<2:0>=010，
// 手册明写就是 ±8g（见 imu.cpp）。当时的谨慎是对的，现在的确认也是真的。
#define BSP_QMI8658_ACC_LSB_PER_G 4096 // [OK] 实机静止模长 4042/3987 LSB 均为 1g，与 QMI8658C Datasheet Table 7 (±8g → 4,096 LSB/g) 一致

// 器件身份。v0.15.0 只能打印这个字节，因为手册没入档、没有期望值可判。
// v0.16.0 手册到位：Table 23 印着 `WHO_AM_I 0x05 - to identify the device is a QST sensor`，
// 实机读 0x00 = 0x05，对上了。自检因此由「打印」升级为「判定」，与 ES8311 走的是同一条路。
#define BSP_QMI8658_CHIP_ID  0x05 // [OK] 实机读 0x00 = 0x05，与 QMI8658C Datasheet Table 23 (WHO_AM_I 0x05) 一致

// ⚠️ **REVISION_ID(0x01) 不可用作身份判据**，手册自相矛盾：Table 20 的默认值列写
//    01101000 (=0x68)，Table 23 同一个寄存器写 0x79，而实机读到的是 0x7C —— 三个数。
//    因此本板不为它定义任何宏，自检也不判它。详见 SOURCES.md §4.12。

// 陀螺仪换算比例。CTRL3=0x53 的 gFS<2:0>=101，手册 CTRL3 表为 ±512 dps ⇒ 32768/512 = 64。
// [REF] 而非 [OK]：加速度那条「静止必为 1g」的判据在陀螺仪上**没有对应物** ——
// 静止时角速度就是 0，而 0 证不出比例。要转 [OK] 得靠转台或已知角速度。
#define BSP_QMI8658_GYR_LSB_PER_DPS 64 // [REF] QMI8658C Datasheet CTRL3 表；v0.22.0 实机积分只证量级对得上，排除不掉 ±10%

// 温度换算。[REF] 同理：实机读数 31.9°C 落在合理区间，但「室温大概是这个数」
// 不是判据 —— 没有第二支温度计，就没有独立结论。
#define BSP_QMI8658_TEMP_LSB_PER_C 256 // [REF] QMI8658C Datasheet §5.2：(1/256)°C per LSB

// ============================================================================
// Micro SD — SD_MMC 4-bit (SDIO)，不是 SPI
// v0.12.0 实机验证：6 次冷启动全部挂载成功，SDHC 29818MB，rw 逐字节比对通过。
// 六根线一起转 [OK] 的依据是 rwOK 而不是容量 —— 只有 D0 通的 1-bit 误接也能
// 报出正确容量（hardware_config.md §8），所以容量对不能作为判据。
// ============================================================================
#define BSP_PIN_SD_D2       13   // [OK] 6 次冷启动 SD_MMC 4-bit 挂载 + rw 校验通过
#define BSP_PIN_SD_D3       14   // [OK] 6 次冷启动 SD_MMC 4-bit 挂载 + rw 校验通过
#define BSP_PIN_SD_CMD      15   // [OK] 6 次冷启动 SD_MMC 4-bit 挂载 + rw 校验通过
#define BSP_PIN_SD_CLK      16   // [OK] 6 次冷启动 SD_MMC 4-bit 挂载 + rw 校验通过
#define BSP_PIN_SD_D0       17   // [OK] 6 次冷启动 SD_MMC 4-bit 挂载 + rw 校验通过
#define BSP_PIN_SD_D1       18   // [OK] 6 次冷启动 SD_MMC 4-bit 挂载 + rw 校验通过
