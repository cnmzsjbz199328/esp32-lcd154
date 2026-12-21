/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/ports.h.
 */
#pragma once
#include "device_port.h"
#include "live_messages.h"
#include "live_parser.h"
#include <cstdint>

namespace gemini {

enum class Stage : uint8_t { Network, Clock, Tls, Setup };

struct LiveEvent {
    enum Type : uint8_t {
        StageChanged,
        Ready,
        InputSent,   // the recording has been delivered completely
        FirstAudio,  // sent again after a tool call
        InputText,
        OutputText,
        ToolPending,  // the next ToolRequest of this session is waiting
        TurnComplete,
        Closed,
    };
    Type type        = StageChanged;
    Stage stage      = Stage::Network;
    Failure failure  = Failure::None;
    bool more        = false;  // TurnComplete: the server announced further output
    uint8_t length   = 0;
    uint32_t session = 0;
    char text[44]    = {};
};

struct ToolRequest {
    uint32_t session = 0;
    bool cancel      = false;  // only call.id is meaningful
    ToolCall call;
};

/// The connection as the conversation sees it. No call blocks.
class LinkPort {
public:
    static constexpr uint32_t kDropAudio = 0;
    static constexpr uint32_t kHoldAudio = UINT32_MAX;

    virtual ~LinkPort()                           = default;
    virtual void connect(uint32_t session)        = 0;
    virtual void disconnect()                     = 0;
    virtual void beginSpeech(uint32_t ring_epoch) = 0;
    /// The whole recording is in the ring: send what is left, then end the turn.
    virtual void endSpeech()                                                    = 0;
    virtual void sendText(const char* text)                                     = 0;
    virtual void sendToolResult(const ToolCall& call, const ToolResult& result) = 0;
    /// This call will never be answered (nullptr: none of those still open),
    /// so reply audio must stop waiting for its result.
    virtual void releaseTool(const char* id) = 0;
    /// Ring epoch that reply audio goes to, or kDropAudio / kHoldAudio.
    virtual void playTo(uint32_t ring_epoch)    = 0;
    virtual bool nextEvent(LiveEvent& event)    = 0;
    virtual bool nextTool(ToolRequest& request) = 0;
};

/// Microphone and speaker. Only one of them is ever on.
class AudioPort {
public:
    virtual ~AudioPort() = default;
    /// Turns the microphone on; returns the ring epoch, or 0 on failure.
    virtual uint32_t startCapture()   = 0;
    virtual uint32_t captured() const = 0;  // samples kept so far
    virtual bool overflowed() const   = 0;
    /// Keeps everything spoken so far, then turns the microphone off.
    virtual void stopCapture() = 0;
    /// Turns the speaker on; returns the ring epoch, or 0 on failure.
    virtual uint32_t startPlayback() = 0;
    /// No more audio is coming: play what is left.
    virtual void finishPlayback() = 0;
    virtual bool playing() const  = 0;  // sound is coming out right now
    virtual bool finished() const = 0;  // everything has been played
    /// Drops all audio and turns both devices off.
    virtual void halt() = 0;
};

}  // namespace gemini
