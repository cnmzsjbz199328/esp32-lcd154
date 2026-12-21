/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/utils/utf8.h.
 */
#pragma once
#include <cstddef>

namespace gemini {

/**
 * @brief Length in bytes of the character at `text`, or 0 if it is not valid
 * UTF-8. For text from outside: BLE input, names of networks, server text.
 *
 * @param left bytes there are, at least 1
 * @param open set if the text ends within what may be a valid character
 */
inline std::size_t validUtf8Length(const char* text, std::size_t left, bool* open = nullptr)
{
    const auto byte        = [text](std::size_t i) { return static_cast<unsigned char>(text[i]); };
    const unsigned lead    = byte(0);
    const std::size_t want = lead < 0x80                   ? 1
                             : lead >= 0xC2 && lead < 0xE0 ? 2
                             : lead >= 0xE0 && lead < 0xF0 ? 3
                             : lead >= 0xF0 && lead < 0xF5 ? 4
                                                           : 0;
    for (std::size_t i = 1; i < want; ++i) {
        if (i == left) {
            if (open) *open = true;
            return 0;
        }
        if ((byte(i) & 0xC0) != 0x80) return 0;
        // Too long for its value, half a surrogate pair, or beyond the last character.
        if (i == 1 && ((lead == 0xE0 && byte(1) < 0xA0) || (lead == 0xED && byte(1) > 0x9F) ||
                       (lead == 0xF0 && byte(1) < 0x90) || (lead == 0xF4 && byte(1) > 0x8F))) {
            return 0;
        }
    }
    return want;
}

}  // namespace gemini
