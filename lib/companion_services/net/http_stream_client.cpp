#include "net/http_stream_client.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <WiFi.h>
#include <new>
#endif

namespace net {

#if defined(ARDUINO)
void HttpStreamClient::release()
{
    m_http.reset();  // its destructor stop()s the client, so it goes first
    m_transport.reset();
}
#endif

HttpResult HttpStreamClient::open(const char* url)
{
    close();
    m_status = 0;
#if defined(ARDUINO)
    if (!url || url[0] == '\0') {
        m_result = HttpResult::BAD_URL;
        return m_result;
    }
    if (WiFi.status() != WL_CONNECTED) {
        m_result = HttpResult::NO_NETWORK;
        return m_result;
    }
    m_transport.reset(new (std::nothrow) HttpTransport());
    m_http.reset(new (std::nothrow) HTTPClient());
    if (!m_transport || !m_http) {
        Serial.println("[http_stream] no memory for an HTTP client");
        release();
        m_result = HttpResult::CONNECT_FAILED;
        return m_result;
    }
    m_http->setConnectTimeout(5000);
    m_http->setTimeout(8000);
    static const char* kCollectHeaders[] = {"Content-Type", "Transfer-Encoding"};
    m_http->collectHeaders(kCollectHeaders, 2);
    if (!m_transport->begin(*m_http, url)) {
        Serial.printf("[http_stream] begin() rejected %s\n", url);
        release();
        m_result = HttpResult::BAD_URL;
        return m_result;
    }
    const int code = m_transport->get(*m_http, "http_stream");
    m_status = code;
    if (code != HTTP_CODE_OK) {
        Serial.printf("[http_stream] GET %s failed (%d)\n", url, code);
        release();  // the destructor stops the client even if it is not connected
        m_result = code > 0 ? HttpResult::HTTP_ERROR : HttpResult::CONNECT_FAILED;
        return m_result;
    }
    const int length = m_http->getSize();
    m_content_length = length > 0 ? static_cast<uint32_t>(length) : 0;
    strncpy(m_content_type, m_http->header("Content-Type").c_str(),
            sizeof(m_content_type) - 1);
    m_content_type[sizeof(m_content_type) - 1] = '\0';
    // read() hands out the raw socket, so chunk framing is ours to remove
    // (see chunked_decoder.h). "chunked" is always the last coding listed.
    String transfer_encoding = m_http->header("Transfer-Encoding");
    transfer_encoding.toLowerCase();
    m_chunked = transfer_encoding.indexOf("chunked") >= 0;
    m_chunk.reset();
    if (m_chunked) Serial.println("[http_stream] chunked response; removing the framing");
    m_open = true;
    m_result = HttpResult::OK;
    return m_result;
#else
    (void)url;
    m_result = HttpResult::CONNECT_FAILED;
    return m_result;
#endif
}

size_t HttpStreamClient::read(uint8_t* dst, size_t len)
{
#if defined(ARDUINO)
    if (!m_open || !m_http || !dst || len == 0) return 0;
    WiFiClient* stream = m_http->getStreamPtr();
    // The task reading is the one using the client, so a stream that is
    // over is released right here rather than holding its socket and TLS
    // memory until the next open().
    if (!stream) {
        m_open = false;
        m_result = HttpResult::READ_FAILED;
        release();
        return 0;
    }
    // A chunked read can be all framing (a size line); keep reading while the
    // socket has bytes, so that alone does not cost the caller a poll interval.
    for (;;) {
        const size_t avail = static_cast<size_t>(stream->available());
        if (avail == 0) {
            if (!stream->connected()) {
                m_open = false;
                m_result = HttpResult::ENDED;
                release();
            }
            return 0;
        }
        const size_t want = avail < len ? avail : len;
        const int got = stream->read(dst, want);
        if (got <= 0) return 0;
        if (!m_chunked) return static_cast<size_t>(got);

        const size_t payload = m_chunk.decode(dst, static_cast<size_t>(got));
        if (m_chunk.failed()) {
            // Whatever follows would reach the decoder as audio.
            Serial.println("[http_stream] malformed chunk framing; stream dropped");
            m_open = false;
            m_result = HttpResult::READ_FAILED;
            release();
            return payload;
        }
        if (m_chunk.done()) {
            m_open = false;
            m_result = HttpResult::ENDED;
            release();
            return payload;
        }
        if (payload > 0) return payload;
    }
#else
    (void)dst;
    (void)len;
    return 0;
#endif
}

void HttpStreamClient::close()
{
#if defined(ARDUINO)
    // Only an open stream is torn down here: while open() is still running
    // on the reading task, m_open is false and the client is that task's.
    // open() and read() release a client whose stream failed or ended.
    if (m_open) release();
#endif
    m_open = false;
    m_content_length = 0;
    m_content_type[0] = '\0';
}

}  // namespace net
