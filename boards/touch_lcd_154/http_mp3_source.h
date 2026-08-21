#pragma once

#include <string.h>

#include "bsp_mp3.h"
#include "net/http_stream_client.h"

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
            m_state = m_stream.open(m_url) == net::HttpResult::OK ? State::OPEN
                                                                   : State::FAILED;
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
