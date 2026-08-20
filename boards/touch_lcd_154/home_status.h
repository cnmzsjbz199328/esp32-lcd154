#pragma once

#include <stdint.h>

#include "core/network_state.h"
#include "core/time_manager.h"
#include "core/weather_data.h"

void home_status_begin();
void home_status_step();

const core::TimeManager& home_status_time();
const core::WeatherData& home_status_weather();
core::LinkState home_status_link_state();
uint8_t home_status_signal_bars();
