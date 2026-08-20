#pragma once

#include <stdint.h>

// Board-level lifecycle for the Starship vertical scroller (plan section 7).
// Mirrors racer_app.h's shape exactly: this file owns the fixed-tick
// accumulator, local/remote input fusion, NVS rankings and event->log/audio
// bridging over lib/starship_core's platform-agnostic StarshipGame. Never
// shares state, rankings or audio queues with racer_app.

void starship_app_begin(uint32_t now_ms);
void starship_app_step(uint32_t now_ms);
void starship_app_end(void);

void starship_app_handle_key(const char* key, const char* event);
void starship_app_handle_touch(uint16_t x, uint16_t y, bool pressed);
void starship_app_handle_remote_imu(uint32_t seq,
                                    int16_t ax_mg, int16_t ay_mg, int16_t az_mg,
                                    int16_t gx_dps, int16_t gy_dps, int16_t gz_dps,
                                    uint32_t received_ms);
void starship_app_handle_remote_disconnect(void);

bool starship_app_exit_requested(void);
const char* starship_app_state_name(void);
