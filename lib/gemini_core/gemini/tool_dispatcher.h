/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c core/tool_dispatcher.h:
 * the tools and apps of this board (no timer, SD card or notes).
 */
#pragma once
#include "device_port.h"
#include "live_parser.h"
#include "tool_result.h"
#include <cstddef>
#include <cstdint>

namespace gemini {

/// An app to open once the answer is over, with what it should start with.
struct Launch {
    /// The launcher's Music search field holds 31 bytes.
    static constexpr std::size_t kQuerySize = 32;
    const char* app = nullptr;  // one of ToolDispatcher::kApps; nullptr: nothing to open
    /// Music only: whole UTF-8 characters to search for at once; empty: just open.
    char query[kQuerySize] = {};
};

/**
 * @brief What offer_choices put on screen: each option is what open_app would
 * open. The user picks one there, or by voice (the choose tool) in the next
 * turn; nothing runs before that.
 */
struct Choices {
    static constexpr int kMax = 4;
    Launch items[kMax];
    int count   = 0;
    uint32_t id = 0;  // a new one for every offer
};

/**
 * @brief The only way a model request can touch the device.
 *
 * Fixed allow-list, strict arguments, at most one change per setting and turn.
 * A call id is executed once; receiving it again replays the first result.
 * See docs/gemini-tools-plan.md for what must never become a tool.
 */
class ToolDispatcher {
public:
    static constexpr int kStepPercent = 10;

    enum class Outcome {
        Executed,
        Replayed,
        Started,  // the answer comes from finishJob()
        Dropped,  // stale, cancelled or unidentifiable: nothing done, do not reply
    };

    explicit ToolDispatcher(DevicePort& port) : _port(port)
    {
    }

    /// Forgets every call id and closes the turn.
    void newSession();
    void beginTurn();
    /// After this every call is dropped until the next beginTurn().
    void endTurn();
    void cancel(const char* id);

    /// False when handle() would drop the call: outside a turn, without an id,
    /// cancelled, or an earlier call with the same id is still running.
    bool accepts(const ToolCall& call) const;
    /// True while the running job for this call id will still be answered.
    bool answering(const char* id) const;
    Outcome handle(const ToolCall& call, ToolResult& result);
    /// True when the job behind an earlier Started is over and still of
    /// interest. Fills in the id and the name of its call, and the result.
    bool finishJob(ToolCall& call, ToolResult& result);
    /// The app requested by the last call, once.
    bool takeLaunch(Launch& launch);

    /// The options to show and pick from, or nullptr. Offered in this turn or
    /// the last one; hidden once the next turn begins, and gone when it ends.
    const Choices* choices() const
    {
        return _choices.count && _choice_turns == 0 ? &_choices : nullptr;
    }
    /// The user picked option `index` (from 0) on screen: it is what opens.
    bool pick(int index, Launch& launch);
    void dropChoices()
    {
        _choices.count = 0;
    }

    /// Settings written since the start.
    uint32_t writeCount() const
    {
        return _write_count;
    }

    /// Every app open_app accepts, by the name the tool declares.
    static const char* const kApps[];
    static const int kAppCount;

private:
    using Handler = Outcome (ToolDispatcher::*)(const ToolCall& call, ToolResult& result);
    struct Tool {
        const char* name;
        Handler run;
    };
    static const Tool kTools[];

    static constexpr int kHistory = 8;
    static constexpr int kResults = 3;  // a repeated id is rare and follows at once
    struct Entry {
        char id[sizeof(ToolCall::id)] = {};
        bool cancelled                = false;
        bool running                  = false;
    };

    DevicePort& _port;
    Entry _history[kHistory];
    ToolResult _results[kResults];
    int8_t _result_of[kResults] = {-1, -1, -1};  // index into _history
    int _next                   = 0;
    int _next_result            = 0;
    bool _turn_open             = false;
    uint8_t _changed            = 0;  // one bit per Setting
    bool _launched              = false;
    uint32_t _write_count       = 0;
    Launch _launch;
    Choices _choices;
    int _choice_turns = 0;  // turns begun since the offer
    uint32_t _offers  = 0;

    bool _job_running                  = false;
    bool _job_wanted                   = false;
    char _job_id[sizeof(ToolCall::id)] = {};

    const Entry* find(const char* id) const;
    Entry* find(const char* id)
    {
        return const_cast<Entry*>(static_cast<const ToolDispatcher&>(*this).find(id));
    }
    Entry& remember(const char* id);
    void store(const Entry& entry, const ToolResult& result);

    Outcome getStatus(const ToolCall& call, ToolResult& result);
    Outcome adjustSetting(const ToolCall& call, ToolResult& result);
    Outcome setSetting(const ToolCall& call, ToolResult& result);
    Outcome getOrientation(const ToolCall& call, ToolResult& result);
    Outcome getRecords(const ToolCall& call, ToolResult& result);
    Outcome openApp(const ToolCall& call, ToolResult& result);
    Outcome scanWifi(const ToolCall& call, ToolResult& result);
    Outcome offerChoices(const ToolCall& call, ToolResult& result);
    Outcome choose(const ToolCall& call, ToolResult& result);
    /// Makes `launch` the app that opens after this answer, and says so.
    Outcome launchApp(const Launch& launch, ToolResult& result);

    /// Looks up the setting a call names and reports its present value.
    bool beginSetting(const ToolCall& call, Setting& setting, int& before, ToolResult& result);
    void change(Setting setting, int before, int target, const char* reason, ToolResult& result);
    Outcome startJob(const ToolCall& call, const Job& job, ToolResult& result);
};

/// One short line for the screen about what a tool did.
void describeTool(const char* name, const ToolResult& result, char* out, std::size_t size);

}  // namespace gemini
