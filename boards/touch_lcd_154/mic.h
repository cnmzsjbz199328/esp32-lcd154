#pragma once
#include <Arduino.h>

/* 录音链路：ES7210 四通道 ADC，当前只启用 MIC1+MIC2（标准 I2S 立体声）。
 *
 * ⚠️ 硬约束：ES7210 与 ES8311 共用 MCLK/BCLK/LRCK（IO8/9/10，见 bsp_pins.h），
 * 两者必须跑在**同一个 I2S 端口的全双工模式**，不能各占一个端口。
 * 因此 bsp_mic_init() 必须在 bsp_audio_init() 之后调用 —— I2S 的安装由后者负责，
 * 本模块只配置 ES7210 寄存器并从已装好的端口读数据。
 *
 * ES7210 选到 3 路及以上会自动切 TDM，届时 I2S 侧也要改成 TDM 时隙配置。 */

bool     bsp_mic_init(uint8_t gain_db = 24);
bool     bsp_mic_ready(void);
size_t   bsp_mic_read(int16_t* out, size_t max_samples, uint32_t timeout_ms = 100);
/* One bounded 20 ms 16 kHz mono frame for Worker Voice/VAD. */
bool     bsp_mic_read_frame_20ms(int16_t* out, uint32_t timeout_ms = 100);
uint16_t bsp_mic_peak_level(void);
