#pragma once

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#include "core/weather_data.h"

namespace companion {
namespace services {

namespace detail {

inline const char* json_value(const char* json, const char* key)
{
    if (!json || !key) return nullptr;
    char pattern[40];
    const int n = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(pattern)) return nullptr;

    const char* at = strstr(json, pattern);
    if (!at) return nullptr;
    at += n;
    while (*at == ' ' || *at == '\t' || *at == ':') ++at;
    return *at ? at : nullptr;
}

inline bool json_bool(const char* json, const char* key, bool& out)
{
    const char* at = json_value(json, key);
    if (!at) return false;
    if (strncmp(at, "true", 4) == 0) { out = true; return true; }
    if (strncmp(at, "false", 5) == 0) { out = false; return true; }
    return false;
}

inline bool json_int(const char* json, const char* key, int32_t& out)
{
    const char* at = json_value(json, key);
    if (!at || (*at != '-' && (*at < '0' || *at > '9'))) return false;
    char* end = nullptr;
    const long value = strtol(at, &end, 10);
    if (end == at) return false;
    out = static_cast<int32_t>(value);
    return true;
}

inline bool json_string(const char* json, const char* key, char* out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = '\0';
    const char* at = json_value(json, key);
    if (!at || *at != '\"') return false;
    ++at;
    size_t len = 0;
    while (*at && *at != '\"') {
        if (*at == '\\' && *(at + 1)) ++at;
        if (len + 1 >= cap) return false;
        out[len++] = *at++;
    }
    if (*at != '\"') return false;
    out[len] = '\0';
    return true;
}

}  // namespace detail

inline bool parse_weather_json(const char* json, core::WeatherData& out)
{
    bool success = false;
    if (!detail::json_bool(json, "success", success) || !success) return false;

    core::WeatherData parsed{};
    detail::json_string(json, "city", parsed.city, sizeof(parsed.city));
    detail::json_string(json, "condition", parsed.condition, sizeof(parsed.condition));

    int32_t value = 0;
    if (detail::json_int(json, "tempC", value)) parsed.tempC = static_cast<int8_t>(value);
    if (detail::json_int(json, "humidity", value)) parsed.humidity = static_cast<uint8_t>(value);
    if (detail::json_int(json, "pm25", value)) parsed.pm25 = static_cast<uint16_t>(value);
    detail::json_string(json, "airQuality", parsed.airQuality, sizeof(parsed.airQuality));

    parsed.synced = true;
    out = parsed;
    return true;
}

}  // namespace services
}  // namespace companion
