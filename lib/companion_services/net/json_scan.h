#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace net {

inline uint16_t mp3_frames_to_seconds(uint32_t frames, uint32_t sample_rate)
{
    return sample_rate == 0 ? 0 : static_cast<uint16_t>(
        static_cast<uint64_t>(frames) * 1152ULL / sample_rate);
}

// Bounded extraction for a known object range. It is intentionally small and
// allocation-free; the full music result scanner can be layered on top later.
inline bool extract_json_string_in(const char* begin, const char* end,
                                   const char* key, char* out, size_t cap)
{
    if (!begin || !end || end < begin || !key || !out || cap == 0) return false;
    out[0] = '\0';
    char pattern[40];
    const int n = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(pattern)) return false;
    for (const char* p = begin; p + n <= end + 1; ++p) {
        if (strncmp(p, pattern, n) != 0) continue;
        const char* at = p + n;
        while (at <= end && (*at == ' ' || *at == '\t' || *at == ':')) ++at;
        if (at > end || *at != '\"') return false;
        ++at;
        size_t out_len = 0;
        while (at <= end && *at != '\"') {
            if (*at == '\\' && at + 1 <= end) ++at;
            if (out_len + 1 >= cap) {
                out[cap - 1] = '\0';
                return false;
            }
            out[out_len++] = *at++;
        }
        if (at > end || *at != '\"') {
            out[out_len] = '\0';
            return false;
        }
        out[out_len] = '\0';
        return true;
    }
    return false;
}

inline const char* find_json_key_in(const char* begin, const char* end,
                                    const char* key)
{
    if (!begin || !end || end < begin || !key) return nullptr;
    char pattern[40];
    const int n = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(pattern)) return nullptr;
    for (const char* p = begin; p + n <= end + 1; ++p) {
        if (strncmp(p, pattern, n) != 0) continue;
        const char* at = p + n;
        while (at <= end && (*at == ' ' || *at == '\t' || *at == ':')) ++at;
        return at <= end ? at : nullptr;
    }
    return nullptr;
}

inline bool extract_json_int_in(const char* begin, const char* end,
                                const char* key, int32_t& out)
{
    const char* at = find_json_key_in(begin, end, key);
    if (!at || (*at != '-' && (*at < '0' || *at > '9'))) return false;
    char* parsed_end = nullptr;
    const long value = strtol(at, &parsed_end, 10);
    if (parsed_end == at || parsed_end > end + 1) return false;
    out = static_cast<int32_t>(value);
    return true;
}

inline bool find_json_object_bounds(const char* start, const char* limit,
                                    const char*& out_begin, const char*& out_end)
{
    if (!start || !limit || limit < start) return false;
    const char* begin = start;
    while (begin <= limit && *begin != '{') ++begin;
    if (begin > limit) return false;

    int depth = 0;
    bool quoted = false;
    bool escaped = false;
    for (const char* p = begin; p <= limit; ++p) {
        if (quoted) {
            if (escaped) escaped = false;
            else if (*p == '\\') escaped = true;
            else if (*p == '"') quoted = false;
            continue;
        }
        if (*p == '"') quoted = true;
        else if (*p == '{') ++depth;
        else if (*p == '}' && --depth == 0) {
            out_begin = begin;
            out_end = p;
            return true;
        }
    }
    return false;
}

inline bool find_json_array_element(const char* json, const char* key, size_t index,
                                    const char*& out_begin, const char*& out_end)
{
    if (!json || !key) return false;
    const char* document_end = json + strlen(json);
    const char* at = find_json_key_in(json, document_end, key);
    if (!at || *at != '[') return false;

    const char* array_end = nullptr;
    int depth = 0;
    bool quoted = false;
    bool escaped = false;
    for (const char* p = at; *p != '\0'; ++p) {
        if (quoted) {
            if (escaped) escaped = false;
            else if (*p == '\\') escaped = true;
            else if (*p == '"') quoted = false;
            continue;
        }
        if (*p == '"') quoted = true;
        else if (*p == '[') ++depth;
        else if (*p == ']' && --depth == 0) {
            array_end = p;
            break;
        }
    }
    if (!array_end) return false;

    const char* cursor = at + 1;
    for (size_t i = 0; i <= index; ++i) {
        const char* begin = nullptr;
        const char* end = nullptr;
        if (!find_json_object_bounds(cursor, array_end, begin, end)) return false;
        if (i == index) {
            out_begin = begin;
            out_end = end;
            return true;
        }
        cursor = end + 1;
    }
    return false;
}

}  // namespace net
