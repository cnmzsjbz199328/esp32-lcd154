/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/tool_result.h.
 */
#pragma once
#include <climits>
#include <cstddef>
#include <cstdint>

namespace gemini {

/**
 * @brief What a tool reports to the model: a status and a few named values.
 *
 * The size is fixed, so an answer can never outgrow the message buffer. Keys
 * are string literals; text values are copied.
 */
class ToolResult {
public:
    static constexpr int kUnknown          = INT_MIN;  // sent as null
    static constexpr int kMaxFields        = 12;
    static constexpr std::size_t kTextSize = 240;

    struct Field {
        enum Type : uint8_t { Number, Flag, Text };
        const char* key;
        Type type;
        int value;  // Text: where it starts in the text storage
    };

    const char* status = "ok";
    const char* reason = nullptr;
    bool changed       = false;

    /// Adds a value, or replaces the number already stored under this key.
    void set(const char* key, int value);
    void setFlag(const char* key, bool value);
    /// Text that does not fit is cut off at the end of a character.
    void setText(const char* key, const char* text);

    int number(const char* key) const;        // kUnknown if there is none
    const char* text(const char* key) const;  // "" if there is none

    int fieldCount() const
    {
        return _count;
    }
    const Field& field(int index) const
    {
        return _fields[index];
    }
    const char* textOf(const Field& field) const
    {
        return _text + field.value;
    }

private:
    Field _fields[kMaxFields] = {};
    uint8_t _count            = 0;
    uint16_t _text_size       = 0;
    char _text[kTextSize]     = {};

    Field* slot(const char* key, Field::Type type);
    const Field* find(const char* key) const;
};

}  // namespace gemini
