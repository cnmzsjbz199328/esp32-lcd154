/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/routing.h.
 */
#pragma once
#include "live_messages.h"
#include <cstdint>
#include <atomic>

namespace gemini {

enum class Model : uint8_t { Four, LiveOne, ThreeEight, Custom };
Model modelKind(const char* name);
const char* modelName(Model model);
const char* modelLabel(const char* name);

struct RoutingOptions {
    bool automatic         = false;
    bool allow_three_eight = false;
    uint8_t groups[3]      = {};  // 0: unknown/shared; 1..3: user-assigned projects
};

enum class LimitKind : uint8_t { Unknown, Minute, Day };
LimitKind limitKind(const char* reason);
/// Next midnight in America/Los_Angeles, accounting for US daylight saving.
uint64_t nextQuotaReset(uint64_t utc);

/// Small, bounded state retained across app closes; never schedules network work.
class RouteCache {
public:
    void limit(uint8_t group, Model model, LimitKind kind, uint32_t now, uint64_t utc);
    bool cooling(uint8_t group, Model model, uint32_t now, uint64_t utc) const;
    void reject(unsigned key)
    {
        if (key < 3) _rejected |= 1u << key;
    }
    bool rejected(unsigned key) const
    {
        return key >= 3 || (_rejected & (1u << key));
    }
    void credentialsChanged();
    void completed(Model model)
    {
        if (model == Model::ThreeEight) _tested38.store(true);
    }
    bool tested38() const
    {
        return _tested38.load();
    }

private:
    struct Cooldown {
        uint32_t until_ms  = 0;
        uint64_t until_utc = 0;
        bool active        = false;
    };
    Cooldown _limits[4][4] = {};
    uint8_t _rejected      = 0;
    std::atomic<bool> _tested38{false};
};
RouteCache& routeCache();

struct Route {
    const char* model = nullptr;
    unsigned key      = 0;
};

/// One user-triggered connection, at most two actual handshake attempts.
class RoutePlan {
public:
    RoutePlan(RouteCache& cache, const char* selected, const char* const* keys, const RoutingOptions& options);
    bool first(uint32_t now, uint64_t utc);
    bool failed(Failure failure, LimitKind limit, bool was_ready, uint32_t now, uint64_t utc);
    const Route& route() const
    {
        return _route;
    }
    unsigned attempts() const
    {
        return _attempts;
    }
    Failure unavailable() const
    {
        return _unavailable;
    }
    void completed()
    {
        _cache.completed(modelKind(_route.model));
    }

private:
    RouteCache& _cache;
    const char* _selected;
    const char* const* _keys;
    RoutingOptions _options;
    Route _route;
    unsigned _attempts   = 0;
    Failure _unavailable = Failure::KeyRejected;
    bool keyAllowed(unsigned key) const;
    bool choose(const char* model, unsigned key, uint32_t now, uint64_t utc);
    const char* alternative() const;
};
}  // namespace gemini
