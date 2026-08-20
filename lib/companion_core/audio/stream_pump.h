#pragma once

#include <stddef.h>
#include <stdint.h>

#include "audio/stream_buffer.h"
#include "core/radio_preset.h"
#include "net/http_stream.h"

namespace audio {

// Network task half of the stream pipeline. It never owns the decoder or the
// UI and has an explicit stall timeout so a dead socket cannot spin forever.
class StreamPump {
public:
    static constexpr float PREBUFFER_RATIO = 0.35f;
    static constexpr float STALL_TIMEOUT_S = 10.0f;

    void begin(net::HttpStream* stream, StreamBuffer* buffer) {
        m_stream = stream;
        m_buffer = buffer;
        m_prebuffered = false;
        m_since_data = 0.0f;
        m_total_bytes = 0;
    }
    void reset() {
        if (m_stream) m_stream->close();
        if (m_buffer) m_buffer->reset();
        m_prebuffered = false;
        m_since_data = 0.0f;
        m_total_bytes = 0;
    }
    bool prebuffered() const { return m_prebuffered; }
    uint32_t total_bytes() const { return m_total_bytes; }

    core::RadioError open(const char* url) {
        if (!m_stream || !m_buffer) return core::RadioError::CONNECT_FAILED;
        reset();
        switch (m_stream->open(url)) {
            case net::HttpResult::OK: return core::RadioError::NONE;
            case net::HttpResult::BAD_URL: return core::RadioError::RESOLVE_FAILED;
            default: return core::RadioError::CONNECT_FAILED;
        }
    }

    core::RadioError pump(uint8_t* scratch, size_t scratch_len, float dt) {
        if (!m_stream || !m_buffer || !scratch || scratch_len == 0) {
            return core::RadioError::CONNECT_FAILED;
        }
        if (!m_stream->isOpen()) {
            return m_stream->lastResult() == net::HttpResult::ENDED
                ? core::RadioError::STREAM_ENDED : core::RadioError::CONNECT_FAILED;
        }

        size_t room = m_buffer->free_space();
        if (room == 0) { m_since_data = 0.0f; return core::RadioError::NONE; }
        if (room > scratch_len) room = scratch_len;
        const size_t got = m_stream->read(scratch, room);
        if (got == 0) {
            if (!m_stream->isOpen()) {
                return m_stream->lastResult() == net::HttpResult::ENDED
                    ? core::RadioError::STREAM_ENDED : core::RadioError::CONNECT_FAILED;
            }
            m_since_data += dt;
            return m_since_data >= STALL_TIMEOUT_S ? core::RadioError::CONNECT_FAILED
                                                    : core::RadioError::NONE;
        }

        m_since_data = 0.0f;
        m_total_bytes += static_cast<uint32_t>(got);
        m_buffer->write(scratch, got);
        if (!m_prebuffered && m_buffer->fill_ratio() >= PREBUFFER_RATIO) m_prebuffered = true;
        return core::RadioError::NONE;
    }

private:
    net::HttpStream* m_stream{nullptr};
    StreamBuffer* m_buffer{nullptr};
    bool m_prebuffered{false};
    float m_since_data{0.0f};
    uint32_t m_total_bytes{0};
};

}  // namespace audio
