#pragma once
#include <Arduino.h>
#include "bsp_pins.h"

/* 放音链路：ES8311 编解码器 + NS4150B 功放（PA_CTRL=IO7）。
 *
 * ⚠️ 本板的 I2S 六个引脚全部是 [DOC]（只来自官方 wiki 引脚表，一项未实测）。
 * 这套接口能编过、能跑，不代表引脚是对的 —— 判据是能不能听见声音。
 * 验证方法见 docs/hardware_config.md「实机验证怎么做」第 7 项。
 *
 * I2S 端口由本模块独占安装（全双工 TX|RX），录音端 mic.h 复用同一个端口，
 * 原因见 mic.h 顶部注释。 */

bool   bsp_audio_init(uint32_t sample_rate = 16000, int volume = 75);
/* ⚠️ 有并发任务时不要调 —— i2s_driver_uninstall() 会卡死在 spinlock，
 * 详见 audio.cpp 里这个函数上方的注释。换采样率更不要用 deinit+init。 */
void   bsp_audio_deinit(void);
/* 0..100 %, where 100 % is the DAC at 0 dB and never above it (es8311_volume.h).
 * It used to reach +32 dB of digital gain above 75 %, which clipped loud audio. */
void   bsp_audio_set_volume(int volume);
/* Reads the volume back from the ES8311 register: the percent last set when the
 * register holds what it maps to, otherwise the nearest percent for the register.
 * False if the codec is not there or the I2C read failed. Used where a change
 * must be confirmed, e.g. Gemini tools. */
bool   bsp_audio_get_volume(int* volume);
void   bsp_audio_amp(bool on);
size_t bsp_audio_write_mono(const int16_t* samples, size_t count);
/* Blocking interleaved-stereo write for worker tasks. `frame_count` counts
 * L/R frame pairs, not individual int16_t samples. */
size_t bsp_audio_write_stereo(const int16_t* interleaved, size_t frame_count);
/* Bounded, zero-wait write for realtime producers. It accepts at most 128
 * mono samples and returns the number actually copied into I2S DMA. */
size_t bsp_audio_try_write_mono(const int16_t* samples, size_t count);
void   bsp_audio_tone(uint32_t freq_hz, uint32_t duration_ms, uint8_t amplitude_pct = 40);
void   bsp_audio_beep_startup(void);
bool   bsp_audio_ready(void);
uint32_t bsp_audio_sample_rate(void);
/* Changes the I2S clock in place. Do not deinit/reinit while worker tasks run. */
bool   bsp_audio_set_sample_rate(uint32_t sample_rate);

/* ES8311 芯片 ID 寄存器 0xFD/0xFE 的**原始读数**，bsp_audio_init() 时抓一次。
 * 只读不判 —— 期望值在本仓库没有来源（无数据手册，见 docs/SOURCES.md §2），
 * 拿记忆里的数字判 PASS 就是 §4.7 那个错误的 [OK] 换个形式再犯。 */
void   bsp_audio_chip_id(uint8_t* id1, uint8_t* id2);
