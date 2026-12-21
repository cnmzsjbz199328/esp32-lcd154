/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/conversation.cpp:
 * the notice line is measured for this board's screen and font.
 */
#include "conversation.h"
#include "text_layout.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gemini {

namespace {

constexpr uint32_t kMinSpeechSamples = Conversation::kMinSpeechMs * Conversation::kSampleRate / 1000;
constexpr uint32_t kMaxSpeechSamples = Conversation::kMaxSpeechMs * Conversation::kSampleRate / 1000;
// What fits into the notice line of the 240 px screen in efontCN_14 (7/14 px glyphs).
constexpr int kNoticeWidth = 228;
constexpr GlyphWidths kNoticeGlyphs{7, 14};

}  // namespace

Conversation::Conversation(LinkPort& link, AudioPort& audio, ToolDispatcher& tools)
    : _link(link), _audio(audio), _tools(tools)
{
    // Grown once here, while memory is plentiful, and never again.
    _question.reserve(kMaxQuestion + sizeof(LiveEvent::text));
    _answer.reserve(kMaxAnswer + sizeof(LiveEvent::text));
}

void Conversation::setPhase(Phase phase)
{
    if (_phase == phase) return;
    _phase = phase;
    ++_revision;
}

void Conversation::setNotice(Notice notice)
{
    _notice = notice;
    ++_revision;
}

/* ------------------------------- Connection ------------------------------- */

void Conversation::connect(uint32_t now)
{
    dropTurn();
    touch(now);
    openSession();
}

void Conversation::openSession()
{
    _link_lost = false;
    _failure   = Failure::None;
    _stage     = Stage::Network;
    _tools.newSession();
    // Requests nobody will answer any more must not fill the short queue.
    ToolRequest stale;
    while (_link.nextTool(stale)) {
    }
    ++_session;
    if (_session == 0) _session = 1;
    _link.connect(_session);
    setPhase(Phase::Connecting);
    ++_revision;
}

void Conversation::standby()
{
    dropTurn();
    _talk_held = false;
    _link.disconnect();
    ++_session;  // whatever this one still reports is history
    setPhase(Phase::Standby);
}

void Conversation::becomeReady(uint32_t now)
{
    touch(now);
    if (_launch.app && !reached(_launch_at, now + kLaunchAfterReplyMs)) _launch_at = now + kLaunchAfterReplyMs;
    if (_link_lost) {
        fail(Failure::ConnectionLost, now);
        return;
    }
    setPhase(Phase::Ready);
    if (_talk_held) startRecording(now);
}

void Conversation::fail(Failure failure, uint32_t now)
{
    _link.disconnect();
    ++_session;  // discard late events and tools; only a user gesture opens another
    ToolRequest stale;
    while (_link.nextTool(stale)) {
    }
    _failure = failure;
    ++_revision;
    setPhase(Phase::Failed);
}

/* ---------------------------------- Turn ---------------------------------- */

void Conversation::pressTalk(uint32_t now)
{
    touch(now);
    if (_talk_held) return;
    switch (_phase) {
        case Phase::Standby:
        case Phase::Failed:
            connect(now);
            break;
        case Phase::Waiting:
        case Phase::Playing:
            cancel(now);
            if (_phase == Phase::Failed) connect(now);
            break;
        default:
            break;
    }
    // If there is no session yet, recording starts when it becomes ready and the
    // key is still down. Until then the screen does not ask for speech.
    _talk_held = true;
    if (_phase == Phase::Ready) startRecording(now);
}

void Conversation::startRecording(uint32_t now)
{
    _launch       = Launch();
    _speech_begun = false;
    _epoch        = _audio.startCapture();
    if (_epoch == 0) {
        _talk_held = false;
        setNotice(Notice::NoMicrophone);
        return;
    }
    touch(now);
    setNotice(Notice::None);
    setPhase(Phase::Recording);
}

void Conversation::beginTurn()
{
    _turn_open       = true;
    _awaiting_result = false;
    _grace_until     = 0;
    _first_event_ms  = -1;
    _first_audio_ms  = -1;
    _first_sound_ms  = -1;
    _question.clear();
    _answer.clear();
    _launch = Launch();
    _tools.beginTurn();
    _link.playTo(LinkPort::kHoldAudio);
    ++_revision;
}

void Conversation::awaitReply(uint32_t now)
{
    _released_at = now;
    _deadline    = now + kReplyTimeoutMs;
    setPhase(Phase::Waiting);
}

void Conversation::releaseTalk(uint32_t now)
{
    _talk_held = false;
    if (_phase != Phase::Recording) return;
    touch(now);
    _audio.stopCapture();
    if (_audio.overflowed()) {
        abandonTurn(Notice::TooSlow, now);
        return;
    }
    if (!_speech_begun) {
        if (_audio.captured() < kMinSpeechSamples) {
            // Nothing has been sent, so the session is untouched.
            _audio.halt();
            setNotice(Notice::TooShort);
            setPhase(Phase::Ready);
            return;
        }
        beginTurn();
        _link.beginSpeech(_epoch);
        _speech_begun = true;
    }
    _link.endSpeech();
    awaitReply(now);
}

bool Conversation::sendText(const char* text, uint32_t now)
{
    if (_phase != Phase::Ready || !*text) return false;
    touch(now);
    setNotice(Notice::None);
    beginTurn();
    _question = text;
    _link.sendText(text);
    awaitReply(now);
    return true;
}

void Conversation::dropTurn()
{
    _link.playTo(LinkPort::kDropAudio);
    _tools.endTurn();
    _link.releaseTool(nullptr);  // a call left open now is never answered
    _audio.halt();
    _turn_open    = false;
    _speaker_on   = false;
    _speech_begun = false;
    _launch       = Launch();
}

void Conversation::abandonTurn(Notice notice, uint32_t now)
{
    const bool server_is_clean = !_turn_open;
    dropTurn();
    setNotice(notice);
    _talk_held = false;
    touch(now);
    if (server_is_clean && !_link_lost) {
        setPhase(Phase::Ready);
    } else {
        fail(Failure::SessionEnded, now);
    }
}

bool Conversation::cancel(uint32_t now)
{
    switch (_phase) {
        case Phase::Recording:
        case Phase::Waiting:
        case Phase::Playing:
            abandonTurn(Notice::Cancelled, now);
            return true;
        default:
            return dropLaunch();
    }
}

bool Conversation::pick(int index, uint32_t now)
{
    if (!_tools.pick(index, _launch)) return false;
    // Chosen just now: no time to change one's mind is needed, only a moment
    // to see what opens.
    _launch_at = now + kLaunchAfterReplyMs;
    touch(now);
    ++_revision;
    return true;
}

bool Conversation::dismissChoices()
{
    if (!_tools.choices()) return false;
    _tools.dropChoices();
    ++_revision;
    return true;
}

bool Conversation::dropLaunch()
{
    if (!_launch.app) return false;
    _launch = Launch();
    setNotice(Notice::Cancelled);
    return true;
}

void Conversation::completeTurn(uint32_t now)
{
    _turn_open   = false;
    _grace_until = 0;
    _tools.endTurn();
    // E.g. a scan still running when the grace runs out: its job is given up.
    _link.releaseTool(nullptr);
    ++_turns;
    ++_revision;
    if (_speaker_on) {
        _audio.finishPlayback();
    } else {
        _link.playTo(LinkPort::kDropAudio);
        becomeReady(now);
    }
}

/* --------------------------------- Events --------------------------------- */

void Conversation::handleTool(uint32_t session, uint32_t now)
{
    // Requests of an abandoned session may still be in front of ours.
    ToolRequest request;
    do {
        if (!_link.nextTool(request)) return;
    } while (request.session != session);

    if (request.cancel) {
        _tools.cancel(request.call.id);
        return;
    }
    if (!_tools.accepts(request.call)) {
        // Stale, cancelled, a repeat or outside a turn: nothing runs, so the
        // reply being played stays. Unless the running job for this id still
        // answers it, no result will come and the link must stop waiting.
        if (!_tools.answering(request.call.id)) _link.releaseTool(request.call.id);
        return;
    }
    // Anything said before the tool ran cannot know its outcome.
    if (_speaker_on) {
        _audio.halt();
        _speaker_on = false;
    }
    _link.playTo(LinkPort::kHoldAudio);
    _answer.clear();

    ToolResult result;
    const auto outcome = _tools.handle(request.call, result);  // never Dropped after accepts()
    _awaiting_result   = true;
    setPhase(Phase::Waiting);
    if (outcome == ToolDispatcher::Outcome::Started) {
        setNotice(Notice::Working);
        return;
    }
    answerTool(request.call, result, outcome == ToolDispatcher::Outcome::Executed);
    if (_tools.takeLaunch(_launch)) _launch_at = now + kLaunchDelayMs;
}

void Conversation::answerTool(const ToolCall& call, const ToolResult& result, bool is_new)
{
    _link.sendToolResult(call, result);
    if (!is_new) return;
    // A successful change stays on screen even if a later call changes nothing.
    if (_notice == Notice::Tool && _tool_result.changed && !result.changed) {
        ++_revision;
        return;
    }
    char text[sizeof(_tool_notice)];
    describeTool(call.name, result, text, sizeof(text));
    const std::size_t shown = std::strlen(_tool_notice);
    if (_notice == Notice::Tool && _tool_result.changed && shown + 2 < sizeof(_tool_notice)) {
        // Two changes in one turn: show both, if there is room for them.
        char both[sizeof(_tool_notice)];
        const int length = std::snprintf(both, sizeof(both), "%s  %s", _tool_notice, text);
        if (length < static_cast<int>(sizeof(both)) && textWidth(both, kNoticeGlyphs) <= kNoticeWidth) std::strcpy(text, both);
    }
    std::strcpy(_tool_notice, text);
    _tool_result = result;
    setNotice(Notice::Tool);
}

void Conversation::handle(const LiveEvent& event, uint32_t now)
{
    if (event.session != _session) return;

    if (event.type == LiveEvent::Closed) {
        const bool lost_turn = _turn_open || _phase == Phase::Recording;
        if (_phase == Phase::Playing && !_turn_open) {
            _link_lost = true;  // the reply is complete, let it finish
            return;
        }
        if (lost_turn) {
            dropTurn();
            _talk_held = false;
            setNotice(Notice::TurnLost);
        }
        fail(event.failure == Failure::None ? Failure::ConnectionLost : event.failure, now);
        return;
    }

    switch (event.type) {
        case LiveEvent::StageChanged:
            _stage = event.stage;
            ++_revision;
            return;
        case LiveEvent::Ready:
            becomeReady(now);
            return;
        default:
            break;
    }
    if (!_turn_open) {
        // No call is answered outside a turn, but it must still leave the queue
        // (or the next turn would run it) and release the link's barrier.
        if (event.type == LiveEvent::ToolPending) handleTool(event.session, now);
        return;
    }

    _deadline = now + kReplyTimeoutMs;
    if (_first_event_ms < 0 && (_phase == Phase::Waiting || _phase == Phase::Playing) &&
        event.type != LiveEvent::InputSent) {
        _first_event_ms = static_cast<int>(now - _released_at);
    }

    switch (event.type) {
        case LiveEvent::InputText:
            _question.append(event.text, event.length);
            trimFrontUtf8(_question, kMaxQuestion);
            ++_revision;
            break;
        case LiveEvent::OutputText:
            _awaiting_result = false;
            _answer.append(event.text, event.length);
            trimFrontUtf8(_answer, kMaxAnswer);
            ++_revision;
            break;
        case LiveEvent::FirstAudio:
            _awaiting_result = false;
            if (_first_audio_ms < 0) _first_audio_ms = static_cast<int>(now - _released_at);
            if (_speaker_on) break;
            if (!_muted) {
                const uint32_t epoch = _audio.startPlayback();
                if (epoch != 0) {
                    _speaker_on = true;
                    _link.playTo(epoch);
                    break;
                }
                setNotice(Notice::NoSpeaker);
            }
            _link.playTo(LinkPort::kDropAudio);
            break;
        case LiveEvent::ToolPending:
            handleTool(event.session, now);
            break;
        case LiveEvent::TurnComplete:
            if (event.more) break;
            if (_awaiting_result) {
                // Completes the part before the tool call; the answer follows.
                _grace_until = std::max<uint32_t>(1, now + kToolGraceMs);
            } else {
                completeTurn(now);
            }
            break;
        default:
            break;
    }
}

void Conversation::update(uint32_t now)
{
    LiveEvent event;
    while (_link.nextEvent(event)) handle(event, now);

    ToolCall call;
    ToolResult result;
    if (_tools.finishJob(call, result)) {
        answerTool(call, result, true);
        _deadline = now + kReplyTimeoutMs;
        if (_grace_until != 0) _grace_until = std::max<uint32_t>(1, now + kToolGraceMs);
    }

    switch (_phase) {
        case Phase::Connecting:
            break;

        case Phase::Ready:
            if (reached(now, _last_activity + kIdleTimeoutMs)) standby();
            break;

        case Phase::Recording: {
            const uint32_t captured = _audio.captured();
            if (_audio.overflowed()) {
                abandonTurn(Notice::TooSlow, now);
            } else if (captured >= kMaxSpeechSamples) {
                releaseTalk(now);
                if (_phase == Phase::Waiting) setNotice(Notice::MaxLength);
            } else if (!_speech_begun && captured >= kMinSpeechSamples) {
                beginTurn();
                _link.beginSpeech(_epoch);
                _speech_begun = true;
            }
            break;
        }

        case Phase::Waiting:
        case Phase::Playing:
            if (_speaker_on && _audio.finished()) {
                _audio.halt();
                _speaker_on = false;
                _link.playTo(LinkPort::kDropAudio);
                becomeReady(now);
                break;
            }
            if (_speaker_on && _audio.playing()) {
                _deadline = now + kReplyTimeoutMs;
                if (_first_sound_ms < 0) _first_sound_ms = static_cast<int>(now - _released_at);
                setPhase(Phase::Playing);
            }
            if (_turn_open && _grace_until != 0 && reached(now, _grace_until)) {
                completeTurn(now);
            } else if (_turn_open && reached(now, _deadline)) {
                abandonTurn(Notice::TimedOut, now);
            }
            break;

        default:
            break;
    }
}

}  // namespace gemini
