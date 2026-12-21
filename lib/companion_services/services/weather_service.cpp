#include "services/weather_service.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "services/backend_config.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>

#include "net/http_transport.h"
#include "services/http_json.h"
#endif

namespace companion {
namespace services {

namespace {
// One HTTPS weather request, verified handshake included, runs on this stack
// every 10 minutes on every page; its low-water mark is logged each time.
constexpr uint32_t TASK_STACK_BYTES = 6144;
}  // namespace

void WeatherService::begin()
{
    if (m_started.load(std::memory_order_acquire) ||
        m_start_failed.load(std::memory_order_acquire)) return;

#if defined(ARDUINO)
    m_result_mutex = xSemaphoreCreateMutex();
    if (!m_result_mutex) {
        Serial.println("[companion/weather] result mutex creation failed");
        m_start_failed.store(true, std::memory_order_release);
        return;
    }
    TaskHandle_t task = nullptr;
    const BaseType_t created = xTaskCreatePinnedToCore(
        [](void* arg) {
            static_cast<WeatherService*>(arg)->run_task();
        },
        "companion_weather", TASK_STACK_BYTES, this, 1, &task, 0);
    if (created != pdPASS || !task) {
        Serial.println("[companion/weather] task creation failed");
        vSemaphoreDelete(m_result_mutex);
        m_result_mutex = nullptr;
        m_start_failed.store(true, std::memory_order_release);
        return;
    }
    m_task = task;
    m_started.store(true, std::memory_order_release);
#else
    // Host builds exercise the parser without starting a scheduler task.
    m_started.store(true, std::memory_order_release);
#endif
}

void WeatherService::update(bool wifi_connected)
{
    if (!m_started.load(std::memory_order_acquire)) begin();
    if (!m_started.load(std::memory_order_acquire)) return;
    request_if_due(wifi_connected);
}

void WeatherService::request_if_due(bool wifi_connected)
{
    if (!wifi_connected || m_busy.load(std::memory_order_acquire)) return;

#if defined(ARDUINO)
    const uint32_t now = millis();
    if (m_last_request_ms != 0 && now - m_last_request_ms < 10UL * 60UL * 1000UL) {
        return;
    }
    m_last_request_ms = now;
#else
    // Host builds do not run a scheduler; they only exercise parsers and state.
    return;
#endif

    m_request_seq.fetch_add(1, std::memory_order_acq_rel);
}

bool WeatherService::consume(core::WeatherData& out)
{
    const uint32_t done = m_done_seq.load(std::memory_order_acquire);
    if (done == m_consumed_seq) return false;

#if defined(ARDUINO)
    if (!m_result_mutex || xSemaphoreTake(m_result_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return false;
    }
#endif
    const bool available = m_publish;
    if (available) {
        out = m_result;
        m_publish = false;
    }
#if defined(ARDUINO)
    xSemaphoreGive(m_result_mutex);
#endif
    m_consumed_seq = done;
    return available;
}

void WeatherService::run_task()
{
#if defined(ARDUINO)
    for (;;) {
        const uint32_t requested = m_request_seq.load(std::memory_order_acquire);
        const uint32_t done = m_done_seq.load(std::memory_order_acquire);
        if (requested != done) {
            m_busy.store(true, std::memory_order_release);
            if (m_result_mutex && xSemaphoreTake(m_result_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
                m_publish = false;
                xSemaphoreGive(m_result_mutex);
            }
            core::WeatherData fresh{};
            const bool available = fetch_once(m_city, fresh);
            if (available && m_result_mutex &&
                xSemaphoreTake(m_result_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
                m_result = fresh;
                m_publish = true;
                xSemaphoreGive(m_result_mutex);
            }
            m_done_seq.store(requested, std::memory_order_release);
            m_busy.store(false, std::memory_order_release);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
#endif
}

bool WeatherService::fetch_once(const char* city, core::WeatherData& out)
{
#if defined(ARDUINO)
    net::HttpTransport transport;  // declared first: outlives `http`
    HTTPClient http;
    char url[192];
    const int n = snprintf(url, sizeof(url), "%s/api/weather?city=%s",
                           backend_base_url(), city ? city : "Adelaide");
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(url)) {
        Serial.println("[companion/weather] URL too long");
        return false;
    }

    // Do not add an insecure TLS escape hatch here. The transport verifies an
    // https server against the board's root bundle; a board without one is
    // reported as a service failure instead of silently weakening security.
    if (!transport.begin(http, url)) {
        Serial.println("[companion/weather] HTTP begin failed");
        return false;
    }
    http.setConnectTimeout(3000);
    http.setTimeout(8000);
    const int code = transport.get(http, "companion/weather");
    bool parsed = false;
    if (code == HTTP_CODE_OK) {
        String payload = http.getString();
        parsed = parse_weather_json(payload.c_str(), out);
        if (!parsed) Serial.println("[companion/weather] response parse failed");
    } else {
        Serial.printf("[companion/weather] GET failed (%d)\n", code);
    }
    http.end();
    Serial.printf("[companion/weather] stack_hwm=%u/%u\n",
                  static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
                  static_cast<unsigned>(TASK_STACK_BYTES));
    return parsed;
#else
    (void)city;
    (void)out;
    return false;
#endif
}

}  // namespace services
}  // namespace companion
