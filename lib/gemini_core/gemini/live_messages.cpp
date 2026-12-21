/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/live_messages.cpp.
 */
#include "live_messages.h"
#include "utf8.h"
#include "live_setup.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gemini {

namespace {

constexpr const char* kModelPlaceholder = "%MODEL%";

class Writer {
public:
    Writer(char* out, std::size_t capacity) : _out(out), _capacity(capacity)
    {
    }

    void put(char c)
    {
        if (_size + 1 < _capacity) {
            _out[_size++] = c;
        } else {
            _ok = false;
        }
    }
    void raw(const char* text, std::size_t length)
    {
        if (_size + length < _capacity) {
            std::memcpy(_out + _size, text, length);
            _size += length;
        } else {
            _ok = false;
        }
    }
    void raw(const char* text)
    {
        raw(text, std::strlen(text));
    }
    /// Anything that is not UTF-8 becomes '?': the server would end the session.
    void quoted(const char* text)
    {
        put('"');
        for (std::size_t left = std::strlen(text); left > 0;) {
            const auto c             = static_cast<unsigned char>(*text);
            const std::size_t length = validUtf8Length(text, left);
            if (c == '"' || c == '\\') {
                put('\\');
                put(*text);
            } else if (c < 0x20) {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", c);
                raw(escaped);
            } else if (length == 0) {
                put('?');
            } else {
                raw(text, length);
            }
            text += std::max<std::size_t>(length, 1);
            left -= std::max<std::size_t>(length, 1);
        }
        put('"');
    }
    void number(int value)
    {
        if (value == ToolResult::kUnknown) {
            raw("null");
            return;
        }
        char text[12];
        std::snprintf(text, sizeof(text), "%d", value);
        raw(text);
    }
    std::size_t finish()
    {
        if (!_ok || _capacity == 0) return 0;
        _out[_size] = '\0';
        return _size;
    }

private:
    char* _out;
    std::size_t _capacity;
    std::size_t _size = 0;
    bool _ok          = true;
};

bool contains(const char* text, const char* needle)
{
    const std::size_t length = std::strlen(needle);
    for (; *text; ++text) {
        std::size_t i = 0;
        while (i < length && text[i] && (text[i] | 0x20) == (needle[i] | 0x20)) ++i;
        if (i == length) return true;
    }
    return false;
}

bool onlyChars(const char* text, const char* extra)
{
    for (; *text; ++text) {
        const char c     = *text;
        const bool alnum = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
        if (!alnum && !std::strchr(extra, c)) return false;
    }
    return true;
}

}  // namespace

std::size_t setupLength(const char* model)
{
    if (!isValidModel(model)) return 0;
    return std::strlen(kSetupTemplate) - std::strlen(kModelPlaceholder) + std::strlen(model);
}

std::size_t copySetup(char* out, std::size_t capacity, const char* model, std::size_t offset)
{
    const char* split = std::strstr(kSetupTemplate, kModelPlaceholder);
    if (!split || !isValidModel(model)) return 0;
    const char* rest = split + std::strlen(kModelPlaceholder);
    const struct {
        const char* text;
        std::size_t length;
    } parts[] = {{kSetupTemplate, static_cast<std::size_t>(split - kSetupTemplate)},
                 {model, std::strlen(model)},
                 {rest, std::strlen(rest)}};

    std::size_t copied = 0;
    for (const auto& part : parts) {
        if (offset >= part.length) {
            offset -= part.length;
            continue;
        }
        const std::size_t length = std::min(part.length - offset, capacity - copied);
        std::memcpy(out + copied, part.text + offset, length);
        copied += length;
        offset = 0;
    }
    return copied;
}

std::size_t buildSpeech(char* out, std::size_t capacity, const int16_t* samples, std::size_t count)
{
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    Writer writer(out, capacity);
    writer.raw(R"({"realtimeInput":{"audio":{"mimeType":"audio/pcm;rate=16000","data":")");

    const std::size_t bytes = count * 2;
    auto byteAt             = [samples](std::size_t i) {
        const auto value = static_cast<uint16_t>(samples[i / 2]);
        return static_cast<uint32_t>(i % 2 ? value >> 8 : value & 0xFF);
    };
    for (std::size_t i = 0; i < bytes; i += 3) {
        const std::size_t left = bytes - i;
        const uint32_t block   = byteAt(i) << 16 | (left > 1 ? byteAt(i + 1) << 8 : 0) | (left > 2 ? byteAt(i + 2) : 0);
        writer.put(kAlphabet[block >> 18]);
        writer.put(kAlphabet[block >> 12 & 63]);
        writer.put(left > 1 ? kAlphabet[block >> 6 & 63] : '=');
        writer.put(left > 2 ? kAlphabet[block & 63] : '=');
    }
    writer.raw(R"("}}})");
    return writer.finish();
}

std::size_t buildText(char* out, std::size_t capacity, const char* text)
{
    Writer writer(out, capacity);
    writer.raw(R"({"clientContent":{"turns":[{"role":"user","parts":[{"text":)");
    writer.quoted(text);
    writer.raw(R"(}]}],"turnComplete":true}})");
    return writer.finish();
}

std::size_t buildToolResponse(char* out, std::size_t capacity, const char* id, const char* name,
                              const ToolResult& result)
{
    Writer writer(out, capacity);
    writer.raw(R"({"toolResponse":{"functionResponses":[{"id":)");
    writer.quoted(id);
    writer.raw(R"(,"name":)");
    writer.quoted(name);
    writer.raw(R"(,"response":{"status":)");
    writer.quoted(result.status);
    writer.raw(result.changed ? R"(,"changed":true)" : R"(,"changed":false)");
    for (int i = 0; i < result.fieldCount(); ++i) {
        const ToolResult::Field& field = result.field(i);
        writer.put(',');
        writer.quoted(field.key);
        writer.put(':');
        switch (field.type) {
            case ToolResult::Field::Number:
                writer.number(field.value);
                break;
            case ToolResult::Field::Flag:
                writer.raw(field.value ? "true" : "false");
                break;
            case ToolResult::Field::Text:
                writer.quoted(result.textOf(field));
                break;
        }
    }
    writer.raw(R"(,"reason":)");
    if (result.reason) {
        writer.quoted(result.reason);
    } else {
        writer.raw("null");
    }
    writer.raw("}}]}}");
    return writer.finish();
}

bool isTransient(Failure failure)
{
    switch (failure) {
        case Failure::NoInternet:
        case Failure::SessionEnded:
        case Failure::ConnectionLost:
        case Failure::Server:
            return true;
        default:
            return false;
    }
}

Failure classifyClose(int code, const char* reason)
{
    if (contains(reason, "api key") || contains(reason, "api_key") || contains(reason, "unauthenticated")) {
        return Failure::KeyRejected;
    }
    if (contains(reason, "quota") || contains(reason, "exhausted") || contains(reason, "billing") ||
        contains(reason, "rate limit")) {
        return Failure::Quota;
    }
    if (contains(reason, "inactivity") || contains(reason, "deadline") || contains(reason, "duration")) {
        return Failure::SessionEnded;
    }
    if (contains(reason, "permission") || contains(reason, "denied") || contains(reason, "location")) {
        return Failure::AccessDenied;
    }
    if (contains(reason, "not found") || contains(reason, "not supported for") || contains(reason, "model")) {
        return Failure::Model;
    }
    switch (code) {
        case 1000:
        case 1001:
            return Failure::SessionEnded;
        case 1006:
            return Failure::ConnectionLost;
        case 1007:
            return Failure::Protocol;
        case 1008:
            return Failure::AccessDenied;
        default:
            return Failure::Server;
    }
}

Failure classifyHttpStatus(int status)
{
    switch (status) {
        case 400:
        case 401:
            return Failure::KeyRejected;
        case 403:
            return Failure::AccessDenied;
        case 404:
            return Failure::Model;
        case 429:
            return Failure::Quota;
        default:
            return Failure::Server;
    }
}

bool isValidKey(const char* key)
{
    const std::size_t length = std::strlen(key);
    return length >= 20 && length <= 128 && onlyChars(key, "-_.");
}

bool isValidModel(const char* model)
{
    const std::size_t length = std::strlen(model);
    return length >= 3 && length <= 63 && onlyChars(model, "-_.");
}

}  // namespace gemini
