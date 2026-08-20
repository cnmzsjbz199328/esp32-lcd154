#ifndef CORE_WEATHER_DATA_H
#define CORE_WEATHER_DATA_H

#include <cstdint>
#include "core/music_track.h"

namespace core {

// Filled from the worker's GET /api/weather (see server/src/index.js), whose field
// names and value sets match this struct one-for-one — `condition` and
// `airQuality` are already narrowed server-side to the tokens listed below.
//
// `synced` is what tells whether data has been fetched from network.
// Fixed capacity char arrays avoid dynamic memory allocation on render loop.
struct WeatherData {
    bool synced{false};
    char city[24]{"--"};
    char condition[12]{"SUNNY"}; // SUNNY, CLOUDY, RAIN, SNOW
    int8_t tempC{0};
    uint8_t humidity{0};
    uint16_t pm25{0};
    char airQuality[12]{"EXCELLENT"}; // EXCELLENT, GOOD, MODERATE, POOR, HAZARDOUS
    uint32_t fetchedAtEpoch{0};
};

} // namespace core

#endif // CORE_WEATHER_DATA_H
