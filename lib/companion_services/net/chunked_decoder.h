#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace net {

// Removes HTTP/1.1 chunked transfer framing (RFC 9112 section 7.1) from a
// byte stream as it arrives. Input may be split anywhere: inside a size
// line, inside a chunk, or between the CR and LF that end one.
//
// HttpStreamClient hands decoders the raw socket (HTTPClient::getStreamPtr()),
// and HTTPClient removes chunk framing only inside writeToStream(). Icecast
// servers behind nginx or openresty answer an HTTP/1.1 GET with
// "Transfer-Encoding: chunked" (FIP and BBC World Service, measured
// 2026-12-22), so their size lines ("\r\n1000\r\n") used to land in the MP3
// data 4 to 5 times a second. On 12 s of the bytes the board received,
// ffmpeg reported 172 (FIP) and 193 (BBC) decode errors; on the same bytes
// with the framing removed, none.
//
// Plain C++11 with no Arduino dependency, so the native tests cover it.
class ChunkedDecoder {
public:
    void reset()
    {
        m_state = State::SIZE;
        m_remaining = 0;
        m_digits = 0;
    }

    // Strips the framing from buf[0..len) in place and returns how many
    // payload bytes now sit at the front of `buf`. Input that is all framing
    // returns 0. Once done() or failed(), returns 0 and reads nothing more.
    size_t decode(uint8_t* buf, size_t len)
    {
        if (!buf) return 0;
        size_t out = 0;
        size_t i = 0;
        while (i < len) {
            if (m_state == State::DATA) {
                const size_t left = len - i;
                const size_t n = m_remaining < left ? static_cast<size_t>(m_remaining) : left;
                if (out != i) memmove(buf + out, buf + i, n);
                out += n;
                i += n;
                m_remaining -= static_cast<uint32_t>(n);
                if (m_remaining == 0) m_state = State::DATA_CR;
                continue;
            }
            if (m_state == State::DONE || m_state == State::FAILED) break;
            step(buf[i++]);
        }
        return out;
    }

    // The terminating zero-size chunk and its trailer have been read.
    bool done() const { return m_state == State::DONE; }
    // The framing was malformed; nothing after that point can be trusted.
    bool failed() const { return m_state == State::FAILED; }

private:
    enum class State : uint8_t {
        SIZE,            // hex digits of a chunk size
        SIZE_EXT,        // ";name=value" extensions or padding, up to CR/LF
        SIZE_LF,         // LF after the size line's CR
        DATA,            // m_remaining payload bytes
        DATA_CR,         // CR after the payload
        DATA_LF,         // LF after that CR
        TRAILER,         // start of a trailer line, after the last chunk
        TRAILER_LINE,    // inside a trailer field line
        TRAILER_END_LF,  // LF of the empty line that ends the message
        DONE,
        FAILED,
    };

    static int hex_value(uint8_t c)
    {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    void end_size_line()
    {
        m_state = m_remaining == 0 ? State::TRAILER : State::DATA;
    }

    void step(uint8_t c)
    {
        switch (m_state) {
            case State::SIZE: {
                const int v = hex_value(c);
                if (v >= 0) {
                    // Eight digits already fill 32 bits; a longer size is no
                    // stream this board could buffer anyway.
                    if (m_digits == 8) { m_state = State::FAILED; return; }
                    m_remaining = (m_remaining << 4) | static_cast<uint32_t>(v);
                    ++m_digits;
                    return;
                }
                if (m_digits == 0) { m_state = State::FAILED; return; }
                if (c == ';' || c == ' ' || c == '\t') m_state = State::SIZE_EXT;
                else if (c == '\r') m_state = State::SIZE_LF;
                else if (c == '\n') end_size_line();  // tolerate a bare LF
                else m_state = State::FAILED;
                return;
            }
            case State::SIZE_EXT:
                if (c == '\r') m_state = State::SIZE_LF;
                else if (c == '\n') end_size_line();
                return;
            case State::SIZE_LF:
                if (c == '\n') end_size_line();
                else m_state = State::FAILED;
                return;
            case State::DATA_CR:
                if (c == '\r') m_state = State::DATA_LF;
                else if (c == '\n') begin_size();  // tolerate a bare LF
                else m_state = State::FAILED;
                return;
            case State::DATA_LF:
                if (c == '\n') begin_size();
                else m_state = State::FAILED;
                return;
            case State::TRAILER:
                if (c == '\r') m_state = State::TRAILER_END_LF;
                else if (c == '\n') m_state = State::DONE;
                else m_state = State::TRAILER_LINE;
                return;
            case State::TRAILER_LINE:
                if (c == '\n') m_state = State::TRAILER;
                return;
            case State::TRAILER_END_LF:
                m_state = c == '\n' ? State::DONE : State::FAILED;
                return;
            default:
                return;
        }
    }

    void begin_size()
    {
        m_state = State::SIZE;
        m_remaining = 0;
        m_digits = 0;
    }

    State m_state{State::SIZE};
    uint32_t m_remaining{0};
    uint8_t m_digits{0};
};

}  // namespace net
