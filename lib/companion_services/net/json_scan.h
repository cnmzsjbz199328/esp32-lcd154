#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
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
            if (out_len + 1 >= cap) return false;
            out[out_len++] = *at++;
        }
        if (at > end || *at != '\"') return false;
        out[out_len] = '\0';
        return true;
    }
    return false;
}

}  // namespace net
