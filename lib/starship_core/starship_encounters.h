#pragma once

#include <stddef.h>

#include "starship_types.h"

namespace starship {

// Fixed, deterministic spawn table: same every run regardless of RNG seed
// (only skill selection uses the seeded RNG). Built once at construction
// from constants -- no randomness, no file/asset loading.
class StarshipEncounterTable {
public:
    StarshipEncounterTable();

    size_t count() const { return _count; }
    const EncounterEvent& at(size_t index) const { return _events[index]; }

private:
    EncounterEvent _events[kMaxEncounterEvents];
    size_t _count;

    void build();
};

}  // namespace starship
