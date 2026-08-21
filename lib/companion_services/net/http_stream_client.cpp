#include "net/http_stream_client.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <WiFi.h>
#endif

namespace net {

HttpResult HttpStreamClient::open(const char* url)
{
    close();
#if defined(ARDUINO)
    if (!url || url[0] == '\0') {
        m_result = HttpResult::BAD_URL;
        return m_result;
    }
    if (WiFi.status() != WL_CONNECTED) {
        m_result = HttpResult::NO_NETWORK;
        return m_result;
    }
    m_http.setConnectTimeout(5000);
    m_http.setTimeout(8000);
    static const char* kCollectHeaders[] = {"Content-Type"};
    m_http.collectHeaders(kCollectHeaders, 1);
    if (!m_http.begin(url)) {
        Serial.printf("[http_stream] begin() rejected %s\n", url);
        m_result = HttpResult::BAD_URL;
        return m_result;
    }
    const int code = m_http.GET();
    if (code != HTTP_CODE_OK) {
        Serial.printf("[http_stream] GET %s failed (%d)\n", url, code);
        m_http.end();
        m_result = code > 0 ? HttpResult::HTTP_ERROR : HttpResult::CONNECT_FAILED;
        return m_result;
    }
    const int length = m_http.getSize();
    m_content_length = length > 0 ? static_cast<uint32_t>(length) : 0;
    strncpy(m_content_type, m_http.header("Content-Type").c_str(),
            sizeof(m_content_type) - 1);
    m_content_type[sizeof(m_content_type) - 1] = '\0';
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
    if (!m_open || !dst || len == 0) return 0;
    WiFiClient* stream = m_http.getStreamPtr();
    if (!stream) {
        m_open = false;
        m_result = HttpResult::READ_FAILED;
        return 0;
    }
    const size_t avail = static_cast<size_t>(stream->available());
    if (avail == 0) {
        if (!stream->connected()) {
            m_open = false;
            m_result = HttpResult::ENDED;
        }
        return 0;
    }
    const size_t want = avail < len ? avail : len;
    const int got = stream->read(dst, want);
    if (got <= 0) return 0;
    return static_cast<size_t>(got);
#else
    (void)dst;
    (void)len;
    return 0;
#endif
}

void HttpStreamClient::close()
{
#if defined(ARDUINO)
    if (m_open) m_http.end();
#endif
    m_open = false;
    m_content_length = 0;
    m_content_type[0] = '\0';
}

}  // namespace net
