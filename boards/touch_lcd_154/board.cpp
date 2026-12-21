#include <Arduino.h>
#include <math.h>
#include "bsp.h"
#include "bsp_pins.h"
#include "audio.h"

void bsp_board_init(void)
{
    pinMode(BSP_PIN_BAT_EN, OUTPUT);
    digitalWrite(BSP_PIN_BAT_EN, HIGH);

    pinMode(BSP_PIN_LCD_BL, OUTPUT);
    digitalWrite(BSP_PIN_LCD_BL, LOW);

    pinMode(BSP_PIN_BTN_BOOT, INPUT_PULLUP);
    pinMode(BSP_PIN_BTN_KEY,  INPUT_PULLUP);
    pinMode(BSP_PIN_BTN_PWR,  INPUT_PULLUP);

    pinMode(BSP_PIN_CHARGE_STAT, INPUT_PULLUP);
}

void bsp_power_off(void)
{
    digitalWrite(BSP_PIN_BAT_EN, LOW);
}

void bsp_backlight(bool on)
{
    digitalWrite(BSP_PIN_LCD_BL, on ? HIGH : LOW);
}

static bool s_brightness_set = false;

extern "C" {

void bsp_display_set_brightness(uint8_t brightness)
{
    static bool ledc_inited = false;
    if (!ledc_inited) {
        if (ledcSetup(0, 5000, 8) == 0) return;
        ledcAttachPin(BSP_PIN_LCD_BL, 0);
        ledc_inited = true;
    }
    if (brightness > 100) brightness = 100;
    uint32_t duty = (uint32_t)brightness * 255 / 100;
    ledcWrite(0, duty);
    // IDF 4.4 ledc_get_duty() reports the current PWM cycle. The new duty
    // latches on the next cycle (200 us at 5 kHz), so immediate tool readback
    // otherwise compares the target with the previous brightness. Arduino
    // also maps 255 to 256 for fully on. Keep real readback, bounded to 1 ms.
    const uint32_t expected = duty == 255 ? 256 : duty;
    const uint32_t started = micros();
    while (ledcRead(0) != expected && (uint32_t)(micros() - started) < 1000) {
        delayMicroseconds(20);
    }
    s_brightness_set = true;
    Serial.printf("[backlight] target %u duty %u read %u\n",
                  (unsigned)brightness, (unsigned)expected, (unsigned)ledcRead(0));
}

int bsp_display_get_brightness(void)
{
    // Read back from the LEDC duty register; the inverse of the mapping above
    // gives the same percent for every value 0..100.
    if (!s_brightness_set) return -1;
    const uint32_t duty = ledcRead(0);
    return (int)((duty * 100 + 127) / 255);
}

void bsp_audio_set_volume(uint8_t volume)
{
    ::bsp_audio_set_volume(static_cast<int>(volume));
}

}  // extern "C"

bool bsp_button_pressed(bsp_btn_t b)
{
    switch (b) {
        case BSP_BTN_BOOT: return digitalRead(BSP_PIN_BTN_BOOT) == LOW;
        case BSP_BTN_A:    return digitalRead(BSP_PIN_BTN_KEY) == LOW;
        case BSP_BTN_PWR:  return digitalRead(BSP_PIN_BTN_PWR) == LOW;
        default:           return false;
    }
}

const char* bsp_button_name(bsp_btn_t b)
{
    switch (b) {
        case BSP_BTN_BOOT: return "BOOT";
        case BSP_BTN_A:    return "KEY";
        case BSP_BTN_PWR:  return "PWR";
        default:           return NULL;
    }
}

void bsp_led_selftest_sweep(void) {}
void bsp_led_rainbow_step(void) {}
void bsp_led_clear(void) {}

uint32_t bsp_battery_adc_mv(void)
{
    analogSetPinAttenuation(BSP_PIN_BAT_ADC, ADC_11db);
    uint32_t sum = 0;
    for (int i = 0; i < 16; i++) sum += analogReadMilliVolts(BSP_PIN_BAT_ADC);
    return sum / 16;
}

uint32_t bsp_battery_mv(void)
{
    return (uint32_t)(bsp_battery_adc_mv() * BSP_BAT_ADC_RATIO);
}

int bsp_battery_level(void)
{
    static float last_v     = 0.0f;
    static int   last_level = 0;

    const float v = bsp_battery_mv() / 1000.0f;

    if (fabsf(v - last_v) < 0.1f) return last_level;
    last_v = v;

    if      (v < 3.52f) last_level = 1;
    else if (v < 3.64f) last_level = 20;
    else if (v < 3.76f) last_level = 40;
    else if (v < 3.88f) last_level = 60;
    else if (v < 4.00f) last_level = 80;
    else                last_level = 100;

    return last_level;
}

bool bsp_charge_raw(void) { return digitalRead(BSP_PIN_CHARGE_STAT) == LOW; }

const char* bsp_version_string(void)
{
    return BSP_VERSION_STRING;
}
