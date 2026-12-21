/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c core/tool_dispatcher.cpp:
 * brightness and volume only, the records and apps of this board, and no
 * timer, SD card or note tools.
 */
#include "tool_dispatcher.h"
#include "utf8.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <iterator>

namespace gemini {

namespace {

using Outcome = ToolDispatcher::Outcome;

struct SettingInfo {
    const char* name;
    int min, max;
};
constexpr SettingInfo kSettings[kSettingCount] = {
    {"brightness", 10, 100},  // below 10 % the screen is hard to read
    {"volume", 0, 100},
};

bool same(const char* a, const char* b)
{
    return std::strcmp(a, b) == 0;
}

Outcome answer(ToolResult& result, const char* status, const char* reason)
{
    result.status = status;
    result.reason = reason;
    return Outcome::Executed;
}

Outcome invalid(ToolResult& result, const char* reason)
{
    return answer(result, "invalid_args", reason);
}

const ToolArg* findArg(const ToolCall& call, const char* key)
{
    for (int i = 0; i < call.arg_count; ++i) {
        if (same(call.args[i].key, key)) return &call.args[i];
    }
    return nullptr;
}

/// Every argument must be one of these, and none may appear twice.
bool onlyArgs(const ToolCall& call, std::initializer_list<const char*> keys)
{
    for (int i = 0; i < call.arg_count; ++i) {
        const char* key = call.args[i].key;
        if (std::none_of(keys.begin(), keys.end(), [key](const char* known) { return same(key, known); })) return false;
        if (findArg(call, key) != &call.args[i]) return false;
    }
    return true;
}

bool integer(const ToolArg* arg, int min, int max, int& value)
{
    if (!arg || arg->type != ToolArg::kNumber || arg->number != std::floor(arg->number)) return false;
    if (arg->number < min || arg->number > max) return false;
    value = static_cast<int>(arg->number);
    return true;
}

/// The string argument called `key`, or nullptr.
const char* string(const ToolCall& call, const char* key)
{
    const ToolArg* arg = findArg(call, key);
    return arg && arg->type == ToolArg::kString ? call.textOf(*arg) : nullptr;
}

/// A search text as the Music app gets it: control characters and runs of
/// spaces become one space, none at either end, and only whole characters,
/// as many as fit in `size`. False when the text is not UTF-8.
bool cleanQuery(const char* text, char* out, std::size_t size)
{
    const std::size_t total = text ? std::strlen(text) : 0;
    std::size_t used        = 0;
    bool space              = false;
    bool full               = false;
    for (std::size_t at = 0; at < total;) {
        const std::size_t length = validUtf8Length(text + at, total - at);
        if (length == 0) return false;
        const auto lead = static_cast<unsigned char>(text[at]);
        if (length == 1 && (lead <= 0x20 || lead == 0x7F)) {
            space = used > 0;
        } else if (!full) {
            const std::size_t need = length + (space ? 1 : 0);
            if (used + need + 1 > size) {
                full = true;  // the rest is still checked, not kept
            } else {
                if (space) out[used++] = ' ';
                std::memcpy(out + used, text + at, length);
                used += length;
                space = false;
            }
        }
        at += length;
    }
    out[used] = '\0';
    return true;
}

}  // namespace

const ToolDispatcher::Tool ToolDispatcher::kTools[] = {
    {"get_status", &ToolDispatcher::getStatus},
    {"adjust_setting", &ToolDispatcher::adjustSetting},
    {"set_setting", &ToolDispatcher::setSetting},
    {"get_orientation", &ToolDispatcher::getOrientation},
    {"get_records", &ToolDispatcher::getRecords},
    {"open_app", &ToolDispatcher::openApp},
    {"scan_wifi", &ToolDispatcher::scanWifi},
    {"offer_choices", &ToolDispatcher::offerChoices},
    {"choose", &ToolDispatcher::choose},
};

const char* const ToolDispatcher::kApps[] = {"Settings", "Melon", "Science", "Reminder",
                                             "Radio",    "Music", "Racer",   "Starship"};
const int ToolDispatcher::kAppCount       = static_cast<int>(std::size(kApps));

namespace {

/// The app called exactly `name`, as kApps holds it, or nullptr.
const char* appNamed(const char* name)
{
    for (int i = 0; i < ToolDispatcher::kAppCount; ++i) {
        if (name && same(ToolDispatcher::kApps[i], name)) return ToolDispatcher::kApps[i];
    }
    return nullptr;
}

}  // namespace

/* ---------------------------------- Calls --------------------------------- */

void ToolDispatcher::newSession()
{
    for (auto& entry : _history) entry = Entry();
    for (auto& owner : _result_of) owner = -1;
    _next = 0;
    beginTurn();
    endTurn();
    _choices.count = 0;  // the new session's model never saw them
}

void ToolDispatcher::beginTurn()
{
    _turn_open = true;
    _changed   = 0;
    _launched  = false;
    _launch    = Launch();
    // Options stay for one more turn ("the second one"), and only one.
    if (_choices.count && ++_choice_turns > 1) _choices.count = 0;
}

void ToolDispatcher::endTurn()
{
    _turn_open  = false;
    _job_wanted = false;
    if (_choice_turns > 0) _choices.count = 0;  // the turn after the offer is over
}

const ToolDispatcher::Entry* ToolDispatcher::find(const char* id) const
{
    for (auto& entry : _history) {
        if (entry.id[0] && same(entry.id, id)) return &entry;
    }
    return nullptr;
}

ToolDispatcher::Entry& ToolDispatcher::remember(const char* id)
{
    for (auto& owner : _result_of) {
        if (owner == _next) owner = -1;
    }
    Entry& entry = _history[_next];
    _next        = (_next + 1) % kHistory;
    entry        = Entry();
    std::strncpy(entry.id, id, sizeof(entry.id) - 1);
    return entry;
}

void ToolDispatcher::store(const Entry& entry, const ToolResult& result)
{
    _results[_next_result]   = result;
    _result_of[_next_result] = static_cast<int8_t>(&entry - _history);
    _next_result             = (_next_result + 1) % kResults;
}

void ToolDispatcher::cancel(const char* id)
{
    if (!id[0] || std::strlen(id) >= sizeof(Entry::id)) return;
    Entry* entry = find(id);
    if (!entry) entry = &remember(id);
    entry->cancelled = true;
    if (_job_running && same(_job_id, id)) _job_wanted = false;
}

bool ToolDispatcher::accepts(const ToolCall& call) const
{
    // Without a usable id there is nothing to answer to and nothing to dedupe on.
    if (!_turn_open || call.id[0] == '\0') return false;
    const Entry* seen = find(call.id);
    return !seen || !(seen->cancelled || seen->running);
}

bool ToolDispatcher::answering(const char* id) const
{
    return _job_running && _job_wanted && same(_job_id, id);
}

ToolDispatcher::Outcome ToolDispatcher::handle(const ToolCall& call, ToolResult& result)
{
    if (!accepts(call)) return Outcome::Dropped;

    if (Entry* seen = find(call.id)) {
        result        = ToolResult();
        result.reason = "already_done";  // unless the result itself is still there
        for (int i = 0; i < kResults; ++i) {
            if (_result_of[i] == seen - _history) result = _results[i];
        }
        return Outcome::Replayed;
    }

    Entry& entry = remember(call.id);
    result       = ToolResult();
    const Tool* tool =
        std::find_if(std::begin(kTools), std::end(kTools), [&call](const Tool& t) { return same(t.name, call.name); });
    const Outcome outcome =
        tool == std::end(kTools) ? answer(result, "unsupported", "unknown_tool") : (this->*tool->run)(call, result);
    if (outcome == Outcome::Started) {
        entry.running = true;
    } else {
        store(entry, result);
    }
    return outcome;
}

/* -------------------------------- Settings -------------------------------- */

bool ToolDispatcher::beginSetting(const ToolCall& call, Setting& setting, int& before, ToolResult& result)
{
    const char* name = string(call, "setting");
    const auto* info = std::find_if(std::begin(kSettings), std::end(kSettings),
                                    [name](const SettingInfo& known) { return name && same(known.name, name); });
    if (info == std::end(kSettings)) {
        invalid(result, call.malformed ? "malformed_call" : "unknown_setting");
        return false;
    }
    setting = static_cast<Setting>(info - kSettings);
    result.setText("setting", info->name);
    if (!_port.readSetting(setting, before)) {
        answer(result, "unsupported", "no_driver");
        return false;
    }
    result.set("before", before);
    result.set("after", before);
    result.set("min", info->min);
    result.set("max", info->max);
    if (call.malformed) {
        invalid(result, "malformed_call");
        return false;
    }
    return true;
}

ToolDispatcher::Outcome ToolDispatcher::adjustSetting(const ToolCall& call, ToolResult& result)
{
    Setting setting;
    int before = 0;
    if (!beginSetting(call, setting, before, result)) return Outcome::Executed;
    if (!onlyArgs(call, {"setting", "direction"})) return invalid(result, "unexpected_argument");

    const char* direction = string(call, "direction");
    const bool up         = direction && same(direction, "up");
    if (!up && !(direction && same(direction, "down"))) return invalid(result, "direction_must_be_up_or_down");
    const char* at_limit = up ? "already_maximum" : "already_minimum";

    const SettingInfo& info = kSettings[static_cast<int>(setting)];
    // Outside the safe range already (set by hand in Settings): never move further out.
    if (up ? before >= info.max : before <= info.min) return answer(result, "at_limit", at_limit);
    const int wanted = before + (up ? kStepPercent : -kStepPercent);
    const int target = std::clamp(wanted, info.min, info.max);
    change(setting, before, target, target == wanted ? nullptr : (up ? "limited_to_maximum" : "limited_to_minimum"),
           result);
    return Outcome::Executed;
}

ToolDispatcher::Outcome ToolDispatcher::setSetting(const ToolCall& call, ToolResult& result)
{
    Setting setting;
    int before = 0;
    if (!beginSetting(call, setting, before, result)) return Outcome::Executed;
    if (!onlyArgs(call, {"setting", "value"})) return invalid(result, "unexpected_argument");

    const ToolArg* arg = findArg(call, "value");
    if (!arg || arg->type != ToolArg::kNumber || arg->number != std::floor(arg->number)) {
        return invalid(result, "value_must_be_integer");
    }
    const SettingInfo& info = kSettings[static_cast<int>(setting)];
    int wanted              = 0;
    if (!integer(arg, 0, info.max, wanted)) return invalid(result, "value_out_of_range");

    const int target = std::max(wanted, info.min);
    if (target == before) {
        return target == wanted ? answer(result, "ok", "already_at_target")
                                : answer(result, "at_limit", "already_minimum");
    }
    change(setting, before, target, target == wanted ? nullptr : "limited_to_minimum", result);
    return Outcome::Executed;
}

void ToolDispatcher::change(Setting setting, int before, int target, const char* reason, ToolResult& result)
{
    const auto bit = static_cast<uint8_t>(1u << static_cast<int>(setting));
    if (_changed & bit) {
        answer(result, "rejected", "one_change_per_turn");
        return;
    }
    _changed |= bit;
    ++_write_count;

    const bool written = _port.writeSetting(setting, target);
    int after          = ToolResult::kUnknown;
    if (!_port.readSetting(setting, after)) after = ToolResult::kUnknown;

    result.reason  = reason;
    result.changed = after != ToolResult::kUnknown && after != before;
    result.set("after", after);
    if (!written || after != target) answer(result, "driver_error", "readback_mismatch");
}

/* --------------------------------- Reading -------------------------------- */

ToolDispatcher::Outcome ToolDispatcher::getStatus(const ToolCall& call, ToolResult& result)
{
    if (call.malformed || call.arg_count != 0) return invalid(result, "unexpected_argument");

    LocalTime time{};
    if (_port.readClock(time)) {
        static constexpr const char* kDays[] = {"星期日", "星期一", "星期二", "星期三", "星期四", "星期五", "星期六"};
        char text[40];
        std::snprintf(text, sizeof(text), "%04d-%02d-%02d", time.year, time.month, time.day);
        result.setText("date", text);
        std::snprintf(text, sizeof(text), "%02d:%02d", time.hour, time.minute);
        result.setText("time", text);
        result.setText("weekday", kDays[static_cast<unsigned>(time.weekday) % std::size(kDays)]);
    }
    const int battery = _port.batteryPercent();
    result.set("battery_percent", battery < 0 ? ToolResult::kUnknown : battery);
    const int signal = _port.signalDbm();
    result.set("wifi_signal_dbm", signal == 0 ? ToolResult::kUnknown : signal);

    auto read = [this](Setting setting) {
        int value = 0;
        return _port.readSetting(setting, value) ? value : ToolResult::kUnknown;
    };
    result.set("brightness", read(Setting::Brightness));
    result.set("volume", read(Setting::Volume));
    return Outcome::Executed;
}

ToolDispatcher::Outcome ToolDispatcher::getOrientation(const ToolCall& call, ToolResult& result)
{
    if (call.malformed || call.arg_count != 0) return invalid(result, "unexpected_argument");
    Motion motion{};
    if (!_port.readMotion(motion)) return answer(result, "unsupported", "no_motion_sensor");

    const float gravity = std::sqrt(motion.x * motion.x + motion.y * motion.y + motion.z * motion.z);
    if (gravity < 0.3f) {  // falling: no direction is up
        result.set("position", ToolResult::kUnknown);
        result.setFlag("still", false);
        return Outcome::Executed;
    }
    const float x       = std::fabs(motion.x);
    const float y       = std::fabs(motion.y);
    const float z       = std::fabs(motion.z);
    const char* position;
    if (z >= x && z >= y) {
        position = motion.z > 0 ? "屏幕朝上" : "屏幕朝下";
    } else if (y >= x) {
        position = motion.y > 0 ? "竖直立着" : "上下颠倒";
    } else {
        position = motion.x > 0 ? "左侧朝下" : "右侧朝下";
    }
    result.setText("position", position);
    const float cosine = std::clamp(motion.z / gravity, -1.0f, 1.0f);
    result.set("tilt_from_flat_degrees", static_cast<int>(std::lround(std::acos(cosine) * 57.29578f)));
    result.setFlag("still", std::fabs(gravity - 1.0f) < 0.08f && motion.rotation < 6.0f);
    return Outcome::Executed;
}

ToolDispatcher::Outcome ToolDispatcher::getRecords(const ToolCall& call, ToolResult& result)
{
    if (call.malformed || call.arg_count != 0) return invalid(result, "unexpected_argument");
    Records records;
    _port.readRecords(records);

    result.set("melon_best_score", records.melon_best > 0 ? records.melon_best : ToolResult::kUnknown);
    result.set("racer_best_lap", ToolResult::kUnknown);
    if (records.racer_best_lap_ms > 0) {
        char text[40];
        std::snprintf(text, sizeof(text), "%d.%02d 秒", records.racer_best_lap_ms / 1000,
                      records.racer_best_lap_ms % 1000 / 10);
        result.setText("racer_best_lap", text);
    }
    result.set("starship_best_score", records.starship_best > 0 ? records.starship_best : ToolResult::kUnknown);
    return Outcome::Executed;
}

/* ---------------------------------- Apps ---------------------------------- */

ToolDispatcher::Outcome ToolDispatcher::openApp(const ToolCall& call, ToolResult& result)
{
    if (call.malformed) return invalid(result, "malformed_call");
    if (!onlyArgs(call, {"app", "query"})) return invalid(result, "unexpected_argument");
    Launch launch;
    launch.app = appNamed(string(call, "app"));
    if (!launch.app) return invalid(result, "unknown_app");
    result.setText("app", launch.app);

    // An empty query is what a model may send for "no query": it just opens the app.
    if (const ToolArg* arg = findArg(call, "query")) {
        if (arg->type != ToolArg::kString || !cleanQuery(call.textOf(*arg), launch.query, sizeof(launch.query))) {
            return invalid(result, "bad_query");
        }
        if (launch.query[0] && !same(launch.app, "Music")) return invalid(result, "query_only_for_music");
    }
    // Options were put on screen in this turn: the user decides, not the model.
    if (choices()) return answer(result, "rejected", "wait_for_user_choice");
    return launchApp(launch, result);
}

ToolDispatcher::Outcome ToolDispatcher::launchApp(const Launch& launch, ToolResult& result)
{
    if (_launched) return answer(result, "rejected", "one_app_per_turn");
    _launched      = true;
    _launch        = launch;
    _choices.count = 0;  // whatever was on offer, this is what opens
    if (launch.query[0]) {
        result.setText("query", launch.query);
        result.setText("opens", "回答结束后打开 Music 搜索 query，约 10 秒后自动播放第一条结果；用户可另选，或点返回取消");
    } else {
        result.setText("opens", "回答结束后自动打开，用户可点返回取消");
    }
    return Outcome::Executed;
}

ToolDispatcher::Outcome ToolDispatcher::offerChoices(const ToolCall& call, ToolResult& result)
{
    if (call.malformed) return invalid(result, call.too_long ? "options_too_long" : "malformed_call");
    if (!onlyArgs(call, {"app", "options"})) return invalid(result, "unexpected_argument");
    const char* options = string(call, "options");
    if (!options) return invalid(result, "missing_options");
    // Music: every option is a search. Otherwise every option is an app name.
    bool music = false;
    if (const ToolArg* arg = findArg(call, "app")) {
        const char* app = arg->type == ToolArg::kString ? call.textOf(*arg) : nullptr;
        if (!app || (app[0] && !same(app, "Music"))) return invalid(result, "app_must_be_music");
        music = app[0] != '\0';
    }

    Choices offer;
    for (const char* at = options;;) {
        const char* bar          = std::strchr(at, '|');
        const std::size_t length = bar ? static_cast<std::size_t>(bar - at) : std::strlen(at);
        if (offer.count == Choices::kMax) return invalid(result, "need_2_to_4_options_separated_by_bar");
        char text[ToolCall::kTextSize];  // a piece of one argument cannot be longer
        std::memcpy(text, at, length);
        text[length] = '\0';
        Launch& item = offer.items[offer.count++];
        if (music) {
            item.app = "Music";
            if (!cleanQuery(text, item.query, sizeof(item.query))) return invalid(result, "bad_option");
            if (!item.query[0]) return invalid(result, "empty_option");
        } else {
            char name[Launch::kQuerySize] = {};
            if (!cleanQuery(text, name, sizeof(name))) return invalid(result, "bad_option");
            item.app = appNamed(name);
            if (!item.app) return invalid(result, "unknown_app");
        }
        for (int i = 0; i + 1 < offer.count; ++i) {
            if (same(offer.items[i].app, item.app) && same(offer.items[i].query, item.query)) {
                return invalid(result, "duplicate_option");
            }
        }
        if (!bar) break;
        at = bar + 1;
    }
    if (offer.count < 2) return invalid(result, "need_2_to_4_options_separated_by_bar");

    if (_launched) return answer(result, "rejected", "one_app_per_turn");
    // Within a turn, choices() means "offered in this turn": a second list
    // would replace the one being read out. A later turn may replace it.
    if (choices()) return answer(result, "rejected", "one_offer_per_turn");
    offer.id      = ++_offers;
    _choices      = offer;
    _choice_turns = 0;
    result.set("count", offer.count);
    result.setText("shown", "选项已显示在屏幕上。用一句话请用户挑选，不要替用户选；用户说出编号或名字后调用 choose");
    return Outcome::Executed;
}

ToolDispatcher::Outcome ToolDispatcher::choose(const ToolCall& call, ToolResult& result)
{
    if (call.malformed) return invalid(result, "malformed_call");
    if (!onlyArgs(call, {"option"})) return invalid(result, "unexpected_argument");
    int option = 0;
    if (!integer(findArg(call, "option"), 1, Choices::kMax, option)) return invalid(result, "option_must_be_1_to_4");
    if (!_choices.count) return answer(result, "rejected", "no_choices");
    if (_choice_turns == 0) return answer(result, "rejected", "wait_for_user_choice");
    if (option > _choices.count) return invalid(result, "no_such_option");
    const Launch chosen = _choices.items[option - 1];
    result.set("option", option);
    result.setText("app", chosen.app);
    return launchApp(chosen, result);
}

bool ToolDispatcher::pick(int index, Launch& launch)
{
    const Choices* offer = choices();
    if (!offer || index < 0 || index >= offer->count) return false;
    launch         = offer->items[index];
    _choices.count = 0;
    return true;
}

bool ToolDispatcher::takeLaunch(Launch& launch)
{
    if (!_launch.app) return false;
    launch  = _launch;
    _launch = Launch();
    return true;
}

/* ---------------------------------- WiFi ---------------------------------- */

ToolDispatcher::Outcome ToolDispatcher::scanWifi(const ToolCall& call, ToolResult& result)
{
    if (call.malformed || call.arg_count != 0) return invalid(result, "unexpected_argument");
    Job job;
    job.kind = Job::Networks;
    return startJob(call, job, result);
}

ToolDispatcher::Outcome ToolDispatcher::startJob(const ToolCall& call, const Job& job, ToolResult& result)
{
    if (_job_running) return answer(result, "busy", "another_job_is_running");
    if (!_port.startJob(job)) return answer(result, "busy", "not_enough_memory");
    _job_running = true;
    _job_wanted  = true;
    std::memcpy(_job_id, call.id, sizeof(_job_id));
    return Outcome::Started;
}

bool ToolDispatcher::finishJob(ToolCall& call, ToolResult& result)
{
    JobResult card;
    if (!_job_running || !_port.jobDone(card)) return false;
    _job_running = false;
    Entry* entry = find(_job_id);
    if (entry) entry->running = false;
    if (!_job_wanted) {
        if (entry) entry->cancelled = true;  // never answered, so there is nothing to replay
        return false;
    }

    call = ToolCall();
    std::memcpy(call.id, _job_id, sizeof(call.id));
    std::strcpy(call.name, "scan_wifi");
    result = ToolResult();
    switch (card.status) {
        case JobResult::Ok:
            result.set("count", card.count);
            result.setText("networks_strongest_first", card.text);
            break;
        case JobResult::NoMemory:
            answer(result, "busy", "not_enough_memory");
            break;
        case JobResult::ScanFailed:
            answer(result, "driver_error", "scan_failed");
            break;
    }
    if (entry) store(*entry, result);
    return true;
}

}  // namespace gemini
