/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c gemini_config.cpp.
 */
#include "gemini_config.h"
#include "live_messages.h"
#include "live_setup.h"
#include "sha256.h"
#include <cstring>

namespace gemini {

namespace {

constexpr const char* kKeyEntry        = "api_key";
constexpr const char* kBackupKeyEntry  = "backup_key";
constexpr const char* kBackupKey2Entry = "backup_key2";
constexpr const char* kModelEntry      = "model";
constexpr const char* kRouteEntry      = "route_v1";

bool sameSecret(const char* a, const char* b)
{
    // Compares everything, so the time taken says nothing about where they differ.
    const std::size_t la = std::strlen(a);
    const std::size_t lb = std::strlen(b);
    unsigned diff        = la != lb;
    const std::size_t n  = la < lb ? la : lb;
    for (std::size_t i = 0; i < n; ++i) diff |= static_cast<unsigned>(a[i] ^ b[i]);
    return diff == 0;
}

}  // namespace

void encodeRouteProfile(const char* model, const RoutingOptions& options, uint8_t out[kRouteProfileSize])
{
    std::memset(out, 0, kRouteProfileSize);
    out[0] = 1;
    std::strncpy(reinterpret_cast<char*>(out + 1), model, 63);
    out[65] = options.automatic && (modelKind(model) == Model::Four || modelKind(model) == Model::ThreeEight);
    out[66] = options.allow_three_eight;
    std::memcpy(out + 67, options.groups, 3);
}

bool decodeRouteProfile(const uint8_t* data, std::size_t size, char model[64], RoutingOptions& options)
{
    if (size != kRouteProfileSize || data[0] != 1 || data[64] != 0) return false;
    if (std::memchr(data + 1, '\0', 64) == nullptr) return false;
    if (!isValidModel(reinterpret_cast<const char*>(data + 1))) return false;
    if (data[65] > 1 || data[66] > 1 || data[67] > 3 || data[68] > 3 || data[69] > 3) return false;
    std::strcpy(model, reinterpret_cast<const char*>(data + 1));
    options.automatic         = data[65];
    options.allow_three_eight = data[66];
    std::memcpy(options.groups, data + 67, 3);
    return true;
}

void Config::wipe()
{
    wipeMemory(key, sizeof(key));
    wipeMemory(backup_key, sizeof(backup_key));
    wipeMemory(backup_key2, sizeof(backup_key2));
}

int Config::keyCount() const
{
    int count = key[0] ? 1 : 0;
    if (backup_key[0] && std::strcmp(backup_key, key) != 0) ++count;
    if (backup_key2[0] && std::strcmp(backup_key2, key) != 0 && std::strcmp(backup_key2, backup_key) != 0) ++count;
    return count;
}

void Config::load()
{
    wipe();
    model[0] = '\0';
    routing  = {};
    if (!_store.getString(kKeyEntry, key, sizeof(key)) || !isValidKey(key)) wipeMemory(key, sizeof(key));
    if (!_store.getString(kBackupKeyEntry, backup_key, sizeof(backup_key)) || !isValidKey(backup_key)) {
        wipeMemory(backup_key, sizeof(backup_key));
    }
    if (!_store.getString(kBackupKey2Entry, backup_key2, sizeof(backup_key2)) || !isValidKey(backup_key2)) {
        wipeMemory(backup_key2, sizeof(backup_key2));
    }
    if (!_store.getString(kModelEntry, model, sizeof(model)) || !isValidModel(model)) model[0] = '\0';
    uint8_t profile[kRouteProfileSize] = {};
    std::size_t size                   = sizeof(profile);
    if (_store.getBlob(kRouteEntry, profile, size)) {
        char stored[64];
        RoutingOptions options;
        if (decodeRouteProfile(profile, size, stored, options)) {
            std::strcpy(model, stored);
            routing = options;
        }
    }
    if (!model[0]) std::strcpy(model, kDefaultModel);
}

bool Config::storeChecked(const char* entry, const char* value)
{
    if (!_store.setString(entry, value)) return false;
    char readback[129] = {};
    const bool same    = _store.getString(entry, readback, sizeof(readback)) && sameSecret(readback, value);
    wipeMemory(readback, sizeof(readback));
    return same;
}

bool Config::saveKey(const char* value)
{
    if (!isValidKey(value) || !storeChecked(kKeyEntry, value)) return false;
    std::strcpy(key, value);
    return true;
}

bool Config::saveModel(const char* value)
{
    RoutingOptions options = routing;
    options.automatic      = false;
    return saveRouting(value, options);
}

bool Config::saveRouting(const char* value, const RoutingOptions& options)
{
    if (!isValidModel(value)) return false;
    for (uint8_t group : options.groups)
        if (group > 3) return false;
    // A single versioned blob keeps model and policy together after power loss.
    uint8_t profile[kRouteProfileSize];
    encodeRouteProfile(value, options, profile);
    if (!_store.setBlob(kRouteEntry, profile, sizeof(profile))) return false;
    uint8_t readback[kRouteProfileSize] = {};
    std::size_t size                    = sizeof(readback);
    if (!_store.getBlob(kRouteEntry, readback, size) || size != sizeof(profile) ||
        std::memcmp(readback, profile, sizeof(profile)) != 0) {
        return false;
    }
    std::strcpy(model, value);
    routing           = options;
    routing.automatic = profile[65];
    return true;
}

bool Config::saveBackupKey(const char* value, unsigned slot)
{
    if ((slot != 1 && slot != 2) || !isValidKey(value) ||
        !storeChecked(slot == 1 ? kBackupKeyEntry : kBackupKey2Entry, value)) {
        return false;
    }
    std::strcpy(slot == 1 ? backup_key : backup_key2, value);
    return true;
}

bool Config::clear()
{
    if (!_store.eraseAll()) return false;
    wipe();
    std::strcpy(model, kDefaultModel);
    routing = {};
    return true;
}

Config::Check Config::check(unsigned slot, const char* digest_hex) const
{
    const char* stored = slot == 1 ? key : slot == 2 ? backup_key : slot == 3 ? backup_key2 : "";
    if (!stored[0]) return Check::Empty;
    char digest[65];
    sha256Hex(stored, digest);
    const bool match = sameSecret(digest, digest_hex);
    wipeMemory(digest, sizeof(digest));
    return match ? Check::Match : Check::Mismatch;
}

}  // namespace gemini
