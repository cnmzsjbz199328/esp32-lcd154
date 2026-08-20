#pragma once

#include <stddef.h>
#include <stdint.h>

#include "racer_types.h"

namespace racer {

constexpr size_t kRankingBlobSize = 172;

class RacerRankings {
public:
    RacerRankings();

    void clear();
    uint8_t size() const { return _count; }
    const RacerRunResult& at(uint8_t index) const { return _entries[index]; }

    // Returns true and a one-based rank only when the result changes Top 10.
    bool insert(const RacerRunResult& result, uint8_t& rank);
    size_t encode(uint8_t* dst, size_t capacity) const;
    bool decode(const uint8_t* data, size_t length);

private:
    RacerRunResult _entries[kRankingEntryCount];
    uint8_t _count;

    static bool better(const RacerRunResult& lhs, const RacerRunResult& rhs);
    static bool equal(const RacerRunResult& lhs, const RacerRunResult& rhs);
};

uint32_t racer_crc32(const uint8_t* data, size_t length);

}  // namespace racer
