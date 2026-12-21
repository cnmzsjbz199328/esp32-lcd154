// The Gemini link's socket and network on this board (ESP-IDF 4.4 esp_tls).
#pragma once
#include "gemini/live_link.h"

struct esp_tls;

namespace gemini {

/**
 * @brief TLS to the Live API, trusted the same way a browser would.
 *
 * Certificates are checked against Mozilla's root list (embedded as an
 * ESP-IDF certificate bundle, boards/touch_lcd_154/certs) and the host name.
 * This SDK's mbedTLS is built without MBEDTLS_HAVE_TIME_DATE, so it does not
 * look at certificate dates: they are checked here after the handshake,
 * against the clock the link waited for. Nothing sent or received is logged.
 */
class EspTlsIo : public SessionIo {
public:
    /// Internal RAM TLS needs while connecting (two 16 KB records and the rest).
    static constexpr std::size_t kMinFreeInternal = 52 * 1024;
    static constexpr std::size_t kMinLargestBlock = 17 * 1024;

    ~EspTlsIo() override
    {
        close();
    }
    Failure open(const char* host, int port, int timeout_ms) override;
    bool write(const uint8_t* data, std::size_t length, int timeout_ms) override;
    int read(uint8_t* data, std::size_t capacity, int timeout_ms) override;
    void close() override;

private:
    esp_tls* _tls = nullptr;
    int _socket   = -1;

    Failure checkPeer();
};

/// The board's WiFi as the link sees it. The launcher (home_status.cpp) owns
/// the connection: this only waits for it and never starts or stops WiFi.
class BoardNetwork : public Network {
public:
    static constexpr uint32_t kWaitMs = 20000;

    Failure up(const std::function<bool()>& stop) override;
    bool linkUp() override;
    bool timeReady() override;
    uint64_t unixTime() override;
};

}  // namespace gemini
