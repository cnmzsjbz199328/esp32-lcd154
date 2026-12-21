/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/conversation.h.
 */
#pragma once
#include "ports.h"
#include "tool_dispatcher.h"
#include <string>

namespace gemini {

/**
 * @brief The rules of one chat: who may talk when, and what ends a turn.
 *
 * A turn belongs to one server session. Whatever interrupts a turn the server
 * has not finished also replaces the session, so nothing late from it can play,
 * appear on screen or touch the device. Failed turns are never sent again.
 */
class Conversation {
public:
    enum class Phase : uint8_t { Standby, Connecting, Ready, Recording, Waiting, Playing, Failed };
    enum class Notice : uint8_t {
        None,
        TooShort,
        MaxLength,
        Cancelled,
        TimedOut,
        TooSlow,   // network could not keep up with the microphone
        TurnLost,  // connection broke during the turn
        NoMicrophone,
        NoSpeaker,
        Working,  // a tool needs longer: the SD card, or a WiFi scan
        Tool,     // see toolNotice()
    };

    static constexpr uint32_t kSampleRate     = 16000;
    static constexpr uint32_t kMinSpeechMs    = 250;
    static constexpr uint32_t kMaxSpeechMs    = 15000;
    static constexpr uint32_t kReplyTimeoutMs = 15000;
    static constexpr uint32_t kIdleTimeoutMs  = 60000;
    static constexpr uint32_t kToolGraceMs    = 4000;
    /// Time to change one's mind before an app opens: at least this long after
    /// the request, and a moment after the last word.
    static constexpr uint32_t kLaunchDelayMs      = 3000;
    static constexpr uint32_t kLaunchAfterReplyMs = 800;
    static constexpr std::size_t kMaxQuestion     = 240;
    static constexpr std::size_t kMaxAnswer       = 1200;

    Conversation(LinkPort& link, AudioPort& audio, ToolDispatcher& tools);

    void connect(uint32_t now);
    /// Ends everything, the connection included.
    void standby();
    void update(uint32_t now);
    void pressTalk(uint32_t now);
    void releaseTalk(uint32_t now);
    /// False unless it could be sent right away.
    bool sendText(const char* text, uint32_t now);
    /// Stops whatever is going on. False if there was nothing to stop.
    bool cancel(uint32_t now);
    /// The app that opens once the answer is over, or nullptr.
    const Launch* launch() const
    {
        return _launch.app ? &_launch : nullptr;
    }
    bool launchDue(uint32_t now) const
    {
        return _launch.app && !_turn_open && !_speaker_on && reached(now, _launch_at);
    }
    /// Stays here instead. False if no app was about to open.
    bool dropLaunch();
    /// Options offered by the model for the user to pick from, or nullptr.
    /// Once the next turn begins they are not shown (but can still be chosen
    /// by voice in it), and when it ends they are gone.
    const Choices* choices() const
    {
        return _tools.choices();
    }
    /// The user picked option `index` (from 0) on screen. It opens like an
    /// open_app call, once the reply still playing is over; even without a
    /// connection. False if there is no such option.
    bool pick(int index, uint32_t now);
    /// None of them, thanks. False if none were shown.
    bool dismissChoices();
    void touch(uint32_t now)
    {
        _last_activity = now;
    }
    /// Text-only replies.
    void setMuted(bool muted)
    {
        _muted = muted;
    }

    Phase phase() const
    {
        return _phase;
    }
    Stage stage() const
    {
        return _stage;
    }
    Failure failure() const
    {
        return _failure;
    }
    Notice notice() const
    {
        return _notice;
    }
    /// The last one worth telling the user about.
    const ToolResult& toolResult() const
    {
        return _tool_result;
    }
    const char* toolNotice() const
    {
        return _tool_notice;
    }
    const std::string& question() const
    {
        return _question;
    }
    const std::string& answer() const
    {
        return _answer;
    }
    /// Changes whenever something worth drawing changed.
    uint32_t revision() const
    {
        return _revision;
    }

    // Diagnostics
    uint32_t turns() const
    {
        return _turns;
    }
    int firstEventMs() const
    {
        return _first_event_ms;
    }
    int firstAudioMs() const
    {
        return _first_audio_ms;
    }
    /// From releasing the key until the speaker was given the first sound.
    int firstSoundMs() const
    {
        return _first_sound_ms;
    }
    uint32_t releasedAt() const
    {
        return _released_at;
    }

private:
    LinkPort& _link;
    AudioPort& _audio;
    ToolDispatcher& _tools;

    Phase _phase     = Phase::Standby;
    Stage _stage     = Stage::Network;
    Failure _failure = Failure::None;
    Notice _notice   = Notice::None;
    ToolResult _tool_result;
    char _tool_notice[80] = {};
    Launch _launch;
    uint32_t _launch_at = 0;
    std::string _question;
    std::string _answer;
    uint32_t _revision = 0;
    bool _muted        = false;

    uint32_t _session       = 0;
    uint32_t _last_activity = 0;
    bool _link_lost         = false;  // while the rest of a complete reply plays

    // Current turn
    bool _talk_held       = false;
    bool _turn_open       = false;  // the server owes us a reply
    bool _speech_begun    = false;
    bool _speaker_on      = false;
    bool _awaiting_result = false;  // nothing heard yet since the tool result
    uint32_t _epoch       = 0;
    uint32_t _deadline    = 0;
    uint32_t _grace_until = 0;
    uint32_t _released_at = 0;
    uint32_t _turns       = 0;
    int _first_event_ms   = -1;
    int _first_audio_ms   = -1;
    int _first_sound_ms   = -1;

    void setPhase(Phase phase);
    void setNotice(Notice notice);
    void openSession();
    void startRecording(uint32_t now);
    void beginTurn();
    void awaitReply(uint32_t now);
    void abandonTurn(Notice notice, uint32_t now);
    void dropTurn();
    void completeTurn(uint32_t now);
    void becomeReady(uint32_t now);
    void fail(Failure failure, uint32_t now);
    void handle(const LiveEvent& event, uint32_t now);
    void handleTool(uint32_t session, uint32_t now);
    void answerTool(const ToolCall& call, const ToolResult& result, bool is_new);
    static bool reached(uint32_t now, uint32_t when)
    {
        return static_cast<int32_t>(now - when) >= 0;
    }
};

}  // namespace gemini
