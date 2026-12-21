// Executes the production board.cpp against a PWM that latches only on the
// next 5 kHz cycle, as documented by this board's ESP-IDF ledc_get_duty().
#include <Arduino.h>
#include <cstdio>
#include <cstdlib>

extern "C" void bsp_display_set_brightness(uint8_t);
extern "C" int bsp_display_get_brightness();

namespace {
uint32_t now_us = 0;
uint32_t current_duty = 0;
uint32_t next_duty = 0;
uint32_t latch_at = 0;
bool stuck = false;
bool setup_fails = false;

void check(bool condition)
{
    if (!condition) {
        std::fprintf(stderr, "Backlight regression failed at time %u\n", (unsigned)now_us);
        std::exit(1);
    }
}
}

BacklightTestSerial Serial;
void pinMode(int, int) {}
void digitalWrite(int, int) {}
int digitalRead(int) { return HIGH; }
void analogSetPinAttenuation(int, int) {}
uint32_t analogReadMilliVolts(int) { return 1400; }
void delay(unsigned long ms) { now_us += ms * 1000; }
uint32_t micros() { return now_us; }
void delayMicroseconds(uint32_t us) { now_us += us; }
uint32_t ledcSetup(uint8_t, uint32_t frequency, uint8_t) { return setup_fails ? 0 : frequency; }
void ledcAttachPin(uint8_t, uint8_t) {}
void bsp_audio_set_volume(int) {}

void ledcWrite(uint8_t, uint32_t duty)
{
    next_duty = duty == 255 ? 256 : duty;
    latch_at = (now_us / 200 + 1) * 200;
}

uint32_t ledcRead(uint8_t)
{
    if (!stuck && now_us >= latch_at) current_duty = next_duty;
    return current_duty;
}

int main()
{
    check(bsp_display_get_brightness() == -1);
    setup_fails = true;
    bsp_display_set_brightness(100);
    check(bsp_display_get_brightness() == -1);
    setup_fails = false;

    // Every percentage, across every possible write phase within one cycle.
    for (unsigned phase = 0; phase < 200; ++phase) {
        now_us = ((now_us / 200) + 1) * 200 + phase;
        for (unsigned percent = 0; percent <= 100; ++percent) {
            const uint32_t before = now_us;
            bsp_display_set_brightness(static_cast<uint8_t>(percent));
            check(bsp_display_get_brightness() == static_cast<int>(percent));
            check(now_us - before <= 1000);
        }
    }
    check(current_duty == 256 && bsp_display_get_brightness() == 100);

    // A hardware write that never latches stays a real readback failure;
    // no cached target is allowed to turn it into a false success.
    stuck = true;
    const uint32_t before = now_us;
    bsp_display_set_brightness(50);
    check(bsp_display_get_brightness() == 100);
    check(now_us - before == 1000);
    std::puts("PASS: production backlight delayed-latch, full-on, setup failure and stuck-duty regression");
}
