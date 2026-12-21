#pragma once

#include <ctype.h>
#include <atomic>
#include <string.h>

#include "bsp_aac.h"
#include "bsp_mp3.h"
#include "net/http_stream_client.h"

namespace {

// True if `text` -- a Content-Type header, or (see route_music_url() below)
// a resolved stream URL -- names a format the MP3 decoder can't handle.
// Same substring check works for both: JioSaavn's resolved URLs embed the
// real codec/container in plain text even through the backend proxy wrapper
// (".../api/music/stream?url=https%3A%2F%2Faac.saavncdn.com%2F.../xxx_320.mp4"
// contains literal "aac" and "mp4"), so checking URL text answers the same
// question a live Content-Type probe would, without opening a connection
// just to ask.
//
// Originally Content-Type-only: the Helix decoder vendored into
// bsp_mp3.cpp only understands raw MP3 frames, and feeding it AAC-in-MP4
// bytes found spurious sync words and crashed the decode task with a stack
// canary trip. An empty/unset string (common on plain radio streams, and on
// URLs with no recognizable extension) is let through unchanged -- that's
// the pre-existing, already-verified default.
bool text_names_non_mp3_format(const char* text)
{
    if (!text || text[0] == '\0') return false;
    static const char* kBlocked[] = {"aac", "mp4", "m4a", "ogg", "opus", "flac", "wav"};
    char lower[net::MAX_URL_LEN];  // sized for the URL caller; headers are much shorter
    size_t n = 0;
    for (; text[n] != '\0' && n < sizeof(lower) - 1; ++n) {
        lower[n] = static_cast<char>(tolower(static_cast<unsigned char>(text[n])));
    }
    lower[n] = '\0';
    for (const char* needle : kBlocked) {
        if (strstr(lower, needle)) return true;
    }
    return false;
}

}  // namespace

// Adapts a net::HttpStreamClient to the Mp3Source interface bsp_mp3 expects.
// The HTTP GET happens lazily on the first read() call, which bsp_mp3's
// feeder task makes -- never the UI thread -- so resolving+opening a
// radio/music stream never blocks companion_ui's step(). That includes the
// TLS handshake of an HTTPS stream, which is why the feeder's stack is sized
// for it (FEED_STACK_BYTES in bsp_mp3.cpp).
class HttpMp3Source final : public Mp3Source {
public:
    void reset(const char* url)
    {
        m_stream.close();
        strncpy(m_url, url ? url : "", sizeof(m_url) - 1);
        m_url[sizeof(m_url) - 1] = '\0';
        m_state = State::NOT_STARTED;
        m_failure.store(Mp3Failure::NONE, std::memory_order_release);
    }

    size_t read(uint8_t* dst, size_t len) override
    {
        if (m_state == State::NOT_STARTED) {
            const bool opened = m_stream.open(m_url) == net::HttpResult::OK;
            if (!opened) {
                const auto failure = m_stream.lastResult() == net::HttpResult::NO_NETWORK ? Mp3Failure::NO_NETWORK :
                    m_stream.lastStatus() == 404 || m_stream.lastStatus() == 403 ? Mp3Failure::OFFLINE :
                    m_stream.lastStatus() == -11 ? Mp3Failure::TIMEOUT : Mp3Failure::OPEN;
                m_failure.store(failure, std::memory_order_release);
            }
            if (opened && text_names_non_mp3_format(m_stream.contentType())) {
                Serial.printf("[http_mp3] refusing non-MP3 stream (Content-Type: %s) %s\n",
                              m_stream.contentType(), m_url);
                m_stream.close();
                m_failure.store(Mp3Failure::UNSUPPORTED, std::memory_order_release);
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
    Mp3Failure failure() const override { return m_failure.load(std::memory_order_acquire); }

    // Called by bsp_mp3.cpp's decode() the moment it's done reading this
    // source (see Mp3Source::close()'s doc comment) -- drops the connection
    // immediately instead of leaving it open until reset() reuses this
    // object, which let a stopped station's TLS session sit open next to a
    // freshly-resolving one and crashed real hardware from stacked TLS
    // memory pressure.
    void close() override
    {
        m_stream.close();
        m_state = State::NOT_STARTED;
    }

private:
    enum class State { NOT_STARTED, OPEN, ENDED, FAILED };

    net::HttpStreamClient m_stream;
    char m_url[net::MAX_URL_LEN]{};
    std::atomic<State> m_state{State::NOT_STARTED};
    std::atomic<Mp3Failure> m_failure{Mp3Failure::NONE};
};

// Picks MP3 vs AAC for `url` and starts playback -- synchronously, on
// whichever thread calls it (safe for companion_ui's UI thread: this does
// no network I/O of its own, just a string check, then a non-blocking
// request into whichever decode backend's own task). `mp3_fallback` is the
// caller-owned HttpMp3Source fed on the MP3 path.
//
// An earlier version of this routing probed Content-Type over a live HTTP
// connection before dispatching -- opening a *second* HTTPS/TLS connection
// right before the real decoder opened its own. On real hardware that
// doubled-up TLS memory pressure at the start of every track and produced
// an intermittent "SSL - Memory allocation failed" open failure. Routing
// off the URL text instead (see text_names_non_mp3_format()'s comment)
// answers the same question with zero extra connections.
bool route_music_url(const char* url, core::AudioOwner owner, HttpMp3Source* mp3_fallback)
{
    if (!url || url[0] == '\0') return false;
    if (text_names_non_mp3_format(url)) {
        return bsp_aac_play_url(url, owner);
    }
    if (!mp3_fallback) return false;
    mp3_fallback->reset(url);
    return bsp_mp3_play_source(mp3_fallback, owner);
}
