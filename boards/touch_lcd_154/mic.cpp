#include <Arduino.h>
#include <Wire.h>
#include "driver/i2s.h"
#include "es7210.h"
#include "bsp_pins.h"
#include "audio.h"
#include "mic.h"

static const i2s_port_t I2S_PORT = I2S_NUM_0;
static ES7210 s_es7210(Wire, BSP_ES7210_ADDR);
static bool s_ready = false;

bool bsp_mic_init(uint8_t gain_db)
{
    if (s_ready) return true;

    if (!bsp_audio_ready()) {
        Serial.println("[mic] 必须先调用 bsp_audio_init()（I2S 全双工由它安装）");
        return false;
    }

    Wire.begin(BSP_PIN_I2C_SDA, BSP_PIN_I2C_SCL, BSP_I2C_FREQ);

    if (!s_es7210.init(gain_db)) {
        Serial.printf("[mic] ES7210 @0x%02X 初始化失败\n", BSP_ES7210_ADDR);
        return false;
    }

    s_ready = true;
    Serial.printf("[mic] ES7210 ready: MIC1+MIC2, gain=%ddB\n", (gain_db / 3) * 3);
    return true;
}

bool bsp_mic_ready(void)
{
    return s_ready;
}

size_t bsp_mic_read(int16_t* out, size_t max_samples, uint32_t timeout_ms)
{
    if (!s_ready) return 0;

    /* 硬件给的是立体声帧，这里只取左声道（MIC1）。ES7210 配的是 MIC1+MIC2，
     * 右声道是 MIC2，当前没有用它的场景（电平表只要一路）。 */
    static int16_t stereo[256 * 2];
    size_t got = 0;

    while (got < max_samples) {
        size_t want = max_samples - got;
        if (want > 256) want = 256;

        size_t bytes_read = 0;
        if (i2s_read(I2S_PORT, stereo, want * 2 * sizeof(int16_t),
                     &bytes_read, pdMS_TO_TICKS(timeout_ms)) != ESP_OK) break;
        if (bytes_read == 0) break;

        const size_t frames = bytes_read / (2 * sizeof(int16_t));
        for (size_t i = 0; i < frames; i++) {
            out[got + i] = stereo[i * 2];
        }
        got += frames;
        if (frames < want) break;
    }
    return got;
}

bool bsp_mic_read_frame_20ms(int16_t* out, uint32_t timeout_ms)
{
    if (!out || !bsp_audio_ready() || bsp_audio_sample_rate() != 16000) return false;
    // 16 kHz, mono, 16-bit, 20 ms. Refuse to read at another clock: 320
    // samples would otherwise silently become a shorter or longer time slice.
    return bsp_mic_read(out, 320, timeout_ms) == 320;
}

uint16_t bsp_mic_peak_level(void)
{
    if (!s_ready) return 0;

    static int16_t buf[256];
    const size_t n = bsp_mic_read(buf, 256, 100);

    int32_t peak = 0;
    for (size_t i = 0; i < n; i++) {
        int32_t v = buf[i] < 0 ? -(int32_t)buf[i] : buf[i];
        if (v > peak) peak = v;
    }
    return (uint16_t)(peak > 32767 ? 32767 : peak);
}
