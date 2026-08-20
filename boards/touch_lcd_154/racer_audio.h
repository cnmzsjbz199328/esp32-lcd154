#pragma once

#include <stdint.h>

enum class RacerAudioEvent : uint8_t {
    Start = 0,
    Collision,
    Overtake,
    Lap,
    Finish,
};

/* Board-level, fixed-memory audio service for Racer. The service assumes the
 * system audio/I2S path has already been initialized by main.cpp. */
void racer_audio_begin(void);
void racer_audio_event(RacerAudioEvent event);
void racer_audio_step(bool racing, float speed);
void racer_audio_end(void);
