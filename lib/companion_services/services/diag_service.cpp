#include "services/diag_service.h"

#include <stdio.h>
#include <string.h>

#include "services/backend_config.h"

#if defined(ARDUINO)
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFi.h>

#include "net/http_transport.h"
#endif

namespace companion {
namespace services {

namespace {
// One HTTPS /health request, verified handshake included, runs on this stack;
// its low-water mark is logged after every sweep that reached the network.
constexpr uint32_t TASK_STACK_BYTES = 6144;
}  // namespace

void DiagService::begin()
{
    if (m_started.load(std::memory_order_acquire) ||
        m_start_failed.load(std::memory_order_acquire)) return;
#if defined(ARDUINO)
    m_result_mutex = xSemaphoreCreateMutex();
    if (!m_result_mutex) {
        Serial.println("[companion/diag] result mutex creation failed");
        m_start_failed.store(true, std::memory_order_release);
        return;
    }
    TaskHandle_t task = nullptr;
    const BaseType_t created = xTaskCreatePinnedToCore(
        [](void* arg) { static_cast<DiagService*>(arg)->run_task(); },
        "companion_diag", TASK_STACK_BYTES, this, 1, &task, 0);
    if (created != pdPASS || !task) {
        Serial.println("[companion/diag] task creation failed");
        vSemaphoreDelete(m_result_mutex);
        m_result_mutex = nullptr;
        m_start_failed.store(true, std::memory_order_release);
        return;
    }
    m_task = task;
#else
    // Host builds do not run a scheduler; the UI tests drive the app directly.
#endif
    m_started.store(true, std::memory_order_release);
}

void DiagService::request(bool wifi_connected)
{
    begin();
    if (!m_started.load(std::memory_order_acquire) ||
        m_running.load(std::memory_order_acquire)) return;
    if (m_done_seq.load(std::memory_order_acquire) != m_consumed_seq) return;
    m_wifi_connected.store(wifi_connected, std::memory_order_release);
    m_request_seq.fetch_add(1, std::memory_order_acq_rel);
}

bool DiagService::consume(DiagResult& result)
{
    const uint32_t done = m_done_seq.load(std::memory_order_acquire);
    if (done == m_consumed_seq) return false;
#if defined(ARDUINO)
    if (!m_result_mutex || xSemaphoreTake(m_result_mutex, pdMS_TO_TICKS(20)) != pdTRUE) {
        return false;
    }
#endif
    if (m_result_index >= m_result_count) {
        m_consumed_seq = done;
#if defined(ARDUINO)
        xSemaphoreGive(m_result_mutex);
#endif
        return false;
    }
    result = m_results[m_result_index++];
    if (m_result_index >= m_result_count) m_consumed_seq = done;
#if defined(ARDUINO)
    xSemaphoreGive(m_result_mutex);
#endif
    return true;
}

void DiagService::run_task()
{
#if defined(ARDUINO)
    for (;;) {
        const uint32_t requested = m_request_seq.load(std::memory_order_acquire);
        const uint32_t done = m_done_seq.load(std::memory_order_acquire);
        if (requested != done) {
            m_running.store(true, std::memory_order_release);
            run_sweep(m_wifi_connected.load(std::memory_order_acquire));
            m_done_seq.store(requested, std::memory_order_release);
            m_running.store(false, std::memory_order_release);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
#endif
}

void DiagService::run_sweep(bool wifi_connected)
{
    DiagResult results[4]{};
    constexpr uint8_t result_count = 4;

    for (uint8_t i = 0; i < result_count; ++i) {
        results[i].item = i;
        results[i].outcome = DiagOutcome::FAILED;
        results[i].detail[0] = '\0';
    }
    results[0].outcome = wifi_connected ? DiagOutcome::OK : DiagOutcome::FAILED;
    results[3].outcome = DiagOutcome::SKIPPED;

#if defined(ARDUINO)
    snprintf(results[0].detail, sizeof(results[0].detail),
             wifi_connected ? "RSSI %d dBm" : "WiFi not connected",
             wifi_connected ? WiFi.RSSI() : 0);
    if (wifi_connected) {
        const IPAddress gateway = WiFi.gatewayIP();
        snprintf(results[1].detail, sizeof(results[1].detail),
                 "%u.%u.%u.%u", gateway[0], gateway[1], gateway[2], gateway[3]);

        net::HttpTransport transport;  // declared first: outlives `http`
        HTTPClient http;
        char url[160];
        snprintf(url, sizeof(url), "%s/health", backend_base_url());
        if (transport.begin(http, url)) {
            http.setConnectTimeout(3000);
            http.setTimeout(5000);
            const int code = transport.get(http, "companion/diag");
            results[2].outcome = (code >= 200 && code < 300)
                ? DiagOutcome::OK : DiagOutcome::FAILED;
            snprintf(results[2].detail, sizeof(results[2].detail),
                     "HTTP %d", code);
            http.end();
        } else {
            snprintf(results[2].detail, sizeof(results[2].detail), "HTTP begin failed");
        }
        snprintf(results[3].detail, sizeof(results[3].detail),
                 "UNVERIFIED: transport retained");
        Serial.printf("[companion/diag] stack_hwm=%u/%u\n",
                      static_cast<unsigned>(uxTaskGetStackHighWaterMark(nullptr)),
                      static_cast<unsigned>(TASK_STACK_BYTES));
    } else {
        snprintf(results[1].detail, sizeof(results[1].detail), "No gateway");
        snprintf(results[2].detail, sizeof(results[2].detail), "WiFi required");
        snprintf(results[3].detail, sizeof(results[3].detail), "UNVERIFIED: offline");
    }
#else
    snprintf(results[0].detail, sizeof(results[0].detail), "Host");
    snprintf(results[1].detail, sizeof(results[1].detail), "Host gateway");
    snprintf(results[2].detail, sizeof(results[2].detail), "Host worker");
    snprintf(results[3].detail, sizeof(results[3].detail), "UNVERIFIED");
#endif

#if defined(ARDUINO)
    if (m_result_mutex && xSemaphoreTake(m_result_mutex, pdMS_TO_TICKS(20)) == pdTRUE) {
#endif
        memcpy(m_results, results, sizeof(results));
        m_result_count = result_count;
        m_result_index = 0;
#if defined(ARDUINO)
        xSemaphoreGive(m_result_mutex);
    }
#endif
}

}  // namespace services
}  // namespace companion
