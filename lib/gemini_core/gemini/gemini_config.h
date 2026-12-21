/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c gemini_config.h: the
 * storage is behind ConfigStore (NVS namespace "ecp_gemini" on the board, see
 * lib/nvs_settings/gemini_settings.h; memory in the host tests), and a value
 * only counts as saved once it reads back identically.
 */
#pragma once
#include "provisioning.h"
#include "routing.h"
#include <cstddef>
#include <cstdint>

namespace gemini {

/// Where the configuration lives. Every call is complete when it returns.
class ConfigStore {
public:
    virtual ~ConfigStore() = default;
    /// False if the entry is missing or does not fit.
    virtual bool getString(const char* entry, char* out, std::size_t size)               = 0;
    virtual bool setString(const char* entry, const char* value)                         = 0;
    virtual bool getBlob(const char* entry, uint8_t* out, std::size_t& size)             = 0;
    virtual bool setBlob(const char* entry, const uint8_t* data, std::size_t size)       = 0;
    /// Removes every Gemini entry, and nothing else.
    virtual bool eraseAll() = 0;
};

/// The versioned route profile: model, automatic, allow 3.8 and the three key groups.
inline constexpr std::size_t kRouteProfileSize = 70;
void encodeRouteProfile(const char* model, const RoutingOptions& options, uint8_t out[kRouteProfileSize]);
/// False if the blob is not a valid version 1 profile.
bool decodeRouteProfile(const uint8_t* data, std::size_t size, char model[64], RoutingOptions& options);

/**
 * @brief Credentials and the model choice.
 *
 * NVS is not encrypted on this board: whoever can read its flash can read the
 * key. See docs/GEMINI_AGENT_PORT_PLAN.md.
 */
struct Config {
    char key[129]         = {};
    char backup_key[129]  = {};
    char backup_key2[129] = {};
    char model[64]        = {};
    RoutingOptions routing;

    explicit Config(ConfigStore& store) : _store(store)
    {
    }
    ~Config()
    {
        wipe();
    }
    bool hasKey() const
    {
        return key[0] != '\0';
    }
    /// Number of distinct keys stored, 0..3.
    int keyCount() const;
    void load();
    // Change the stored value first and this copy only if that worked.
    bool saveKey(const char* value);
    bool saveBackupKey(const char* value, unsigned slot = 1);
    bool saveModel(const char* value);
    bool saveRouting(const char* value, const RoutingOptions& options);
    bool clear();
    /// GCHK: does the key in `slot` (1..3) have this SHA-256 (lower-case hex)?
    enum class Check { Match, Mismatch, Empty };
    Check check(unsigned slot, const char* digest_hex) const;
    void wipe();

private:
    ConfigStore& _store;
    bool storeChecked(const char* entry, const char* value);
};

}  // namespace gemini
