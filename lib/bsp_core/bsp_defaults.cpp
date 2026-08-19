#include <Arduino.h>
#include "bsp.h"

extern "C" {

void __attribute__((weak)) bsp_audio_set_volume(uint8_t volume)
{
    (void)volume;
}

void __attribute__((weak)) bsp_display_set_brightness(uint8_t brightness)
{
    (void)brightness;
}

}  // extern "C"
