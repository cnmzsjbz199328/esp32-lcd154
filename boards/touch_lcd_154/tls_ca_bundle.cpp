// The board's TLS trust store: Mozilla's root list, embedded by
// board_build.embed_files in platformio.ini (regenerate it with
// tools/gemini/gen_crt_bundle.py; Arduino-ESP32 2.0.17 ships none).
//
// Gemini (esp_tls) and every companion_services HTTPS request
// (WiFiClientSecure) check server chains through the same
// arduino_esp_crt_bundle_* code, which keeps ONE global index of the bundle.
// arduino_esp_crt_bundle_set() -- and WiFiClientSecure::setCACertBundle(),
// which calls it -- frees that index and builds a new one, so calling it per
// connection let one task free the index while another task's handshake was
// binary-searching it (the weather poll runs on every page, beside Radio and
// Gemini). The index is therefore built exactly once, here, and never
// replaced: see bsp_tls_ca_bundle() in bsp.h.

#include <Arduino.h>
#include <atomic>
#include <esp_crt_bundle.h>  // WiFiClientSecure's copy of ESP-IDF's bundle check

#include "bsp.h"

namespace {

extern const uint8_t kBundleStart[] asm("_binary_boards_touch_lcd_154_certs_x509_crt_bundle_bin_start");
extern const uint8_t kBundleEnd[] asm("_binary_boards_touch_lcd_154_certs_x509_crt_bundle_bin_end");

enum : uint8_t { NOT_INSTALLED = 0, INSTALLING, INSTALLED, UNUSABLE };
std::atomic<uint8_t> s_state{NOT_INSTALLED};

// The bundle starts with a 2-byte big-endian certificate count, then one
// record per certificate: name length (2), key length (2), name, key.
// Walk it once so a truncated or empty file is refused rather than indexed.
unsigned count_certificates()
{
    const size_t size = static_cast<size_t>(kBundleEnd - kBundleStart);
    if (size < 2) return 0;
    const unsigned count = static_cast<unsigned>(kBundleStart[0] << 8 | kBundleStart[1]);
    size_t at = 2;
    for (unsigned i = 0; i < count; ++i) {
        if (size - at < 4) return 0;
        const size_t name_len = static_cast<size_t>(kBundleStart[at] << 8 | kBundleStart[at + 1]);
        const size_t key_len = static_cast<size_t>(kBundleStart[at + 2] << 8 | kBundleStart[at + 3]);
        at += 4;
        if (size - at < name_len + key_len) return 0;
        at += name_len + key_len;
    }
    return count;
}

}  // namespace

extern "C" const uint8_t* bsp_tls_ca_bundle(void)
{
    uint8_t state = s_state.load(std::memory_order_acquire);
    if (state == INSTALLED) return kBundleStart;
    if (state == UNUSABLE) return nullptr;

    uint8_t expected = NOT_INSTALLED;
    if (s_state.compare_exchange_strong(expected, INSTALLING, std::memory_order_acq_rel)) {
        const unsigned count = count_certificates();
        if (count == 0) {
            Serial.println("[tls] root bundle unusable; TLS requests will fail");
            s_state.store(UNUSABLE, std::memory_order_release);
            return nullptr;
        }
        // If its index allocation fails, the bundle check has no CA chain and
        // every verified handshake fails (mbedTLS requires one) -- closed, not open.
        arduino_esp_crt_bundle_set(kBundleStart);
        Serial.printf("[tls] root bundle installed: %u certificates\n", count);
        s_state.store(INSTALLED, std::memory_order_release);
        return kBundleStart;
    }

    // Another task is installing it right now.
    while ((state = s_state.load(std::memory_order_acquire)) == INSTALLING) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    return state == INSTALLED ? kBundleStart : nullptr;
}
