#pragma once

#include <ctype.h>
#include <string.h>

#include "bsp_mp3.h"
#include "net/http_stream_client.h"

namespace {

// The Helix decoder vendored into bsp_mp3.cpp only understands raw MP3
// frames. Music search results resolve through a backend proxy that can
// hand back other formats verbatim (observed in practice: JioSaavn CDN
// links reporting Content-Type audio/mp4 for AAC-in-MP4 audio) -- feeding
// that into MP3FindSyncWord/MP3Decode found spurious sync words and
// crashed the decode task with a stack canary trip. Block known non-MP3
// types by Content-Type before a single byte reaches the decoder; an
// empty/unset header (common on plain radio streams) is let through
// unchanged since that's the pre-existing, already-verified behavior.
bool content_type_blocks_mp3_decode(const char* content_type)
{
    if (!content_type || content_type[0] == '\0') return false;
    static const char* kBlocked[] = {"aac", "mp4", "m4a", "ogg", "opus", "flac", "wav"};
    char lower[40];
    size_t n = 0;
    for (; content_type[n] != '\0' && n < sizeof(lower) - 1; ++n) {
        lower[n] = static_cast<char>(tolower(static_cast<unsigned char>(content_type[n])));
    }
    lower[n] = '\0';
    for (const char* needle : kBlocked) {
        if (strstr(lower, needle)) return true;
    }
    return false;
}

}  // namespace

// Adapts a net::HttpStreamClient to the Mp3Source interface bsp_mp3 expects.
// The HTTP GET happens lazily on the first read() call, which the decoder
// task makes -- never the UI thread -- so resolving+opening a radio/music
// stream never blocks companion_ui's step().
class HttpMp3Source final : public Mp3Source {
public:
    void reset(const char* url)
    {
        m_stream.close();
        strncpy(m_url, url ? url : "", sizeof(m_url) - 1);
        m_url[sizeof(m_url) - 1] = '\0';
        m_state = State::NOT_STARTED;
    }

    size_t read(uint8_t* dst, size_t len) override
    {
        if (m_state == State::NOT_STARTED) {
            const bool opened = m_stream.open(m_url) == net::HttpResult::OK;
            if (opened && content_type_blocks_mp3_decode(m_stream.contentType())) {
                Serial.printf("[http_mp3] refusing non-MP3 stream (Content-Type: %s) %s\n",
                              m_stream.contentType(), m_url);
                m_stream.close();
                m_state = State::FAILED;
                return 0;
            }
            m_state = opened ? State::OPEN : State::FAILED;
            if (m_state == State::FAILED) return 0;
        }
        if (m_state != State::OPEN) return 0;
        const size_t got = m_stream.read(dst, len);
        if (got == 0 && m_stream.lastResult() == net::HttpResult::ENDED) {
            m_state = State::ENDED;
        }
        return got;
    }

    bool more() override { return m_state == State::NOT_STARTED || m_state == State::OPEN; }
    bool failed() const override { return m_state == State::FAILED; }

private:
    enum class State { NOT_STARTED, OPEN, ENDED, FAILED };

    net::HttpStreamClient m_stream;
    char m_url[net::MAX_URL_LEN]{};
    State m_state{State::NOT_STARTED};
};
