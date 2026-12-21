/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/provisioning.h:
 * adds GCHK, which asks whether a stored key has a given SHA-256 without
 * the key ever being sent back.
 */
#pragma once
#include <cstddef>

namespace gemini {

/**
 * @brief Reads GKEY, GKEY2/GKEY3 (backups) and GMODEL length-prefixed lines,
 * and "GCHK:<slot 1..3>:<64 hex digits>" checks.
 *
 * The explicit length catches bytes lost on the serial line. Anything else on
 * the line is ignored.
 */
class ProvisionParser {
public:
    enum class Result { None, Key, BackupKey, BackupKey2, Model, Check, Invalid };

    ~ProvisionParser()
    {
        wipe();
    }
    Result feed(char c);
    /// Valid after Key, Model or Check (the hex digest), until the next feed() or wipe().
    const char* value() const
    {
        return _value;
    }
    /// After Check: 1 for the key, 2 and 3 for the backups.
    unsigned slot() const
    {
        return _slot;
    }
    void wipe();

private:
    char _line[160]    = {};
    std::size_t _size  = 0;
    bool _overflow     = false;
    const char* _value = "";
    unsigned _slot     = 0;

    Result parse();
};

/// Overwrites secrets in a way the compiler may not drop.
void wipeMemory(void* data, std::size_t size);

}  // namespace gemini
