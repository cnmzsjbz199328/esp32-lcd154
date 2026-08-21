#include "audio_owner.h"

namespace {

core::AudioArbiter s_arbiter;
SemaphoreHandle_t s_mutex = xSemaphoreCreateMutex();

}  // namespace

core::AudioArbiter& bsp_audio_owner_arbiter(void) { return s_arbiter; }
SemaphoreHandle_t bsp_audio_owner_mutex(void) { return s_mutex; }
