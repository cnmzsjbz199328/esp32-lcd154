/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/live_parser.h:
 * reply audio must be PCM16 at 24 kHz (rejected otherwise instead of being
 * played at the wrong speed), and idle() tells whether a WebSocket message
 * ended on a JSON message boundary.
 */
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace gemini {

struct ToolArg {
    enum Type : uint8_t { kNull, kBool, kNumber, kString, kComplex };
    char key[20]  = {};
    Type type     = kNull;
    bool boolean  = false;
    uint8_t text  = 0;  // kString: where it starts, see ToolCall::textOf()
    double number = 0;
};

struct ToolCall {
    static constexpr int kMaxArgs          = 3;
    static constexpr std::size_t kTextSize = 192;
    char id[64]                            = {};
    char name[32]                          = {};
    ToolArg args[kMaxArgs];
    uint8_t arg_count = 0;
    /// A name, id or argument did not fit, or args was not an object.
    bool malformed = false;
    /// Malformed only because a string argument was longer than any tool takes.
    bool too_long         = false;
    uint8_t text_size     = 0;
    char texts[kTextSize] = {};  // all string arguments, each with its '\0'

    const char* textOf(const ToolArg& arg) const
    {
        return texts + arg.text;
    }
    bool setText(ToolArg& arg, const char* text, std::size_t length)
    {
        if (text_size + length + 1 > kTextSize) return false;
        arg.type = ToolArg::kString;
        arg.text = text_size;
        std::memcpy(texts + text_size, text, length);
        texts[text_size + length] = '\0';
        text_size                 = static_cast<uint8_t>(text_size + length + 1);
        return true;
    }
};

class LiveListener {
public:
    virtual ~LiveListener() = default;
    virtual void onSetupComplete()
    {
    }
    virtual void onAudio(const int16_t* samples, std::size_t count)
    {
    }
    /// Text arrives in arbitrary pieces; a piece may end inside a UTF-8 sequence.
    virtual void onInputText(const char* text, std::size_t length)
    {
    }
    virtual void onOutputText(const char* text, std::size_t length)
    {
    }
    virtual void onToolCall(const ToolCall& call)
    {
    }
    virtual void onToolCancel(const char* id)
    {
    }
    virtual void onInterrupted()
    {
    }
    virtual void onTurnComplete(bool more_expected)
    {
    }
    virtual void onGoAway()
    {
    }
};

/**
 * @brief Streaming parser for BidiGenerateContentServerMessage JSON.
 *
 * One audio message can be far larger than the RAM this board can spare, so
 * nothing is ever buffered whole: bytes go in as they come off the socket and
 * base64 audio comes out decoded, a few samples at a time.
 */
class LiveParser {
public:
    explicit LiveParser(LiveListener& listener) : _listener(listener)
    {
    }

    /// The only reply audio format played: PCM16, mono, little endian.
    static constexpr int kAudioRate = 24000;

    void reset();
    /// Returns false once the stream is not valid JSON, or names an audio
    /// format other than kAudioRate PCM16; reset() to recover.
    bool feed(const char* data, std::size_t length);
    /// Between two JSON messages: where every WebSocket message has to end.
    bool idle() const
    {
        return _state == State::Value && _depth == 0;
    }
    /// The last failure was an audio format, not broken JSON.
    bool formatRejected() const
    {
        return _format_rejected;
    }

    /// True for "audio/pcm" with no rate or rate=24000, the only format played.
    static bool acceptsAudioMime(const char* mime);

private:
    enum class State : uint8_t { Value, FirstKey, Key, Colon, AfterValue, String, Literal, Failed };
    enum class Sink : uint8_t { Ignore, Scratch, Audio, InputText, OutputText };

    static constexpr int kMaxDepth = 24;
    static constexpr int kNoArgs   = -1;

    struct Level {
        char kind;
        uint8_t path_length;
    };

    LiveListener& _listener;
    State _state = State::Value;
    Sink _sink   = Sink::Ignore;
    Level _levels[kMaxDepth];
    int _depth           = 0;
    char _path[96]       = {};
    uint8_t _path_length = 0;
    bool _allow_close    = false;

    // Current string or literal
    bool _is_key          = false;
    bool _overflow        = false;
    uint8_t _escape       = 0;  // 0 none, 1 after backslash, 2..5 reading \uXXXX
    uint16_t _unicode     = 0;
    uint16_t _surrogate   = 0;
    uint8_t _scratch_size = 0;
    char _scratch[164]    = {};  // longer than any string argument a tool takes

    // Base64 audio
    uint32_t _bits        = 0;
    uint8_t _bit_count    = 0;
    bool _have_low_byte   = false;
    uint8_t _low_byte     = 0;
    uint8_t _sample_count = 0;
    int16_t _samples[96]  = {};

    // Message being assembled
    ToolCall _call;
    int _args_depth     = kNoArgs;
    bool _interrupted     = false;
    bool _turn_complete   = false;
    bool _more_expected   = false;
    bool _format_rejected = false;

    bool step(char c);
    bool fail();
    bool open(char kind);
    bool close(char kind);
    void beginString(bool is_key);
    bool stringChar(char c);
    void emitCodepoint(uint32_t codepoint);
    void emitChar(char c);
    bool endString();
    bool endLiteral();
    void audioChar(char c);
    void flushText();
    void flushAudio();
    void setPathKey();
    bool pathIs(const char* path) const;
    void valueString();
    void valueScalar(ToolArg::Type type, bool boolean, double number);
    ToolArg* newArg(ToolArg::Type type);
    void endMessage();
};

}  // namespace gemini
