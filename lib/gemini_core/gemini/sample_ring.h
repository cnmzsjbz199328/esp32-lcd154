/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c core/sample_ring.h.
 * This board has PSRAM, so samples are kept as PCM16 instead of mu-law; the
 * epoch rules that isolate a cancelled turn are unchanged.
 */
#pragma once
#include <cstddef>
#include <cstdint>
#include <mutex>

// Everything under lib/gemini_core is plain C++17 with no Arduino or
// ESP-IDF dependency, so it is compiled and tested on the PC too (tests/gemini).
namespace gemini {

/**
 * @brief Bounded sample FIFO shared by the microphone and speaker paths.
 *
 * Every user holds an epoch; restart() empties the ring and starts a new epoch,
 * so audio from a cancelled turn can neither be read nor written afterwards,
 * no matter which task is still holding it.
 */
class SampleRing {
public:
    static constexpr int kStale = -1;

    void attach(int16_t* storage, std::size_t capacity);

    /// Drops all content and returns the new epoch (never 0).
    uint32_t restart();
    bool isCurrent(uint32_t epoch) const;

    /// Returns the number of samples accepted (0 when full), or kStale.
    int write(uint32_t epoch, const int16_t* samples, std::size_t count);
    /// Returns the number of samples read (0 when empty), or kStale.
    int read(uint32_t epoch, int16_t* samples, std::size_t count);

    std::size_t size() const;
    std::size_t capacity() const
    {
        return _capacity;
    }
    /// Highest fill level seen since attach(), for diagnostics.
    std::size_t peak() const;

private:
    mutable std::mutex _mutex;
    int16_t* _storage     = nullptr;
    std::size_t _capacity = 0;
    std::size_t _head     = 0;
    std::size_t _size     = 0;
    std::size_t _peak     = 0;
    uint32_t _epoch       = 1;
};

}  // namespace gemini
