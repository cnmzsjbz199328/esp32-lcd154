/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/network_list.cpp.
 */
#include "network_list.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gemini {

void NetworkList::add(const char* name, int dbm)
{
    if (!name[0]) return;
    Entry* const end = _entries + _count;
    Entry* old       = std::find_if(_entries, end, [name](const Entry& e) { return std::strcmp(e.name, name) == 0; });
    if (old != end) {
        if (old->dbm >= dbm) return;
    } else if (_count < kMax) {
        ++_count;
    } else if (--old; old->dbm >= dbm) {  // full, and weaker than the last one
        return;
    }
    while (old > _entries && old[-1].dbm < dbm) {
        *old = old[-1];
        --old;
    }
    std::snprintf(old->name, sizeof(old->name), "%s", name);
    old->dbm = dbm;
}

void NetworkList::write(char* out, std::size_t size) const
{
    std::size_t used = 0;
    out[0]           = '\0';
    for (int i = 0; i < _count; ++i) {
        const int length = std::snprintf(out + used, size - used, "%s「%s」%d dBm", used ? ", " : "", _entries[i].name,
                                         _entries[i].dbm);
        if (length < 0 || used + static_cast<std::size_t>(length) >= size) {
            out[used] = '\0';
            return;
        }
        used += static_cast<std::size_t>(length);
    }
}

}  // namespace gemini
