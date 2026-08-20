#include "starship_encounters.h"

namespace starship {

StarshipEncounterTable::StarshipEncounterTable() : _count(0)
{
    build();
}

void StarshipEncounterTable::build()
{
    _count = 0;
    // 3-5 formations per sector (plan section 4.4 minimum content bar).
    // Formula is a fixed deterministic pattern, not a lookup table loaded
    // from any external asset.
    static const uint8_t kFormationsPerSector[kSectorCount] = {3, 4, 5, 3, 4};

    for (uint8_t sector = 0; sector < kSectorCount; ++sector) {
        const uint8_t formations = kFormationsPerSector[sector];
        const float sector_start = kSectorLength * static_cast<float>(sector);
        for (uint8_t f = 0; f < formations && _count < kMaxEncounterEvents; ++f) {
            EncounterEvent event;
            const float fraction =
                static_cast<float>(f + 1) / static_cast<float>(formations + 1);
            event.trigger_distance = sector_start + kSectorLength * fraction;
            event.sector_index = sector;
            const uint8_t type_index = static_cast<uint8_t>((sector + f * 2) % kEnemyTypeCount);
            event.type = static_cast<EnemyType>(type_index);
            event.spawn_x = 40.0f + static_cast<float>((f * 37 + sector * 19) % 160);
            event.formation_size = static_cast<uint8_t>(2 + ((sector + f) % 3));
            _events[_count++] = event;
        }
    }
}

}  // namespace starship
