/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c main/apps/app_gemini/core/live_parser.cpp:
 * checks inlineData.mimeType of reply audio.
 */
#include "live_parser.h"
#include <cstdlib>
#include <cstring>

namespace gemini {

namespace {

constexpr const char* kCallPath = "toolCall.functionCalls";
constexpr const char* kArgsPath = "toolCall.functionCalls.args";

bool isSpace(char c)
{
    return c == ' ' || c == '\n' || c == '\r' || c == '\t';
}

int hexValue(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

int base64Value(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

template <std::size_t N>
bool copyText(char (&out)[N], const char* text, std::size_t length, bool overflow)
{
    if (overflow || length >= N) return false;
    std::memcpy(out, text, length);
    out[length] = '\0';
    return true;
}

}  // namespace

void LiveParser::reset()
{
    _state         = State::Value;
    _depth         = 0;
    _path_length   = 0;
    _path[0]       = '\0';
    _escape        = 0;
    _surrogate     = 0;
    _args_depth    = kNoArgs;
    _interrupted   = false;
    _turn_complete = false;
    _more_expected   = false;
    _allow_close     = false;
    _format_rejected = false;
}

bool LiveParser::acceptsAudioMime(const char* mime)
{
    // "audio/pcm", optionally followed by parameters such as ";rate=24000".
    static constexpr const char kType[] = "audio/pcm";
    const std::size_t type_length       = sizeof(kType) - 1;
    for (std::size_t i = 0; i < type_length; ++i) {
        const char c = mime[i] >= 'A' && mime[i] <= 'Z' ? static_cast<char>(mime[i] + 32) : mime[i];
        if (c != kType[i]) return false;
    }
    const char* rest = mime + type_length;
    while (*rest) {
        if (*rest != ';') return false;
        ++rest;
        while (*rest == ' ') ++rest;
        const char* end = std::strchr(rest, ';');
        const std::size_t length = end ? static_cast<std::size_t>(end - rest) : std::strlen(rest);
        if (length >= 5 && std::strncmp(rest, "rate=", 5) == 0) {
            char* number_end = nullptr;
            const long rate  = std::strtol(rest + 5, &number_end, 10);
            if (number_end != rest + length || rate != kAudioRate) return false;
        }
        rest += length;
    }
    return true;
}

bool LiveParser::feed(const char* data, std::size_t length)
{
    for (std::size_t i = 0; i < length; ++i) {
        if (!step(data[i])) return fail();
    }
    return true;
}

bool LiveParser::fail()
{
    _state = State::Failed;
    return false;
}

bool LiveParser::step(char c)
{
    switch (_state) {
        case State::String:
            return stringChar(c);

        case State::Literal:
            if (c == ',' || c == '}' || c == ']' || isSpace(c)) {
                if (!endLiteral()) return false;
                return step(c);
            }
            if (_scratch_size >= sizeof(_scratch) - 1) return false;
            _scratch[_scratch_size++] = c;
            return true;

        case State::Value:
            if (isSpace(c)) return true;
            if (_depth == 0 && c != '{') return false;
            if (c == '{' || c == '[') return open(c);
            if (c == ']' && _allow_close) return close('[');
            _allow_close = false;
            if (c == '"') {
                beginString(false);
                return true;
            }
            _state        = State::Literal;
            _scratch[0]   = c;
            _scratch_size = 1;
            return true;

        case State::FirstKey:
            if (c == '}') return close('{');
            [[fallthrough]];
        case State::Key:
            if (isSpace(c)) return true;
            if (c != '"') return false;
            beginString(true);
            return true;

        case State::Colon:
            if (isSpace(c)) return true;
            if (c != ':') return false;
            _state       = State::Value;
            _allow_close = false;
            return true;

        case State::AfterValue:
            if (isSpace(c)) return true;
            if (c == '}') return close('{');
            if (c == ']') return close('[');
            if (c != ',') return false;
            _state       = _levels[_depth - 1].kind == '{' ? State::Key : State::Value;
            _allow_close = false;
            return true;

        case State::Failed:
            break;
    }
    return false;
}

bool LiveParser::open(char kind)
{
    if (_depth >= kMaxDepth) return false;

    if (_args_depth != kNoArgs) {
        // A nested value inside args: none of our tools take one.
        if (_depth == _args_depth) newArg(ToolArg::kComplex);
    } else if (pathIs(kArgsPath)) {
        if (kind == '{') {
            _args_depth = _depth + 1;
        } else {
            _call.malformed = true;
        }
    } else if (kind == '{' && pathIs(kCallPath)) {
        _call = ToolCall();
    }

    _levels[_depth++] = {kind, _path_length};
    _state            = kind == '{' ? State::FirstKey : State::Value;
    _allow_close      = kind == '[';
    return true;
}

bool LiveParser::close(char kind)
{
    if (_depth == 0 || _levels[_depth - 1].kind != kind) return false;
    --_depth;
    _path_length        = _levels[_depth].path_length;
    _path[_path_length] = '\0';

    if (_args_depth != kNoArgs) {
        if (_depth < _args_depth) _args_depth = kNoArgs;
    } else if (kind == '{') {
        if (pathIs(kCallPath)) {
            if (_call.id[0] == '\0' || _call.name[0] == '\0') _call.malformed = true;
            _listener.onToolCall(_call);
        } else if (pathIs("setupComplete")) {
            _listener.onSetupComplete();
        } else if (pathIs("goAway")) {
            _listener.onGoAway();
        }
    }

    if (_depth == 0) {
        endMessage();
        _state = State::Value;
    } else {
        _state = State::AfterValue;
    }
    return true;
}

void LiveParser::endMessage()
{
    if (_interrupted) _listener.onInterrupted();
    if (_turn_complete) _listener.onTurnComplete(_more_expected);
    _interrupted = _turn_complete = _more_expected = false;
}

void LiveParser::beginString(bool is_key)
{
    _state        = State::String;
    _is_key       = is_key;
    _overflow     = false;
    _escape       = 0;
    _surrogate    = 0;
    _scratch_size = 0;
    _sink         = Sink::Scratch;
    if (is_key || _args_depth != kNoArgs) return;

    if (pathIs("serverContent.modelTurn.parts.inlineData.data")) {
        _sink          = Sink::Audio;
        _bits          = 0;
        _bit_count     = 0;
        _have_low_byte = false;
        _sample_count  = 0;
    } else if (pathIs("serverContent.outputTranscription.text")) {
        _sink = Sink::OutputText;
    } else if (pathIs("serverContent.inputTranscription.text")) {
        _sink = Sink::InputText;
    }
}

bool LiveParser::stringChar(char c)
{
    if (_escape == 0) {
        if (c == '"') return endString();
        if (c == '\\') {
            _escape = 1;
        } else {
            emitChar(c);
        }
        return true;
    }

    if (_escape == 1) {
        _escape = 0;
        switch (c) {
            case 'n':
                emitChar('\n');
                return true;
            case 't':
                emitChar('\t');
                return true;
            case 'r':
                emitChar('\r');
                return true;
            case 'b':
            case 'f':
                return true;
            case '"':
            case '\\':
            case '/':
                emitChar(c);
                return true;
            case 'u':
                _escape  = 2;
                _unicode = 0;
                return true;
            default:
                return false;
        }
    }

    const int digit = hexValue(c);
    if (digit < 0) return false;
    _unicode = static_cast<uint16_t>(_unicode << 4 | digit);
    if (++_escape < 6) return true;
    _escape = 0;

    if (_unicode >= 0xD800 && _unicode < 0xDC00) {
        _surrogate = _unicode;
    } else if (_unicode >= 0xDC00 && _unicode < 0xE000) {
        if (_surrogate) emitCodepoint(0x10000 + ((_surrogate - 0xD800u) << 10) + (_unicode - 0xDC00u));
        _surrogate = 0;
    } else {
        emitCodepoint(_unicode);
    }
    return true;
}

void LiveParser::emitCodepoint(uint32_t cp)
{
    if (cp < 0x80) {
        emitChar(static_cast<char>(cp));
        return;
    }
    if (cp < 0x800) {
        emitChar(static_cast<char>(0xC0 | cp >> 6));
    } else if (cp < 0x10000) {
        emitChar(static_cast<char>(0xE0 | cp >> 12));
        emitChar(static_cast<char>(0x80 | (cp >> 6 & 0x3F)));
    } else {
        emitChar(static_cast<char>(0xF0 | cp >> 18));
        emitChar(static_cast<char>(0x80 | (cp >> 12 & 0x3F)));
        emitChar(static_cast<char>(0x80 | (cp >> 6 & 0x3F)));
    }
    emitChar(static_cast<char>(0x80 | (cp & 0x3F)));
}

void LiveParser::emitChar(char c)
{
    if (_sink == Sink::Audio) {
        audioChar(c);
        return;
    }
    if (_scratch_size >= sizeof(_scratch) - 1) {
        if (_sink == Sink::Scratch) {
            _overflow = true;
            return;
        }
        flushText();
    }
    _scratch[_scratch_size++] = c;
}

void LiveParser::flushText()
{
    if (_scratch_size == 0) return;
    if (_sink == Sink::OutputText) _listener.onOutputText(_scratch, _scratch_size);
    if (_sink == Sink::InputText) _listener.onInputText(_scratch, _scratch_size);
    _scratch_size = 0;
}

void LiveParser::audioChar(char c)
{
    const int value = base64Value(c);
    if (value < 0) return;  // '=' padding
    _bits = _bits << 6 | static_cast<uint32_t>(value);
    _bit_count += 6;
    if (_bit_count < 8) return;
    _bit_count -= 8;
    const auto byte = static_cast<uint8_t>(_bits >> _bit_count);
    if (!_have_low_byte) {
        _low_byte      = byte;
        _have_low_byte = true;
        return;
    }
    _have_low_byte            = false;
    _samples[_sample_count++] = static_cast<int16_t>(byte << 8 | _low_byte);
    if (_sample_count == sizeof(_samples) / sizeof(_samples[0])) flushAudio();
}

void LiveParser::flushAudio()
{
    if (_sample_count) _listener.onAudio(_samples, _sample_count);
    _sample_count = 0;
}

bool LiveParser::endString()
{
    if (_is_key) {
        setPathKey();
        _state = State::Colon;
        return true;
    }
    _state = State::AfterValue;
    if (_depth == 0) return false;
    switch (_sink) {
        case Sink::Audio:
            flushAudio();
            break;
        case Sink::InputText:
        case Sink::OutputText:
            flushText();
            break;
        default:
            _scratch[_scratch_size] = '\0';
            valueString();
            if (_format_rejected) return false;
            break;
    }
    return true;
}

void LiveParser::setPathKey()
{
    _scratch[_scratch_size] = '\0';
    const std::size_t base  = _levels[_depth - 1].path_length;
    std::size_t length      = base;
    const bool dotted       = std::memchr(_scratch, '.', _scratch_size) != nullptr;
    if (_overflow || dotted || base + 1 + _scratch_size >= sizeof(_path)) {
        // Unknown on purpose: must never compare equal to a path we act on.
        if (length + 1 < sizeof(_path)) _path[length++] = '?';
    } else {
        if (length) _path[length++] = '.';
        std::memcpy(_path + length, _scratch, _scratch_size);
        length += _scratch_size;
    }
    _path[length] = '\0';
    _path_length  = static_cast<uint8_t>(length);
}

bool LiveParser::pathIs(const char* path) const
{
    return std::strcmp(_path, path) == 0;
}

ToolArg* LiveParser::newArg(ToolArg::Type type)
{
    if (_call.arg_count >= ToolCall::kMaxArgs) {
        _call.malformed = true;
        return nullptr;
    }
    ToolArg& arg    = _call.args[_call.arg_count++];
    arg             = ToolArg();
    arg.type        = type;
    const char* key = std::strrchr(_path, '.');
    key             = key ? key + 1 : _path;
    // setPathKey() marks a name it could not represent with a trailing '?'.
    if (_path[_path_length - 1] == '?' || !copyText(arg.key, key, std::strlen(key), false)) _call.malformed = true;
    return &arg;
}

void LiveParser::valueString()
{
    if (_args_depth != kNoArgs) {
        if (_depth != _args_depth) return;
        ToolArg* arg = newArg(ToolArg::kString);
        if (arg && (_overflow || !_call.setText(*arg, _scratch, _scratch_size))) {
            _call.malformed = _call.too_long = true;
        }
    } else if (pathIs("toolCall.functionCalls.id")) {
        if (!copyText(_call.id, _scratch, _scratch_size, _overflow)) _call.malformed = true;
    } else if (pathIs("toolCall.functionCalls.name")) {
        if (!copyText(_call.name, _scratch, _scratch_size, _overflow)) _call.malformed = true;
    } else if (pathIs(kArgsPath)) {
        _call.malformed = true;
    } else if (pathIs("toolCallCancellation.ids")) {
        if (!_overflow) _listener.onToolCancel(_scratch);
    } else if (pathIs("serverContent.interactionStatus")) {
        _more_expected = std::strcmp(_scratch, "IN_PROGRESS") == 0;
    } else if (pathIs("serverContent.modelTurn.parts.inlineData.mimeType")) {
        if (_overflow || !acceptsAudioMime(_scratch)) _format_rejected = true;
    }
}

bool LiveParser::endLiteral()
{
    _scratch[_scratch_size] = '\0';
    _state                  = State::AfterValue;
    if (std::strcmp(_scratch, "true") == 0) {
        valueScalar(ToolArg::kBool, true, 0);
    } else if (std::strcmp(_scratch, "false") == 0) {
        valueScalar(ToolArg::kBool, false, 0);
    } else if (std::strcmp(_scratch, "null") == 0) {
        valueScalar(ToolArg::kNull, false, 0);
    } else {
        // JSON numbers only: strtod alone would also take nan, inf and hex.
        if (std::strspn(_scratch, "0123456789+-.eE") != _scratch_size) return false;
        char* end           = nullptr;
        const double number = std::strtod(_scratch, &end);
        if (end != _scratch + _scratch_size) return false;
        valueScalar(ToolArg::kNumber, false, number);
    }
    return true;
}

void LiveParser::valueScalar(ToolArg::Type type, bool boolean, double number)
{
    if (_args_depth != kNoArgs) {
        if (_depth != _args_depth) return;
        if (ToolArg* arg = newArg(type)) {
            arg->boolean = boolean;
            arg->number  = number;
        }
    } else if (pathIs(kArgsPath)) {
        if (type != ToolArg::kNull) _call.malformed = true;
    } else if (type == ToolArg::kBool && boolean) {
        if (pathIs("serverContent.turnComplete")) _turn_complete = true;
        if (pathIs("serverContent.interrupted")) _interrupted = true;
    }
}

}  // namespace gemini
