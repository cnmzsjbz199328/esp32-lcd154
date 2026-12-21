#pragma once

#include "net/http_stream.h"

#if defined(ARDUINO)
#include <HTTPClient.h>
#include <memory>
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
    // A fresh HTTPClient for every open(), never one reused across streams.
    // Arduino-ESP32 2.0.17's HTTPClient::end() keeps its WiFiClient when the
    // connection has already dropped, and the next begin() of an https URL
    // then has TLSTraits::verify() cast that plain WiFiClient to
    // WiFiClientSecure and write past the end of it -- heap corruption that
    // reset the board when a Radio slot went from an http to an https
    // station (core dump, 2026-12-21).
    std::unique_ptr<HTTPClient> m_http;
#endif
    bool m_open{false};
    HttpResult m_result{HttpResult::CONNECT_FAILED};
    uint32_t m_content_length{0};
    char m_content_type[40]{};
};

}  // namespace net
