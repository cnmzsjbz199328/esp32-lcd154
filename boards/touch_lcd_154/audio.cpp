#include "audio.h"
#include <Wire.h>
#include <math.h>
#include <string.h>
#include <atomic>
#include "driver/i2s.h"
#include "es8311.h"
#include "es8311_reg.h"
#include "es8311_volume.h"
#include "bsp_pins.h"

/* 与 0.85 板同一套实现（同款 ES8311 + NS4150B，引脚号也完全一致）。
 * **但本板一项都没实测过** —— 引脚全是 [DOC]，只来自官方 wiki 引脚表。
 * 两块板引脚重合是 SOURCES.md §5 记的那种「疑似共用同一套布局」，
 * 是巧合还是设计复用未经证实，不要拿 0.85 的实测结果当本板的证据。
 *
 * 代码与 boards/lcd_085/audio.cpp 高度重复。没有抽到 lib/bsp_core/ 是因为
 * 那一层禁止出现 BSP_PIN_（tools/check_layering.py 规则 2），板级胶水只能留在板内。
 * 等两块板都实机验证过，再考虑做成「引脚由板级传入」的共享模块。 */

static const i2s_port_t I2S_PORT = I2S_NUM_0;
static const int MCLK_MULTIPLE   = 256;

static es8311_handle_t s_es    = nullptr;
static uint32_t        s_rate  = 0;
static bool            s_ready = false;
/* The percent last asked for (0..100). The codec register cannot hold it
 * exactly, see bsp_audio_get_volume(). */
static std::atomic<int> s_volume_pct{75};
static const uint8_t   ES8311_REG_DAC_VOLUME = ES8311_DAC_REG32;

/* 芯片 ID 寄存器（0xFD/0xFE）的原始读数。
 * v0.11.0 起**既读也判**：ES8311 数据手册已入档（SOURCES.md §1），
 * REGISTER 0XFD 的 CHIP_ID1 = 0x83、0XFE 的 CHIP_ID2 = 0x11 是手册印出来的
 * 期望值，不是记忆里的数字 —— 这个区别正是 v0.9.0 当初只敢打印不敢判的原因。
 * 期望值定义在 bsp_pins.h（BSP_ES8311_CHIP_ID1/2），带 [REF] 与手册出处。 */
static uint8_t s_chip_id[2] = { 0, 0 };

static void read_chip_id(void)
{
    for (int i = 0; i < 2; i++) {
        Wire.beginTransmission(BSP_ES8311_ADDR);
        Wire.write(0xFD + i);
        if (Wire.endTransmission(false) != 0) return;
        if (Wire.requestFrom((int)BSP_ES8311_ADDR, 1) != 1) return;
        s_chip_id[i] = Wire.read();
    }
}

void bsp_audio_chip_id(uint8_t* id1, uint8_t* id2)
{
    *id1 = s_chip_id[0];
    *id2 = s_chip_id[1];
}

static bool codec_read_reg(uint8_t reg, uint8_t* value)
{
    Wire.beginTransmission(BSP_ES8311_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom((int)BSP_ES8311_ADDR, 1) != 1) return false;
    *value = Wire.read();
    return true;
}

/* Writes REGISTER 0X32 directly rather than through es8311_voice_volume_set():
 * that one maps 0..100 onto the whole register, up to +32 dB of digital gain,
 * and is what made loud programme clip. See es8311_volume.h. */
static bool codec_apply_volume(int percent)
{
    const uint8_t reg = es8311_volume::reg_for_percent(percent);
    Wire.beginTransmission(BSP_ES8311_ADDR);
    Wire.write(ES8311_REG_DAC_VOLUME);
    Wire.write(reg);
    const bool ok = Wire.endTransmission(true) == 0;
    const int half_db = es8311_volume::kRegZeroDb - reg;  // >= 0: never above 0 dB
    Serial.printf("[audio] volume %d%% -> DAC 0x%02X (%s%d.%d dB)%s\n", percent, reg,
                  half_db ? "-" : "", half_db / 2, (half_db % 2) * 5,
                  ok ? "" : " write failed");
    return ok;
}

static bool codec_init(uint32_t sample_rate, int volume)
{
    Wire.begin(BSP_PIN_I2C_SDA, BSP_PIN_I2C_SCL, BSP_I2C_FREQ);

    Wire.beginTransmission(BSP_ES8311_ADDR);
    if (Wire.endTransmission() != 0) {
        Serial.printf("[audio] ES8311 @0x%02X 无应答\n", BSP_ES8311_ADDR);
        return false;
    }

    read_chip_id();

    s_es = es8311_create(I2C_NUM_0, BSP_ES8311_ADDR);
    if (!s_es) {
        Serial.println("[audio] es8311_create 失败");
        return false;
    }

    es8311_clock_config_t clk = {};
    clk.mclk_inverted      = false;
    clk.sclk_inverted      = false;
    clk.mclk_from_mclk_pin = true;
    clk.mclk_frequency     = sample_rate * MCLK_MULTIPLE;
    clk.sample_frequency   = sample_rate;

    if (es8311_init(s_es, &clk, ES8311_RESOLUTION_16, ES8311_RESOLUTION_16) != ESP_OK) {
        Serial.println("[audio] es8311_init 失败");
        return false;
    }
    es8311_sample_frequency_config(s_es, sample_rate * MCLK_MULTIPLE, sample_rate);
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    s_volume_pct.store(volume, std::memory_order_relaxed);
    codec_apply_volume(volume);
    es8311_microphone_config(s_es, false);
    return true;
}

static bool i2s_init(uint32_t sample_rate)
{
    /* 全双工 TX|RX：ES8311 与 ES7210 共用 MCLK/BCLK/LRCK，见 mic.h 顶部。 */
    i2s_config_t cfg = {};
    cfg.mode                 = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX);
    cfg.sample_rate          = sample_rate;
    cfg.bits_per_sample      = I2S_BITS_PER_SAMPLE_16BIT;
    cfg.channel_format       = I2S_CHANNEL_FMT_RIGHT_LEFT;
    cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    cfg.intr_alloc_flags     = ESP_INTR_FLAG_LEVEL1;
    cfg.dma_buf_count        = 8;
    cfg.dma_buf_len          = 256;
    cfg.use_apll             = false;
    cfg.tx_desc_auto_clear   = true;
    cfg.fixed_mclk           = sample_rate * MCLK_MULTIPLE;
    cfg.mclk_multiple        = I2S_MCLK_MULTIPLE_256;

    if (i2s_driver_install(I2S_PORT, &cfg, 0, nullptr) != ESP_OK) {
        Serial.println("[audio] i2s_driver_install 失败");
        return false;
    }

    i2s_pin_config_t pins = {};
    pins.mck_io_num   = BSP_PIN_I2S_MCLK;
    pins.bck_io_num   = BSP_PIN_I2S_BCLK;
    pins.ws_io_num    = BSP_PIN_I2S_LRCK;
    pins.data_out_num = BSP_PIN_I2S_DOUT;
    pins.data_in_num  = BSP_PIN_I2S_DIN;

    if (i2s_set_pin(I2S_PORT, &pins) != ESP_OK) {
        Serial.println("[audio] i2s_set_pin 失败");
        i2s_driver_uninstall(I2S_PORT);
        return false;
    }
    i2s_zero_dma_buffer(I2S_PORT);
    return true;
}

bool bsp_audio_init(uint32_t sample_rate, int volume)
{
    if (s_ready) return true;

    pinMode(BSP_PIN_PA_CTRL, OUTPUT);
    digitalWrite(BSP_PIN_PA_CTRL, LOW);

    if (!codec_init(sample_rate, volume)) return false;
    if (!i2s_init(sample_rate))           return false;

    s_rate  = sample_rate;
    s_ready = true;
    Serial.printf("[audio] ready: %lu Hz, vol=%d\n", (unsigned long)sample_rate, volume);
    return true;
}

/* ⚠️ 地雷：i2s_driver_uninstall() 在别的任务占着 core 0 时会卡在 spinlock 里出不来，
 * 中断看门狗复位，Saved PC 落在 xPortEnterCriticalTimeout。
 * 隔壁 esp32-system-embedded 项目在 0.85 板实机撞过：单任务下侥幸能跑，
 * 一接上网络电台（RadioTask/WiFi 都在 core 0）必然死机。
 *
 * 当前固件是单任务的，所以没炸 —— **没炸不等于安全**。
 * 尤其是「换采样率」不要用 deinit + init 这条路，正确做法是 i2s_set_clk()
 * 只重算时钟、不拆驱动（i2s_config_t 里设了 mclk_multiple，IDF 会据此重算 MCLK）。 */
void bsp_audio_deinit(void)
{
    if (!s_ready) return;
    bsp_audio_amp(false);
    i2s_driver_uninstall(I2S_PORT);
    if (s_es) { es8311_delete(s_es); s_es = nullptr; }
    s_ready = false;
}

void bsp_audio_set_volume(int volume)
{
    if (volume < 0) volume = 0;
    if (volume > 100) volume = 100;
    s_volume_pct.store(volume, std::memory_order_relaxed);
    if (s_es) codec_apply_volume(volume);
}

bool bsp_audio_get_volume(int* volume)
{
    if (!s_es || !volume) return false;
    uint8_t reg = 0;
    if (!codec_read_reg(ES8311_REG_DAC_VOLUME, &reg)) return false;
    // Several percents share a register value, so the percent last set is the
    // answer whenever the codec really holds what it maps to; that keeps
    // Gemini's write-then-read-back check exact.
    const int pct = s_volume_pct.load(std::memory_order_relaxed);
    *volume = reg == es8311_volume::reg_for_percent(pct)
                  ? pct
                  : es8311_volume::percent_for_reg(reg);
    return true;
}

void bsp_audio_amp(bool on)
{
    digitalWrite(BSP_PIN_PA_CTRL, on ? HIGH : LOW);
}

bool bsp_audio_ready(void)
{
    return s_ready;
}

uint32_t bsp_audio_sample_rate(void)
{
    return s_rate;
}

bool bsp_audio_set_sample_rate(uint32_t sample_rate)
{
    if (!s_ready || !s_es || sample_rate == 0 || sample_rate > 96000) return false;
    if (sample_rate == s_rate) return true;
    const uint32_t old_rate = s_rate;
    if (i2s_set_clk(I2S_PORT, sample_rate, I2S_BITS_PER_SAMPLE_16BIT,
                    I2S_CHANNEL_STEREO) != ESP_OK) {
        Serial.printf("[audio] i2s_set_clk failed for %lu Hz\n",
                      static_cast<unsigned long>(sample_rate));
        return false;
    }
    if (es8311_sample_frequency_config(s_es, sample_rate * MCLK_MULTIPLE,
                                       sample_rate) != ESP_OK) {
        Serial.printf("[audio] ES8311 sample-rate update failed for %lu Hz\n",
                      static_cast<unsigned long>(sample_rate));
        const bool codec_restored =
            es8311_sample_frequency_config(s_es, old_rate * MCLK_MULTIPLE,
                                           old_rate) == ESP_OK;
        const bool i2s_restored =
            i2s_set_clk(I2S_PORT, old_rate, I2S_BITS_PER_SAMPLE_16BIT,
                        I2S_CHANNEL_STEREO) == ESP_OK;
        if (!codec_restored || !i2s_restored) {
            Serial.printf("[audio] sample-rate rollback failed (codec=%d i2s=%d)\n",
                          codec_restored ? 1 : 0, i2s_restored ? 1 : 0);
        }
        return false;
    }
    s_rate = sample_rate;
    Serial.printf("[audio] sample rate: %lu Hz\n",
                  static_cast<unsigned long>(sample_rate));
    return true;
}

size_t bsp_audio_write_mono(const int16_t* samples, size_t count)
{
    if (!s_ready) return 0;

    static int16_t stereo[256 * 2];
    size_t done = 0;

    while (done < count) {
        size_t n = count - done;
        if (n > 256) n = 256;

        for (size_t i = 0; i < n; i++) {
            stereo[i * 2]     = samples[done + i];
            stereo[i * 2 + 1] = samples[done + i];
        }

        size_t written = 0;
        i2s_write(I2S_PORT, stereo, n * 2 * sizeof(int16_t), &written, portMAX_DELAY);
        done += n;
    }
    return done;
}

size_t bsp_audio_write_stereo(const int16_t* interleaved, size_t frame_count)
{
    if (!s_ready || !interleaved || frame_count == 0) return 0;

    size_t written_bytes = 0;
    const size_t requested_bytes = frame_count * 2 * sizeof(int16_t);
    if (i2s_write(I2S_PORT, interleaved, requested_bytes, &written_bytes,
                  portMAX_DELAY) != ESP_OK) {
        return 0;
    }
    return written_bytes / (2 * sizeof(int16_t));
}

size_t bsp_audio_try_write_mono(const int16_t* samples, size_t count)
{
    if (!s_ready || !samples || count == 0) return 0;
    if (count > 128) count = 128;

    static int16_t stereo[128 * 2];
    for (size_t i = 0; i < count; ++i) {
        stereo[i * 2] = samples[i];
        stereo[i * 2 + 1] = samples[i];
    }

    size_t written_bytes = 0;
    const esp_err_t result = i2s_write(I2S_PORT, stereo, count * 2 * sizeof(int16_t),
                                       &written_bytes, 0);
    if (result != ESP_OK && written_bytes == 0) {
        return 0;
    }
    return written_bytes / (2 * sizeof(int16_t));
}

void bsp_audio_tone(uint32_t freq_hz, uint32_t duration_ms, uint8_t amplitude_pct)
{
    if (!s_ready) return;

    if (amplitude_pct > 100) amplitude_pct = 100;
    const int16_t amp = (int16_t)(32767.0f * amplitude_pct / 100.0f);
    const size_t  total = (size_t)((uint64_t)s_rate * duration_ms / 1000);

    bsp_audio_amp(true);

    static int16_t buf[256];
    float phase = 0.0f;
    const float step = 2.0f * PI * freq_hz / s_rate;

    for (size_t done = 0; done < total; ) {
        size_t n = total - done;
        if (n > 256) n = 256;

        for (size_t i = 0; i < n; i++) {
            buf[i] = (int16_t)(amp * sinf(phase));
            phase += step;
            if (phase > 2.0f * PI) phase -= 2.0f * PI;
        }
        bsp_audio_write_mono(buf, n);
        done += n;
    }

    /* 收尾冲零：不清 DMA 的话最后一段波形会被反复播出，听起来是「嗡」的尾音 */
    memset(buf, 0, sizeof(buf));
    bsp_audio_write_mono(buf, 256);
    bsp_audio_amp(false);
}

void bsp_audio_beep_startup(void)
{
    bsp_audio_tone(523, 120);
    bsp_audio_tone(659, 120);
    bsp_audio_tone(784, 200);
}
