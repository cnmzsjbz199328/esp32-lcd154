// WebSocket client codec (RFC 6455) for the Gemini Live link.
//
// Written for this board instead of using the WebSockets library (15 KB
// frame limit, see docs/GEMINI_AGENT_PORT_PLAN.md) or ESP-IDF 4.4's
// transport_ws (no upgrade status, logs its request on errors). Plain C++17:
// it is tested on the PC (tests/gemini) with the same sources.
#pragma once
#include <cstddef>
#include <cstdint>

namespace gemini {
namespace ws {

enum Opcode : uint8_t {
    kContinuation = 0x0,
    kText         = 0x1,
    kBinary       = 0x2,
    kClose        = 0x8,
    kPing         = 0x9,
    kPong         = 0xA,
};

/// Largest frame header a client writes: 2 + 8 (length) + 4 (mask).
inline constexpr std::size_t kMaxHeader = 14;

void sha1(const uint8_t* data, std::size_t length, uint8_t out[20]);
/// Standard alphabet with padding. Returns the length written (without the
/// '\0' it always adds), or 0 if `capacity` is too small.
std::size_t base64(const uint8_t* data, std::size_t length, char* out, std::size_t capacity);

/// Sec-WebSocket-Key from 16 random bytes, and the Sec-WebSocket-Accept a
/// server has to answer with.
struct HandshakeKey {
    char key[25]    = {};
    char accept[29] = {};
};
void makeHandshakeKey(const uint8_t nonce[16], HandshakeKey& out);

/// The HTTP upgrade request. `extra_header` is one more "Name: value" header
/// without line end, or nullptr. Returns the length, or 0 if it does not fit.
/// The request holds whatever extra_header holds: wipe `out` after sending.
std::size_t buildUpgradeRequest(char* out, std::size_t capacity, const char* host, const char* path,
                                const char* key, const char* user_agent, const char* extra_header);

/**
 * @brief Reads the server's answer to the upgrade request, header by header.
 *
 * Only the status line and the three headers RFC 6455 requires are looked
 * at. Bytes after the empty line already belong to the WebSocket stream.
 */
class UpgradeReader {
public:
    enum class State : uint8_t {
        Incomplete,
        Accepted,  // 101 with the right Upgrade, Connection and Accept headers
        Refused,   // any other status: see status()
        Invalid,   // 101 without the right headers, or not HTTP at all
    };
    static constexpr std::size_t kMaxHeaderBytes = 8192;

    explicit UpgradeReader(const char* expected_accept) : _expected(expected_accept)
    {
    }
    /// `consumed` tells how many bytes were part of the header.
    State feed(const uint8_t* data, std::size_t length, std::size_t& consumed);
    State state() const
    {
        return _state;
    }
    int status() const
    {
        return _status;
    }

private:
    const char* _expected;
    State _state         = State::Incomplete;
    int _status          = 0;
    std::size_t _total   = 0;
    char _line[160]      = {};
    std::size_t _length  = 0;
    bool _line_overflow  = false;
    bool _first_line     = true;
    bool _upgrade_ok     = false;
    bool _connection_ok  = false;
    bool _accept_ok      = false;
    bool _last_was_cr    = false;

    void endLine();
};

/// Writes the header of one masked client frame. Returns its length.
std::size_t encodeHeader(uint8_t* out, uint8_t opcode, bool fin, uint64_t payload_length, const uint8_t mask[4]);
/// XORs `data` with the mask; `offset` is the position of data[0] in the payload.
void applyMask(uint8_t* data, std::size_t length, const uint8_t mask[4], uint64_t offset = 0);

class FrameListener {
public:
    virtual ~FrameListener() = default;
    /// A piece of a text or binary message, fragmented or not. False stops reading.
    virtual bool onMessageData(const uint8_t* data, std::size_t length) = 0;
    /// The last piece of the message has been delivered. False stops reading.
    virtual bool onMessageEnd() = 0;
    virtual bool onPing(const uint8_t* data, std::size_t length) = 0;
    /// `reason` is '\0'-terminated, at most 123 bytes; code 1005 if none was given.
    virtual void onClose(int code, const char* reason) = 0;
};

/**
 * @brief Streaming reader for server frames: nothing is buffered except the
 * payload of control frames (at most 125 bytes), so a message may be of any
 * size up to kMaxMessage without costing RAM.
 */
class FrameReader {
public:
    enum class Error : uint8_t {
        None,
        Masked,          // servers must not mask
        Reserved,        // RSV bits without a negotiated extension
        UnknownOpcode,
        BadControl,      // control frame fragmented or longer than 125 bytes
        BadContinuation, // continuation without a message, or new message inside one
        TooLarge,        // message longer than kMaxMessage
        BadClose,        // close payload of 1 byte, or an invalid code
        Stopped,         // the listener returned false
        Closed,          // data after the close frame
    };
    static constexpr uint64_t kMaxMessage = 512 * 1024;

    explicit FrameReader(FrameListener& listener) : _listener(listener)
    {
    }
    void reset();
    /// False once the stream is broken; error() tells why.
    bool feed(const uint8_t* data, std::size_t length);
    Error error() const
    {
        return _error;
    }
    bool closed() const
    {
        return _closed;
    }

private:
    enum class Stage : uint8_t { Header, Length, Payload };

    FrameListener& _listener;
    Stage _stage          = Stage::Header;
    Error _error          = Error::None;
    uint8_t _header[2]    = {};
    uint8_t _header_have  = 0;
    uint8_t _length_bytes = 0;  // 2 or 8 still to read in Stage::Length
    uint8_t _length_have  = 0;
    uint64_t _length      = 0;
    uint64_t _left        = 0;
    uint8_t _opcode       = 0;
    bool _fin             = false;
    bool _in_message      = false;
    bool _closed          = false;
    uint64_t _message     = 0;  // bytes of the current message so far
    uint8_t _control[125] = {};
    uint8_t _control_have = 0;

    bool fail(Error error);
    bool beginPayload();
    bool endFrame();
};

}  // namespace ws
}  // namespace gemini
