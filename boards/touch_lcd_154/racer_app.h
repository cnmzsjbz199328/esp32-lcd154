#pragma once

#include <stdint.h>

void racer_app_begin(uint32_t now_ms);
void racer_app_step(uint32_t now_ms);
void racer_app_end(void);

void racer_app_handle_key(const char* key, const char* event);
void racer_app_handle_touch(uint16_t x, uint16_t y, bool pressed);
void racer_app_handle_remote_imu(uint32_t seq,
                                 int16_t ax_mg, int16_t ay_mg, int16_t az_mg,
                                 int16_t gx_dps, int16_t gy_dps, int16_t gz_dps,
                                 uint32_t received_ms);
void racer_app_handle_remote_disconnect(void);

bool racer_app_exit_requested(void);
const char* racer_app_state_name(void);
