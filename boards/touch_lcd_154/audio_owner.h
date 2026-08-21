#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include "core/audio_arbiter.h"

// Single audio-output arbiter (and the mutex guarding it) shared by every
// decode backend that can drive the one I2S output -- bsp_mp3.cpp (MP3/
// Radio) and bsp_aac.cpp (AAC/Music) both call through here instead of each
// keeping a local core::AudioArbiter. CLAUDE.md and
// docs/AAC_MP4_PHASE1B_IMPLEMENTATION_PLAN.md both call out that the
// arbiter is "a single audio-output ownership arbiter" by design; two
// independent instances would let two backends each believe they own the
// channel at once, which is exactly the kind of race the arbiter exists to
// prevent.
core::AudioArbiter& bsp_audio_owner_arbiter(void);
SemaphoreHandle_t bsp_audio_owner_mutex(void);
