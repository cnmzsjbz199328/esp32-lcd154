/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/routing.cpp.
 */
#include "routing.h"
#include <cstring>
#include <initializer_list>

namespace gemini {
RouteCache& routeCache()
{
    static RouteCache cache;
    return cache;
}
Model modelKind(const char* name)
{
    if (name && std::strcmp(name, "gemini-4-live") == 0) return Model::Four;
    if (name && std::strcmp(name, "gemini-live-1") == 0) return Model::LiveOne;
    if (name && std::strcmp(name, "gemini-3.8-live") == 0) return Model::ThreeEight;
    return Model::Custom;
}
const char* modelName(Model model)
{
    switch (model) {
        case Model::Four:
            return "gemini-4-live";
        case Model::LiveOne:
            return "gemini-live-1";
        case Model::ThreeEight:
            return "gemini-3.8-live";
        default:
            return "";
    }
}
const char* modelLabel(const char* name)
{
    switch (modelKind(name)) {
        case Model::Four:
            return "4 Live";
        case Model::LiveOne:
            return "Live 1";
        case Model::ThreeEight:
            return "3.8 Live";
        default:
            return "自选";
    }
}
namespace {
bool contains(const char* text, const char* word)
{
    if (!text) return false;
    for (; *text; ++text) {
        const char* a = text;
        const char* b = word;
        while (*a && *b && ((*a >= 'A' && *a <= 'Z') ? *a + 'a' - 'A' : *a) == *b) {
            ++a;
            ++b;
        }
        if (!*b) return true;
    }
    return false;
}
int64_t civilDay(int year, unsigned month, unsigned day)
{
    year -= month <= 2;
    const int era      = year / 400;
    const unsigned yoe = year - era * 400;
    const unsigned doy = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    return era * 146097LL + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
unsigned pacificHour(uint64_t utc)
{
    const int64_t day = static_cast<int64_t>(utc / 86400);
    int year          = 1970 + static_cast<int>(day / 365);
    while (civilDay(year, 1, 1) > day) --year;
    while (civilDay(year + 1, 1, 1) <= day) ++year;
    const unsigned marchSunday    = 8 + (7 - (civilDay(year, 3, 1) + 4) % 7) % 7;
    const unsigned novemberSunday = 1 + (7 - (civilDay(year, 11, 1) + 4) % 7) % 7;
    const uint64_t start          = civilDay(year, 3, marchSunday) * 86400 + 10 * 3600;
    const uint64_t end            = civilDay(year, 11, novemberSunday) * 86400 + 9 * 3600;
    return utc >= start && utc < end ? 7 : 8;
}
}  // namespace
LimitKind limitKind(const char* reason)
{
    if (contains(reason, "per day") || contains(reason, "daily") || contains(reason, "requests_per_day") ||
        contains(reason, "rpd"))
        return LimitKind::Day;
    if (contains(reason, "per minute") || contains(reason, "rpm") || contains(reason, "tpm")) return LimitKind::Minute;
    return LimitKind::Unknown;
}
uint64_t nextQuotaReset(uint64_t utc)
{
    if (utc < 1700000000ULL || utc > 4102444800ULL) return 0;
    const uint64_t day = utc / 86400;
    for (uint64_t d = day; d <= day + 2; ++d) {
        for (unsigned hour : {7u, 8u}) {
            const uint64_t candidate = d * 86400 + hour * 3600;
            if (candidate > utc && pacificHour(candidate) == hour) return candidate;
        }
    }
    return 0;
}
void RouteCache::limit(uint8_t group, Model model, LimitKind kind, uint32_t now, uint64_t utc)
{
    auto& item     = _limits[group < 4 ? group : 0][static_cast<unsigned>(model)];
    item.active    = true;
    item.until_ms  = now + 60000;
    item.until_utc = kind == LimitKind::Day ? nextQuotaReset(utc) : 0;
}
bool RouteCache::cooling(uint8_t group, Model model, uint32_t now, uint64_t utc) const
{
    const auto& item = _limits[group < 4 ? group : 0][static_cast<unsigned>(model)];
    if (!item.active) return false;
    if (item.until_utc && utc >= 1700000000ULL) return utc < item.until_utc;
    return static_cast<int32_t>(now - item.until_ms) < 0;
}
void RouteCache::credentialsChanged()
{
    _rejected = 0;
    // Quota state belongs to projects/models, not the replaced key string.
}
RoutePlan::RoutePlan(RouteCache& cache, const char* selected, const char* const* keys, const RoutingOptions& options)
    : _cache(cache), _selected(selected), _keys(keys), _options(options)
{
}
bool RoutePlan::keyAllowed(unsigned key) const
{
    if (key >= 3 || !_keys[key] || !*_keys[key] || _cache.rejected(key)) return false;
    for (unsigned i = 0; i < key; ++i) {
        if (_keys[i] && std::strcmp(_keys[i], _keys[key]) == 0) return false;
    }
    return true;
}
bool RoutePlan::choose(const char* model, unsigned key, uint32_t now, uint64_t utc)
{
    if (_attempts >= 2 || !keyAllowed(key) || _cache.cooling(_options.groups[key], modelKind(model), now, utc))
        return false;
    _route = {model, key};
    ++_attempts;
    return true;
}
const char* RoutePlan::alternative() const
{
    if (!_options.automatic) return nullptr;
    const Model selected = modelKind(_selected);
    if (selected == Model::Four && _options.allow_three_eight) return modelName(Model::ThreeEight);
    if (selected == Model::ThreeEight) return modelName(Model::Four);
    return nullptr;  // Live 1 and custom models are always manually selected.
}
bool RoutePlan::first(uint32_t now, uint64_t utc)
{
    for (unsigned key = 0; key < 3; ++key) {
        if (!keyAllowed(key)) continue;
        _unavailable = Failure::Quota;
        if (choose(_selected, key, now, utc)) return true;
        const char* other = alternative();
        return other && choose(other, key, now, utc);
    }
    return false;
}
bool RoutePlan::failed(Failure failure, LimitKind kind, bool was_ready, uint32_t now, uint64_t utc)
{
    if (failure == Failure::Quota) _cache.limit(_options.groups[_route.key], modelKind(_route.model), kind, now, utc);
    if (failure == Failure::KeyRejected) _cache.reject(_route.key);
    if (was_ready || _attempts >= 2) return false;
    if (failure == Failure::Quota) {
        const char* other = alternative();
        return other && std::strcmp(other, _route.model) != 0 && choose(other, _route.key, now, utc);
    }
    if (failure == Failure::KeyRejected) {
        for (unsigned key = _route.key + 1; key < 3; ++key)
            if (choose(_route.model, key, now, utc)) return true;
    }
    return false;
}
}  // namespace gemini
