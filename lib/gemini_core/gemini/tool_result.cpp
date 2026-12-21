/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/tool_result.cpp.
 */
#include "tool_result.h"
#include <algorithm>
#include <cstring>

namespace gemini {

const ToolResult::Field* ToolResult::find(const char* key) const
{
    for (int i = 0; i < _count; ++i) {
        if (std::strcmp(_fields[i].key, key) == 0) return &_fields[i];
    }
    return nullptr;
}

ToolResult::Field* ToolResult::slot(const char* key, Field::Type type)
{
    auto* field = const_cast<Field*>(find(key));
    if (!field) {
        if (_count >= kMaxFields) return nullptr;
        field = &_fields[_count++];
    }
    field->key  = key;
    field->type = type;
    return field;
}

void ToolResult::set(const char* key, int value)
{
    if (Field* field = slot(key, Field::Number)) field->value = value;
}

void ToolResult::setFlag(const char* key, bool value)
{
    if (Field* field = slot(key, Field::Flag)) field->value = value;
}

void ToolResult::setText(const char* key, const char* text)
{
    if (_text_size >= kTextSize) return;
    Field* field = slot(key, Field::Text);
    if (!field) return;
    std::size_t length = std::min(std::strlen(text), kTextSize - _text_size - 1);
    if (text[length] != '\0') {
        while (length > 0 && (text[length] & 0xC0) == 0x80) --length;
    }
    field->value = _text_size;
    std::memcpy(_text + _text_size, text, length);
    _text[_text_size + length] = '\0';
    _text_size                 = static_cast<uint16_t>(_text_size + length + 1);
}

int ToolResult::number(const char* key) const
{
    const Field* field = find(key);
    return field && field->type != Field::Text ? field->value : kUnknown;
}

const char* ToolResult::text(const char* key) const
{
    const Field* field = find(key);
    return field && field->type == Field::Text ? textOf(*field) : "";
}

}  // namespace gemini
