#pragma once

#include <stddef.h>
#include <stdint.h>

#include "starship_types.h"

namespace starship {

// Fixed-length blob layout (independent of Racer's RCR1 format):
//   header:  "SHP1" magic(4) + version(1) + count(1) + reserved(2)  = 8 bytes
//   entry:   score(4) + elapsed_ms(4) + deaths(2) + sectors_cleared(1)
//            + mode(1) + reserved(4)                                = 16 bytes
//   crc32:   over every byte above                                  = 4 bytes
// total = 8 + 10*16 + 4 = 172 bytes.
//
// This header only provides pure encode/decode + in-memory ranking logic.
// Wiring it into NVS (namespace "ecp_starship", key "star_rank_v1") is an
// app-layer (Agent C) concern; this module never touches Preferences/NVS.
constexpr size_t kRankingBlobSize = 172;

class StarshipRankings {
public:
    StarshipRankings();

    void clear();
    uint8_t size() const { return _count; }
    const StarshipRunResult& at(uint8_t index) const { return _entries[index]; }

    // deaths ascending, then score descending. elapsed_ms/sectors/mode never
    // participate. Returns true and a one-based rank only when the table
    // actually changed (i.e. this isn't a duplicate of an existing entry).
    bool insert(const StarshipRunResult& result, uint8_t& rank);

    size_t encode(uint8_t* dst, size_t capacity) const;
    bool decode(const uint8_t* data, size_t length);

private:
    StarshipRunResult _entries[kRankingEntryCount];
    uint8_t _count;

    static bool better(const StarshipRunResult& lhs, const StarshipRunResult& rhs);
    static bool equal(const StarshipRunResult& lhs, const StarshipRunResult& rhs);
};

uint32_t starship_crc32(const uint8_t* data, size_t length);

}  // namespace starship
