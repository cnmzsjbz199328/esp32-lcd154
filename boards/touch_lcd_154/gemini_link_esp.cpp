#include "gemini_link_esp.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_crt_bundle.h>  // Arduino's copy of ESP-IDF's bundle check (WiFiClientSecure)
#include <esp_heap_caps.h>
#include <esp_tls.h>
#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>
#include <time.h>

#include <cstring>

#include "gemini/os_port.h"
#include "nvs_settings.h"

namespace gemini {

namespace {

// Arduino-ESP32 2.0.17 has ESP-IDF's bundle check but no bundle: this one is
// Mozilla's root list (tools/gemini/gen_crt_bundle.py, embedded by
// board_build.embed_files in platformio.ini).
extern const uint8_t kRootBundle[] asm("_binary_boards_touch_lcd_154_certs_x509_crt_bundle_bin_start");

// A real clock is required before connecting (Stage::Clock), so anything
// earlier than this is a clock that was never set.
constexpr time_t kValidClock = 1700000000;

bool isAllocationError(int code)
{
    // esp-tls reports mbedTLS codes as negative numbers, with a low-level
    // code possibly added to a high-level one.
    code = code < 0 ? -code : code;
    for (int known : {-MBEDTLS_ERR_SSL_ALLOC_FAILED, -MBEDTLS_ERR_X509_ALLOC_FAILED, -MBEDTLS_ERR_PK_ALLOC_FAILED,
                      -MBEDTLS_ERR_ECP_ALLOC_FAILED, -MBEDTLS_ERR_MPI_ALLOC_FAILED}) {
        if (code == known || (code & ~0x7F) == known || (code & 0x7F) == known) return true;
    }
    return false;
}

/// -1, 0 or 1 as `a` is before, equal to or after `b`.
int compare(const mbedtls_x509_time& a, const struct tm& b)
{
    const int left[]  = {a.year, a.mon, a.day, a.hour, a.min, a.sec};
    const int right[] = {b.tm_year + 1900, b.tm_mon + 1, b.tm_mday, b.tm_hour, b.tm_min, b.tm_sec};
    for (int i = 0; i < 6; ++i) {
        if (left[i] != right[i]) return left[i] < right[i] ? -1 : 1;
    }
    return 0;
}

}  // namespace

Failure EspTlsIo::open(const char* host, int port, int timeout_ms)
{
    close();
    constexpr uint32_t kCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    const std::size_t free_internal = heap_caps_get_free_size(kCaps);
    const std::size_t largest       = heap_caps_get_largest_free_block(kCaps);
    os::logLine("[gemini] heap before tls: free=%u largest=%u", (unsigned)free_internal, (unsigned)largest);
    if (free_internal < kMinFreeInternal || largest < kMinLargestBlock) return Failure::NoMemory;

    _tls = esp_tls_init();
    if (!_tls) return Failure::NoMemory;

    // Set again each time: nothing else may have replaced or freed it since.
    arduino_esp_crt_bundle_set(kRootBundle);
    esp_tls_cfg_t config      = {};
    config.crt_bundle_attach  = arduino_esp_crt_bundle_attach;  // trusted roots, never "insecure"
    config.timeout_ms         = timeout_ms;
    config.skip_common_name   = false;  // the host name is checked against the certificate
    config.non_block          = false;
    const int connected = esp_tls_conn_new_sync(host, static_cast<int>(std::strlen(host)), port, &config, _tls);
    if (connected != 1) {
        int code = 0, flags = 0;
        esp_tls_get_and_clear_last_error(_tls->error_handle, &code, &flags);
        os::logLine("[gemini] tls connect failed: code=-0x%x flags=0x%x", (unsigned)(code < 0 ? -code : code),
                    (unsigned)flags);
        close();
        if (isAllocationError(code)) return Failure::NoMemory;
        if (flags != 0 || code == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED || code == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            return Failure::Certificate;
        }
        return Failure::NoInternet;
    }

    const Failure peer = checkPeer();
    if (peer != Failure::None) {
        close();
        return peer;
    }

    if (esp_tls_get_conn_sockfd(_tls, &_socket) != ESP_OK) _socket = -1;
    if (_socket >= 0) {
        const int enable = 1;  // activityEnd must not wait for an earlier ACK
        setsockopt(_socket, IPPROTO_TCP, TCP_NODELAY, &enable, sizeof(enable));
        timeval io = {5, 0};
        setsockopt(_socket, SOL_SOCKET, SO_RCVTIMEO, &io, sizeof(io));
        setsockopt(_socket, SOL_SOCKET, SO_SNDTIMEO, &io, sizeof(io));
    }
    os::logLine("[gemini] tls ready, heap free=%u", (unsigned)heap_caps_get_free_size(kCaps));
    return Failure::None;
}

Failure EspTlsIo::checkPeer()
{
    // The bundle verified the chain and the host name; make sure of it, and
    // check what this mbedTLS build leaves out: the dates.
    if (mbedtls_ssl_get_verify_result(&_tls->ssl) != 0) return Failure::Certificate;
    const mbedtls_x509_crt* chain = mbedtls_ssl_get_peer_cert(&_tls->ssl);
    const time_t now              = time(nullptr);
    struct tm utc {};
    if (!chain || now < kValidClock || !gmtime_r(&now, &utc)) return Failure::Certificate;
    for (const mbedtls_x509_crt* cert = chain; cert; cert = cert->next) {
        if (cert->raw.len == 0) continue;
        if (compare(cert->valid_from, utc) > 0 || compare(cert->valid_to, utc) < 0) {
            os::logLine("[gemini] certificate outside its validity dates");
            return Failure::Certificate;
        }
    }
    return Failure::None;
}

bool EspTlsIo::write(const uint8_t* data, std::size_t length, int timeout_ms)
{
    if (!_tls) return false;
    const uint32_t started = os::nowMs();
    std::size_t written    = 0;
    while (written < length) {
        const ssize_t result = esp_tls_conn_write(_tls, data + written, length - written);
        if (result > 0) {
            written += static_cast<std::size_t>(result);
            continue;
        }
        if (result != ESP_TLS_ERR_SSL_WANT_READ && result != ESP_TLS_ERR_SSL_WANT_WRITE) return false;
        if (os::nowMs() - started > static_cast<uint32_t>(timeout_ms)) return false;
        os::sleepMs(1);
    }
    return true;
}

int EspTlsIo::read(uint8_t* data, std::size_t capacity, int timeout_ms)
{
    if (!_tls) return -1;
    // Decrypted bytes may already be waiting inside mbedTLS; select() would
    // not see them.
    if (esp_tls_get_bytes_avail(_tls) <= 0 && _socket >= 0) {
        fd_set readable;
        FD_ZERO(&readable);
        FD_SET(_socket, &readable);
        timeval wait = {timeout_ms / 1000, (timeout_ms % 1000) * 1000};
        const int ready = select(_socket + 1, &readable, nullptr, nullptr, &wait);
        if (ready < 0) return -1;
        if (ready == 0) return 0;
    }
    const ssize_t result = esp_tls_conn_read(_tls, data, capacity);
    if (result > 0) return static_cast<int>(result);
    if (result == ESP_TLS_ERR_SSL_WANT_READ || result == ESP_TLS_ERR_SSL_WANT_WRITE) return 0;
    return -1;  // 0: closed by the server; anything else: broken
}

void EspTlsIo::close()
{
    if (_tls) esp_tls_conn_destroy(_tls);
    _tls    = nullptr;
    _socket = -1;
}

/* --------------------------------- Network -------------------------------- */

Failure BoardNetwork::up(const std::function<bool()>& stop)
{
    const uint32_t started = os::nowMs();
    while (WiFi.status() != WL_CONNECTED) {
        if (stop()) return Failure::None;
        if (os::nowMs() - started >= kWaitMs) {
            ecp::settings::WifiCredentials credentials{};
            return ecp::settings::get_wifi_credentials(credentials) ? Failure::WifiFailed : Failure::NoWifiConfig;
        }
        os::sleepMs(100);
    }
    return Failure::None;
}

bool BoardNetwork::linkUp()
{
    return WiFi.status() == WL_CONNECTED;
}

bool BoardNetwork::timeReady()
{
    return time(nullptr) >= kValidClock;
}

uint64_t BoardNetwork::unixTime()
{
    const time_t now = time(nullptr);
    return now >= kValidClock ? static_cast<uint64_t>(now) : 0;
}

}  // namespace gemini
