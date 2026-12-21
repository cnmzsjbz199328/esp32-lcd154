/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/provisioning.cpp:
 * adds GCHK.
 */
#include "provisioning.h"
#include "live_messages.h"
#include <cstdlib>
#include <cstring>

namespace gemini {

void wipeMemory(void* data, std::size_t size)
{
    auto* bytes = static_cast<volatile char*>(data);
    while (size--) *bytes++ = 0;
}

void ProvisionParser::wipe()
{
    wipeMemory(_line, sizeof(_line));
    _size     = 0;
    _overflow = false;
    _value    = "";
    _slot     = 0;
}

ProvisionParser::Result ProvisionParser::feed(char c)
{
    if (*_value) wipe();
    if (c == '\r') return Result::None;
    if (c != '\n') {
        if (_size + 1 < sizeof(_line)) {
            _line[_size++] = c;
        } else {
            _overflow = true;
        }
        return Result::None;
    }
    const Result result = parse();
    if (result != Result::Key && result != Result::BackupKey && result != Result::BackupKey2 &&
        result != Result::Model && result != Result::Check) {
        wipe();
    } else {
        _size = 0;
    }
    return result;
}

ProvisionParser::Result ProvisionParser::parse()
{
    _line[_size] = '\0';
    if (std::strncmp(_line, "GCHK:", 5) == 0) {
        const char* digest = _line + 7;
        if (_overflow || _size != 7 + 64 || _line[5] < '1' || _line[5] > '3' || _line[6] != ':') return Result::Invalid;
        for (int i = 0; i < 64; ++i) {
            const char c = digest[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return Result::Invalid;
        }
        _slot  = static_cast<unsigned>(_line[5] - '0');
        _value = digest;
        return Result::Check;
    }

    const bool is_key     = std::strncmp(_line, "GKEY:", 5) == 0;
    const bool is_backup  = std::strncmp(_line, "GKEY2:", 6) == 0;
    const bool is_backup2 = std::strncmp(_line, "GKEY3:", 6) == 0;
    const bool is_model   = std::strncmp(_line, "GMODEL:", 7) == 0;
    if (!is_key && !is_backup && !is_backup2 && !is_model) return Result::None;

    const char* number = _line + (is_key ? 5 : is_model ? 7 : 6);
    char* end          = nullptr;
    const long length  = std::strtol(number, &end, 10);
    if (_overflow || end == number || *end != ':' || std::strlen(end + 1) != static_cast<std::size_t>(length)) {
        return Result::Invalid;
    }
    if (!(is_model ? isValidModel(end + 1) : isValidKey(end + 1))) return Result::Invalid;
    _value = end + 1;
    return is_key ? Result::Key : is_backup ? Result::BackupKey : is_backup2 ? Result::BackupKey2 : Result::Model;
}

}  // namespace gemini
