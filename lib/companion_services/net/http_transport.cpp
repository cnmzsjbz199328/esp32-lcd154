#include "net/http_transport.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <mbedtls/ssl.h>
#include <new>
#include <string.h>

#include "bsp.h"

namespace net {

namespace {

// WiFiClientSecure only turns its bundle check on through setCACertBundle(),
// which also frees and rebuilds the process-wide bundle index -- under any
// handshake another task is running (see bsp_tls_ca_bundle()). The flag it
// sets is protected, so this subclass turns the check on without touching
// the index the board installed once.
class VerifiedTlsClient final : public WiFiClientSecure {
public:
    VerifiedTlsClient()
    {
        _use_ca_bundle = true;
        // The SDK default is 120 s, long enough to hold Radio's feeder (and
        // so the next station) on a server that never finishes the handshake.
        setHandshakeTimeout(15);
    }

    // The handshake already fails on an untrusted chain or a wrong host name
    // (mbedTLS's client default is VERIFY_REQUIRED). This reads the result back
    // so a request whose peer was not verified is refused even if that
    // default ever changed. Valid only while connected.
    bool peerVerified()
    {
        return sslclient != nullptr && mbedtls_ssl_get_verify_result(&sslclient->ssl_ctx) == 0 &&
               mbedtls_ssl_get_peer_cert(&sslclient->ssl_ctx) != nullptr;
    }

    int handshakeError()
    {
        char unused[8];
        const int code = lastError(unused, sizeof(unused));
        return code < 0 ? code : 0;  // a positive value is the socket of a good connect
    }
};

}  // namespace

bool HttpTransport::begin(HTTPClient& http, const char* url)
{
    m_client.reset();
    m_secure = false;
    if (!url) return false;
    if (strncmp(url, "https://", 8) == 0) {
        if (!bsp_tls_ca_bundle()) {
            Serial.println("[tls] no root bundle; request refused");
            return false;
        }
        m_client.reset(new (std::nothrow) VerifiedTlsClient());
        m_secure = true;
    } else if (strncmp(url, "http://", 7) == 0) {
        m_client.reset(new (std::nothrow) WiFiClient());
    } else {
        return false;
    }
    if (!m_client) {
        Serial.println("[tls] no memory for a client");
        return false;
    }
    return http.begin(*m_client, url);
}

int HttpTransport::get(HTTPClient& http, const char* tag)
{
    const int code = http.GET();
    if (code > 0 && !peerVerified()) {
        Serial.printf("[%s] tls peer not verified; response discarded\n", tag);
        return HTTPC_ERROR_CONNECTION_REFUSED;
    }
    if (code < 0) {
        const int tls = tlsError();
        if (tls != 0) Serial.printf("[%s] tls failed: -0x%04x\n", tag, static_cast<unsigned>(-tls));
    }
    return code;
}

bool HttpTransport::peerVerified()
{
    if (!m_secure) return true;
    return m_client && static_cast<VerifiedTlsClient*>(m_client.get())->peerVerified();
}

int HttpTransport::tlsError()
{
    if (!m_secure || !m_client) return 0;
    return static_cast<VerifiedTlsClient*>(m_client.get())->handshakeError();
}

}  // namespace net
#endif
