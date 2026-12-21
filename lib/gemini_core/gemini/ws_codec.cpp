#include "ws_codec.h"
#include <cstdio>
#include <cstring>

namespace gemini {
namespace ws {

namespace {

uint32_t rotate(uint32_t value, int bits)
{
    return value << bits | value >> (32 - bits);
}

bool equalsIgnoreCase(const char* a, const char* b, std::size_t length)
{
    for (std::size_t i = 0; i < length; ++i) {
        char x = a[i], y = b[i];
        if (x >= 'A' && x <= 'Z') x = static_cast<char>(x + 32);
        if (y >= 'A' && y <= 'Z') y = static_cast<char>(y + 32);
        if (x != y) return false;
    }
    return true;
}

/// True if the comma separated list `value` holds `token`, case ignored.
bool hasToken(const char* value, const char* token)
{
    const std::size_t length = std::strlen(token);
    while (*value) {
        while (*value == ' ' || *value == '\t' || *value == ',') ++value;
        const char* end = value;
        while (*end && *end != ',') ++end;
        const char* last = end;
        while (last > value && (last[-1] == ' ' || last[-1] == '\t')) --last;
        if (static_cast<std::size_t>(last - value) == length && equalsIgnoreCase(value, token, length)) return true;
        value = end;
    }
    return false;
}

}  // namespace

/* --------------------------------- SHA-1 ---------------------------------- */

void sha1(const uint8_t* data, std::size_t length, uint8_t out[20])
{
    uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0};
    const uint64_t bits = static_cast<uint64_t>(length) * 8;
    uint8_t block[64];
    std::size_t done = 0;
    bool padded = false, length_written = false;
    while (!length_written) {
        std::size_t fill = 0;
        if (done < length) {
            fill = length - done < 64 ? length - done : 64;
            std::memcpy(block, data + done, fill);
            done += fill;
        }
        if (fill < 64) {
            std::memset(block + fill, 0, 64 - fill);
            if (!padded) {
                block[fill] = 0x80;
                padded      = true;
                ++fill;
            }
            if (fill <= 56) {
                for (int i = 0; i < 8; ++i) block[63 - i] = static_cast<uint8_t>(bits >> (8 * i));
                length_written = true;
            }
        }

        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            w[i] = static_cast<uint32_t>(block[4 * i]) << 24 | static_cast<uint32_t>(block[4 * i + 1]) << 16 |
                   static_cast<uint32_t>(block[4 * i + 2]) << 8 | block[4 * i + 3];
        }
        for (int i = 16; i < 80; ++i) w[i] = rotate(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) {
                f = (b & c) | (~b & d);
                k = 0x5A827999;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDC;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6;
            }
            const uint32_t t = rotate(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotate(b, 30);
            b = a;
            a = t;
        }
        h[0] += a;
        h[1] += b;
        h[2] += c;
        h[3] += d;
        h[4] += e;
    }
    for (int i = 0; i < 5; ++i) {
        out[4 * i]     = static_cast<uint8_t>(h[i] >> 24);
        out[4 * i + 1] = static_cast<uint8_t>(h[i] >> 16);
        out[4 * i + 2] = static_cast<uint8_t>(h[i] >> 8);
        out[4 * i + 3] = static_cast<uint8_t>(h[i]);
    }
}

std::size_t base64(const uint8_t* data, std::size_t length, char* out, std::size_t capacity)
{
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const std::size_t needed          = (length + 2) / 3 * 4;
    if (capacity < needed + 1) return 0;
    std::size_t used = 0;
    for (std::size_t i = 0; i < length; i += 3) {
        const std::size_t left = length - i;
        const uint32_t block   = static_cast<uint32_t>(data[i]) << 16 | (left > 1 ? data[i + 1] << 8 : 0) |
                               (left > 2 ? data[i + 2] : 0);
        out[used++] = kAlphabet[block >> 18];
        out[used++] = kAlphabet[block >> 12 & 63];
        out[used++] = left > 1 ? kAlphabet[block >> 6 & 63] : '=';
        out[used++] = left > 2 ? kAlphabet[block & 63] : '=';
    }
    out[used] = '\0';
    return used;
}

void makeHandshakeKey(const uint8_t nonce[16], HandshakeKey& out)
{
    static constexpr char kGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    base64(nonce, 16, out.key, sizeof(out.key));
    char joined[24 + sizeof(kGuid)];
    std::memcpy(joined, out.key, 24);
    std::memcpy(joined + 24, kGuid, sizeof(kGuid));
    uint8_t digest[20];
    sha1(reinterpret_cast<const uint8_t*>(joined), 24 + sizeof(kGuid) - 1, digest);
    base64(digest, sizeof(digest), out.accept, sizeof(out.accept));
}

std::size_t buildUpgradeRequest(char* out, std::size_t capacity, const char* host, const char* path,
                                const char* key, const char* user_agent, const char* extra_header)
{
    const int length = std::snprintf(out, capacity,
                                     "GET %s HTTP/1.1\r\n"
                                     "Host: %s\r\n"
                                     "Upgrade: websocket\r\n"
                                     "Connection: Upgrade\r\n"
                                     "Sec-WebSocket-Key: %s\r\n"
                                     "Sec-WebSocket-Version: 13\r\n"
                                     "User-Agent: %s\r\n"
                                     "%s%s"
                                     "\r\n",
                                     path, host, key, user_agent, extra_header ? extra_header : "",
                                     extra_header ? "\r\n" : "");
    if (length < 0 || static_cast<std::size_t>(length) >= capacity) {
        if (capacity) std::memset(out, 0, capacity);
        return 0;
    }
    return static_cast<std::size_t>(length);
}

/* ---------------------------- Upgrade response ---------------------------- */

UpgradeReader::State UpgradeReader::feed(const uint8_t* data, std::size_t length, std::size_t& consumed)
{
    consumed = 0;
    while (_state == State::Incomplete && consumed < length) {
        const char c = static_cast<char>(data[consumed++]);
        if (++_total > kMaxHeaderBytes) {
            _state = State::Invalid;
            break;
        }
        if (c == '\n') {
            endLine();
            _last_was_cr = false;
            continue;
        }
        if (_last_was_cr) {  // a lone CR inside a line
            _state = State::Invalid;
            break;
        }
        if (c == '\r') {
            _last_was_cr = true;
            continue;
        }
        if (_length + 1 < sizeof(_line)) {
            _line[_length++] = c;
        } else {
            _line_overflow = true;
        }
    }
    return _state;
}

void UpgradeReader::endLine()
{
    _line[_length] = '\0';
    const std::size_t length = _length;
    const bool overflow      = _line_overflow;
    _length                  = 0;
    _line_overflow           = false;

    if (_first_line) {
        _first_line = false;
        // "HTTP/1.1 101 Switching Protocols"
        if (length < 12 || std::strncmp(_line, "HTTP/1.", 7) != 0 || _line[8] != ' ') {
            _state = State::Invalid;
            return;
        }
        int status = 0;
        for (int i = 9; i < 12; ++i) {
            if (_line[i] < '0' || _line[i] > '9') {
                _state = State::Invalid;
                return;
            }
            status = status * 10 + (_line[i] - '0');
        }
        if (length > 12 && _line[12] != ' ') {
            _state = State::Invalid;
            return;
        }
        _status = status;
        return;
    }

    if (length == 0) {  // end of the header
        if (_status != 101) {
            _state = State::Refused;
        } else {
            _state = _upgrade_ok && _connection_ok && _accept_ok ? State::Accepted : State::Invalid;
        }
        return;
    }
    if (overflow) return;  // nothing we look at is this long

    const char* colon = std::strchr(_line, ':');
    if (!colon) return;
    const std::size_t name_length = static_cast<std::size_t>(colon - _line);
    const char* value             = colon + 1;
    while (*value == ' ' || *value == '\t') ++value;
    char* end = _line + length;
    while (end > value && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';

    auto named = [&](const char* name) {
        return std::strlen(name) == name_length && equalsIgnoreCase(_line, name, name_length);
    };
    if (named("upgrade")) {
        _upgrade_ok = hasToken(value, "websocket");
    } else if (named("connection")) {
        _connection_ok = hasToken(value, "upgrade");
    } else if (named("sec-websocket-accept")) {
        _accept_ok = std::strcmp(value, _expected) == 0;
    }
}

/* --------------------------------- Frames --------------------------------- */

std::size_t encodeHeader(uint8_t* out, uint8_t opcode, bool fin, uint64_t payload_length, const uint8_t mask[4])
{
    std::size_t used = 0;
    out[used++]      = static_cast<uint8_t>((fin ? 0x80 : 0) | (opcode & 0x0F));
    if (payload_length < 126) {
        out[used++] = static_cast<uint8_t>(0x80 | payload_length);
    } else if (payload_length <= 0xFFFF) {
        out[used++] = 0x80 | 126;
        out[used++] = static_cast<uint8_t>(payload_length >> 8);
        out[used++] = static_cast<uint8_t>(payload_length);
    } else {
        out[used++] = 0x80 | 127;
        for (int i = 7; i >= 0; --i) out[used++] = static_cast<uint8_t>(payload_length >> (8 * i));
    }
    std::memcpy(out + used, mask, 4);
    return used + 4;
}

void applyMask(uint8_t* data, std::size_t length, const uint8_t mask[4], uint64_t offset)
{
    for (std::size_t i = 0; i < length; ++i) data[i] ^= mask[(offset + i) & 3];
}

void FrameReader::reset()
{
    _stage        = Stage::Header;
    _error        = Error::None;
    _header_have  = 0;
    _length_bytes = 0;
    _length_have  = 0;
    _length       = 0;
    _left         = 0;
    _opcode       = 0;
    _fin          = false;
    _in_message   = false;
    _closed       = false;
    _message      = 0;
    _control_have = 0;
}

bool FrameReader::fail(Error error)
{
    _error = error;
    return false;
}

bool FrameReader::feed(const uint8_t* data, std::size_t length)
{
    if (_error != Error::None) return false;
    std::size_t i = 0;
    while (i < length) {
        if (_closed) return fail(Error::Closed);
        switch (_stage) {
            case Stage::Header: {
                _header[_header_have++] = data[i++];
                if (_header_have < 2) break;
                _header_have   = 0;
                _fin           = _header[0] & 0x80;
                _opcode        = _header[0] & 0x0F;
                const int size = _header[1] & 0x7F;
                if (_header[0] & 0x70) return fail(Error::Reserved);
                if (_header[1] & 0x80) return fail(Error::Masked);
                const bool control = _opcode & 0x08;
                if (control) {
                    if (_opcode != kClose && _opcode != kPing && _opcode != kPong) return fail(Error::UnknownOpcode);
                    if (!_fin || size > 125) return fail(Error::BadControl);
                } else if (_opcode == kContinuation) {
                    if (!_in_message) return fail(Error::BadContinuation);
                } else if (_opcode == kText || _opcode == kBinary) {
                    if (_in_message) return fail(Error::BadContinuation);
                } else {
                    return fail(Error::UnknownOpcode);
                }
                if (size < 126) {
                    _length = static_cast<uint64_t>(size);
                    if (!beginPayload()) return false;
                } else {
                    _length_bytes = size == 126 ? 2 : 8;
                    _length_have  = 0;
                    _length       = 0;
                    _stage        = Stage::Length;
                }
                break;
            }
            case Stage::Length:
                _length = _length << 8 | data[i++];
                if (++_length_have == _length_bytes) {
                    if (_length_bytes == 8 && (_length >> 63)) return fail(Error::TooLarge);
                    if (!beginPayload()) return false;
                }
                break;
            case Stage::Payload: {
                std::size_t take = length - i;
                if (take > _left) take = static_cast<std::size_t>(_left);
                if (_opcode & 0x08) {
                    std::memcpy(_control + _control_have, data + i, take);
                    _control_have = static_cast<uint8_t>(_control_have + take);
                } else if (take && !_listener.onMessageData(data + i, take)) {
                    return fail(Error::Stopped);
                }
                i += take;
                _left -= take;
                if (_left == 0 && !endFrame()) return false;
                break;
            }
        }
    }
    return true;
}

bool FrameReader::beginPayload()
{
    if (!(_opcode & 0x08)) {
        if (_opcode != kContinuation) _message = 0;
        if (_length > kMaxMessage - _message) return fail(Error::TooLarge);
        _message += _length;
        _in_message = true;
    }
    _left         = _length;
    _control_have = 0;
    _stage        = Stage::Payload;
    return _left > 0 || endFrame();
}

bool FrameReader::endFrame()
{
    _stage = Stage::Header;
    switch (_opcode) {
        case kPing:
            return _listener.onPing(_control, _control_have) || fail(Error::Stopped);
        case kPong:
            return true;
        case kClose: {
            _closed = true;
            if (_control_have == 1) return fail(Error::BadClose);
            int code        = 1005;
            char reason[124] = {};
            if (_control_have >= 2) {
                code = _control[0] << 8 | _control[1];
                // Codes a peer may send (RFC 6455 7.4): 1000-1003, 1007-1011, 3000-4999.
                const bool valid = (code >= 1000 && code <= 1003) || (code >= 1007 && code <= 1011) ||
                                   (code >= 3000 && code <= 4999);
                if (!valid) return fail(Error::BadClose);
                std::memcpy(reason, _control + 2, static_cast<std::size_t>(_control_have - 2));
            }
            _listener.onClose(code, reason);
            return true;
        }
        default:
            if (!_fin) return true;
            _in_message = false;
            return _listener.onMessageEnd() || fail(Error::Stopped);
    }
}

}  // namespace ws
}  // namespace gemini
