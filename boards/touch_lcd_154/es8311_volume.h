#pragma once

#include <stdint.h>

/* User volume (0..100 %) to the ES8311 DAC volume register, REGISTER 0X32.
 *
 * The register is 0.5 dB per step: 0x00 = -95.5 dB, 0xBF = 0 dB, 0xFF = +32 dB
 * (ES8311 datasheet rev 10.0, p.25, SOURCES.md #14). The vendored driver's
 * es8311_voice_volume_set() spreads 0..100 over the whole 0x00..0xFF, so every
 * setting above 75 was digital gain: +6 dB at 80, +19 dB at 90, +32 dB at 100.
 * Radio and music are mastered close to full scale, so that gain clipped them
 * inside the DAC. That is the harsh distortion heard at high volume.
 *
 * Here 100 % is 0 dB and nothing goes above it. 1..100 % is linear in dB over
 * the kRangeHalfDb/2 dB below 0 dB, and 0 % is the register's floor (-95.5 dB).
 *
 * Plain C++11 with no Arduino headers, so the native tests can include it. */
namespace es8311_volume {

static const uint8_t kRegZeroDb   = 0xBF;  // 0 dB, the ceiling
static const int     kRangeHalfDb = 80;    // 1 % sits 40 dB below the ceiling

/* Register value for a volume percent; out-of-range input is clamped. */
inline uint8_t reg_for_percent(int percent)
{
    if (percent <= 0) return 0x00;
    if (percent >= 100) return kRegZeroDb;
    // Steps below 0 dB, rounded to nearest: (100 - p) * 80 / 99.
    const int below = (2 * (100 - percent) * kRangeHalfDb + 99) / 198;
    return static_cast<uint8_t>(kRegZeroDb - below);
}

/* Best-effort inverse, for a register this module did not write itself.
 * Anything at or above 0 dB reads as 100. */
inline int percent_for_reg(uint8_t reg)
{
    if (reg == 0x00) return 0;
    if (reg >= kRegZeroDb) return 100;
    const int below = kRegZeroDb - reg;
    if (below >= kRangeHalfDb) return 1;
    return 100 - (below * 99 + kRangeHalfDb / 2) / kRangeHalfDb;
}

}  // namespace es8311_volume
