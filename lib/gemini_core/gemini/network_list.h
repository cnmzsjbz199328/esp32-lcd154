/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/network_list.h.
 */
#pragma once
#include <cstddef>

namespace gemini {

/// What a WiFi scan has found: each name once, the strongest first.
class NetworkList {
public:
    static constexpr int kMax = 32;

    /// Several access points can share a name; the strongest counts. Hidden
    /// networks have none and are left out.
    void add(const char* name, int dbm);
    int count() const
    {
        return _count;
    }
    /// "「Home」-47 dBm, 「Cafe」-70 dBm": as many as fit completely.
    void write(char* out, std::size_t size) const;

private:
    struct Entry {
        char name[33];
        int dbm;
    };
    Entry _entries[kMax];
    int _count = 0;
};

}  // namespace gemini
