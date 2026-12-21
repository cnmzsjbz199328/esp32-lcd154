/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Copied from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/live_messages.h.
 */
#pragma once
#include "tool_dispatcher.h"
#include <cstddef>
#include <cstdint>

namespace gemini {

/// 40 ms of 16 kHz audio per message.
inline constexpr std::size_t kSpeechChunkSamples = 640;
/// Large enough for one speech chunk and for any tool result. The setup message
/// is larger and goes out in fragments.
inline constexpr std::size_t kMessageBufferSize = 2048;
inline constexpr std::size_t kMaxTextBytes      = 160;

inline constexpr const char* kActivityStart = R"({"realtimeInput":{"activityStart":{}}})";
inline constexpr const char* kActivityEnd   = R"({"realtimeInput":{"activityEnd":{}}})";

/// Length of the whole setup message, or 0 if the model name is not valid.
std::size_t setupLength(const char* model);
/// Copies the part of the setup message that starts at `offset`, as much as
/// fits. Returns how much that was; 0 at the end. A part may end inside a UTF-8
/// character, which is fine for a fragment.
std::size_t copySetup(char* out, std::size_t capacity, const char* model, std::size_t offset);

// Each builder returns the message length, or 0 if it does not fit.
std::size_t buildSpeech(char* out, std::size_t capacity, const int16_t* samples, std::size_t count);
std::size_t buildText(char* out, std::size_t capacity, const char* text);
std::size_t buildToolResponse(char* out, std::size_t capacity, const char* id, const char* name,
                              const ToolResult& result);

enum class Failure : uint8_t {
    None,
    NoWifiConfig,
    WifiFailed,
    NoTime,
    NoMemory,
    NoInternet,
    Certificate,
    KeyRejected,
    AccessDenied,
    Quota,
    Model,
    SessionEnded,  // server closed an idle or expired session; simply reconnect
    ConnectionLost,
    Server,
    Protocol,
};

/// True when trying again by itself could help.
bool isTransient(Failure failure);

/// Maps a WebSocket close frame to a cause. Google does not use the close code
/// consistently (an invalid key arrives as 1007), so the text decides first.
Failure classifyClose(int code, const char* reason);
Failure classifyHttpStatus(int status);

bool isValidKey(const char* key);
bool isValidModel(const char* model);

}  // namespace gemini
