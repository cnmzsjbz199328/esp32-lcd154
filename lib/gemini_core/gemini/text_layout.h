/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c core/text_layout.h:
 * the glyph widths are no longer fixed to efontCN_12 at 204x109. The board
 * measures its real font once and passes the widths in.
 */
#pragma once
#include <cstddef>
#include <cstring>
#include <string>

namespace gemini {

/// Pixel widths of a CJK bitmap font: half-width ASCII, full-width everything else.
struct GlyphWidths {
    int half = 7;
    int full = 14;
};

inline std::size_t utf8Length(const char* text)
{
    const auto lead        = static_cast<unsigned char>(*text);
    const std::size_t want = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    std::size_t length     = 1;
    while (length < want && (text[length] & 0xC0) == 0x80) ++length;
    return length;
}

inline int textWidth(const char* text, const GlyphWidths& glyphs = GlyphWidths())
{
    int width = 0;
    for (; *text; text += utf8Length(text)) {
        width += static_cast<unsigned char>(*text) < 0x80 ? glyphs.half : glyphs.full;
    }
    return width;
}

/// Splits text into lines no wider than `width` pixels, breaking Latin words
/// at spaces where possible, and calls emit(line, length) for each.
template <typename Emit>
void wrapText(const char* text, int width, const GlyphWidths& glyphs, Emit&& emit)
{
    const char* line  = text;
    const char* space = nullptr;  // just after the last space on this line
    int used          = 0;
    int after_space   = 0;
    while (*text) {
        if (*text == '\n') {
            emit(line, static_cast<std::size_t>(text - line));
            line  = ++text;
            space = nullptr;
            used  = 0;
            continue;
        }
        const bool ascii = static_cast<unsigned char>(*text) < 0x80;
        const int glyph  = ascii ? glyphs.half : glyphs.full;
        if (used + glyph > width && text != line) {
            if (ascii && *text != ' ' && space && space > line) {
                emit(line, static_cast<std::size_t>(space - line));
                line = space;
                used -= after_space;
            } else {
                emit(line, static_cast<std::size_t>(text - line));
                line = text;
                used = 0;
            }
            space = nullptr;
        }
        used += glyph;
        text += utf8Length(text);
        if (text[-1] == ' ') {
            space       = text;
            after_space = used;
        } else if (!ascii) {
            space = nullptr;
        }
    }
    if (text != line) emit(line, static_cast<std::size_t>(text - line));
}

/// Keeps at most `limit` bytes from the end, never starting inside a character.
inline void trimFrontUtf8(std::string& text, std::size_t limit)
{
    if (text.size() <= limit) return;
    std::size_t start = text.size() - limit;
    while (start < text.size() && (text[start] & 0xC0) == 0x80) ++start;
    text.erase(0, start);
}

}  // namespace gemini
