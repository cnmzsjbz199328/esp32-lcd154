#pragma once

#include "net/chunked_decoder.h"
#include "net/http_stream.h"

#if defined(ARDUINO)
#include <HTTPClient.h>
#include <memory>

#include "net/http_transport.h"
#endif

namespace net {

// Concrete HttpStream backed by the Arduino HTTPClient stack. Used to pull raw
// audio bytes for radio/music playback. An https stream is verified against
// the board's root bundle through net::HttpTransport -- never
// HTTPClient::begin(url), which accepts any certificate on this SDK.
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
    // What the last open()'s GET returned: an HTTP status, a negative
    // HTTPClient error (e.g. -1 = connection or TLS handshake failed), or 0
    // if no request was made.
    int lastStatus() const { return m_status; }
    // The response came with "Transfer-Encoding: chunked"; read() returns
    // the payload with the chunk framing removed.
    bool chunked() const { return m_chunked; }

private:
#if defined(ARDUINO)
    // Drops the HTTPClient, then the connection under it, in that order.
    void release();

    // A fresh transport and HTTPClient for every open(), never ones reused
    // across streams. Arduino-ESP32 2.0.17's HTTPClient::end() keeps its
    // WiFiClient when the connection has already dropped, and the next begin()
    // of an https URL then had TLSTraits::verify() cast that plain WiFiClient
    // to WiFiClientSecure and write past the end of it -- heap corruption that
    // reset the board when a Radio slot went from an http to an https station
    // (core dump, 2026-12-21). The transport is declared first so it is
    // destroyed after the HTTPClient that points at its client.
    std::unique_ptr<HttpTransport> m_transport;
    std::unique_ptr<HTTPClient> m_http;
#endif
    bool m_open{false};
    bool m_chunked{false};
    ChunkedDecoder m_chunk;
    HttpResult m_result{HttpResult::CONNECT_FAILED};
    int m_status{0};
    uint32_t m_content_length{0};
    char m_content_type[40]{};
};

}  // namespace net
