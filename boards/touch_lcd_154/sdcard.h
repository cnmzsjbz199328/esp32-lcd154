#pragma once
#include <Arduino.h>

/* TF 卡槽：**SD_MMC 4-bit (SDIO)，不是 SPI**（bsp_pins.h IO13~IO18）。
 * 0.85 板在这件事上栽过 —— 文档写成 SPI，照着写怎么都初始化不了。
 * 本板引脚表把 SD_D0..D3 / CMD / CLK 六根线列全了，六根线的形态只能是 SDIO。
 *
 * ⚠️ 六个引脚全是 [DOC]，未插卡实测过。 */

bool        bsp_sd_init(void);       /* 未插卡时返回 false，这是正常情况不是错误 */
void        bsp_sd_deinit(void);
bool        bsp_sd_ready(void);
uint64_t    bsp_sd_size_mb(void);    /* 未挂载时为 0 */
const char* bsp_sd_type(void);       /* "MMC"/"SDSC"/"SDHC"/"NONE"/"-" */

/* 写一个小文件再读回比对。cardSize() 只证明「卡认出来了」，
 * 证明不了四根数据线都通 —— 只接通 D0 的 1-bit 误接也能报出正确容量。
 * 未挂载时返回 false。 */
bool bsp_sd_rw_check(void);
