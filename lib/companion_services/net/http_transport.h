#pragma once

#if defined(ARDUINO)
#include <HTTPClient.h>
#include <WiFiClient.h>
#include <WiFiClientSecure.h>
#include <memory>

namespace net {

// The connection under one HTTP(S) request.
//
// HTTPClient::begin(url) is not used anywhere in companion_services: on an
// https URL Arduino-ESP32 2.0.17 builds TLSTraits(nullptr), which calls
// setInsecure() and accepts any certificate. begin() below creates the client
// itself -- a WiFiClientSecure that verifies the server's chain and host name
// against the board's root bundle (bsp_tls_ca_bundle()) for https, a plain
// WiFiClient for http -- and hands it to HTTPClient::begin(client, url).
//
// HTTPClient keeps only a raw pointer to that client and stop()s it in its
// destructor, so this object must outlive the HTTPClient it was begun with:
// declare the transport before the HTTPClient (members and locals are
// destroyed in reverse order), or destroy the HTTPClient first.
//
// A new transport per request, never one reused across requests (see
// HttpStreamClient for what reuse did on this SDK).
class HttpTransport {
public:
    // false: not an http(s) URL, no root bundle, no memory, or begin()
    // rejected the URL. No request may then be made with `http`.
    bool begin(HTTPClient& http, const char* url);

    // http.GET() for a request begun above. A response from an https server
    // that was not verified is refused (returns HTTPC_ERROR_CONNECTION_REFUSED,
    // as a failed handshake does). On a failed handshake the mbedTLS code is
    // logged as "[<tag>] tls failed: -0x...." -- numbers only, never the URL.
    int get(HTTPClient& http, const char* tag);

    // Call right after a request returned a response (code > 0), while still
    // connected: false if an https server's chain or host name was not
    // verified, in which case the response must be discarded. Always true for
    // http.
    bool peerVerified();

    // After a failed https request: the mbedTLS error code of the handshake
    // (negative, e.g. -0x2700 = certificate not trusted), 0 if none or http.
    int tlsError();

private:
    std::unique_ptr<WiFiClient> m_client;
    bool m_secure{false};
};

}  // namespace net
#endif
