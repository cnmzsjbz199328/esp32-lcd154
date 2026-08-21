#pragma once

#include "net/http_stream.h"

#if defined(ARDUINO)
#include <HTTPClient.h>
#endif

namespace net {

// Concrete HttpStream backed by the Arduino HTTPClient/WiFiClient stack.
// Used to pull raw audio bytes for radio/music playback. Deliberately reuses
// the same HTTPClient::begin(url) pattern already used for JSON requests
// elsewhere in companion_services (radio_task.cpp, music_service.cpp)
// instead of reaching for a raw WiFiClientSecure -- no new TLS bypass is
// introduced here.
class HttpStreamClient final : public HttpStream {
public:
    ~HttpStreamClient() override { close(); }

    HttpResult open(const char* url) override;
    size_t read(uint8_t* dst, size_t len) override;
    void close() override;
    bool isOpen() const override { return m_open; }
    HttpResult lastResult() const override { return m_result; }
    uint32_t contentLength() const override { return m_content_length; }
    const char* contentType() const override { return m_content_type; }

private:
#if defined(ARDUINO)
    HTTPClient m_http;
#endif
    bool m_open{false};
    HttpResult m_result{HttpResult::CONNECT_FAILED};
    uint32_t m_content_length{0};
    char m_content_type[40]{};
};

}  // namespace net
