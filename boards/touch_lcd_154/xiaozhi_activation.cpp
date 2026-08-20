#include "xiaozhi_activation.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>
#include <string.h>

#include "bsp.h"
#include "xiaozhi_storage.h"

namespace {

constexpr const char* OTA_URL = "https://api.tenclass.net/xiaozhi/ota/";
constexpr uint32_t POLL_INTERVAL_MS = 4000;
constexpr uint32_t HTTP_TIMEOUT_MS = 10000;

bool s_started = false;
uint32_t s_next_poll_ms = 0;
XzActivationResult s_result = XzActivationResult::Pending;
String s_code;
String s_error;

bool poll_due()
{
    return static_cast<int32_t>(millis() - s_next_poll_ms) >= 0;
}

void set_error(const String& message)
{
    s_error = message;
    s_result = XzActivationResult::Error;
    Serial.printf("[xiaozhi/activation] %s\n", s_error.c_str());
}

String application_version()
{
    String version = String(BSP_BOARD_VER_MAJOR);
    version += ".";
    version += BSP_BOARD_VER_MINOR;
    version += ".";
    version += BSP_BOARD_VER_PATCH;
    return version;
}

bool post_ota()
{
    const String client_id = xz::get_or_create_client_id();
    const String device_id = WiFi.macAddress();
    Serial.println("[xiaozhi/activation] OTA identity ready");

    JsonDocument request;
    request["version"] = 2;
    request["language"] = "zh-CN";
    request["flash_size"] = ESP.getFlashChipSize();
    request["minimum_free_heap_size"] = String(ESP.getFreeHeap());
    request["mac_address"] = device_id;
    request["uuid"] = client_id;
    request["chip_model_name"] = "esp32s3";

    esp_chip_info_t chip_info{};
    esp_chip_info(&chip_info);
    JsonObject chip = request["chip_info"].to<JsonObject>();
    chip["model"] = static_cast<int>(chip_info.model);
    chip["cores"] = chip_info.cores;
    chip["revision"] = chip_info.revision;
    chip["features"] = chip_info.features;

    JsonObject application = request["application"].to<JsonObject>();
    application["name"] = BSP_BOARD_ID;
    application["version"] = application_version();
    application["compile_time"] = String(__DATE__) + " " + __TIME__;
    application["idf_version"] = "arduino";

    request["board"]["type"] = BSP_BOARD_ID;

    String body;
    serializeJson(request, body);

    WiFiClientSecure client;
    // Phase 1 deliberately skips certificate verification. Before production
    // use, replace this with api.tenclass.net's CA or a certificate pin.
    client.setInsecure();

    HTTPClient http;
    http.setTimeout(HTTP_TIMEOUT_MS);
    if (!http.begin(client, OTA_URL)) {
        set_error("HTTP begin failed");
        return false;
    }
    http.addHeader("Activation-Version", "1");
    http.addHeader("Device-Id", device_id);
    http.addHeader("Client-Id", client_id);
    http.addHeader("User-Agent", "touch_lcd_154/0.23");
    http.addHeader("Accept-Language", "zh-CN");
    http.addHeader("Content-Type", "application/json");

    const int status = http.POST(body);
    if (status != HTTP_CODE_OK) {
        String message = "HTTP status ";
        message += status;
        http.end();
        set_error(message);
        return false;
    }

    const String response = http.getString();
    http.end();

    JsonDocument document;
    const DeserializationError parse_error = deserializeJson(document, response);
    if (parse_error) {
        set_error("invalid OTA JSON");
        return false;
    }

    // The activation object is authoritative. A websocket object may also be
    // present in an unbound response, but it must not be treated as activated.
    JsonVariant activation = document["activation"];
    if (!activation.isNull()) {
        s_code = activation["code"] | "";
        if (s_code.length() == 0) {
            set_error("activation code missing");
            return false;
        }
        s_result = XzActivationResult::NeedsBinding;
        s_error = "";
        Serial.printf("[xiaozhi/activation] binding code: %s\n", s_code.c_str());
        return true;
    }

    const char* ws_url = document["websocket"]["url"] | "";
    const char* ws_token = document["websocket"]["token"] | "";
    if (!xz::set_websocket_config(ws_url, ws_token)) {
        set_error("websocket credentials missing");
        return false;
    }

    s_result = XzActivationResult::Activated;
    s_error = "";
    const bool is_test_token = strcmp(ws_token, "test-token") == 0;
    Serial.printf("[xiaozhi/activation] activated ws_url=%s token_len=%u token_kind=%s\n",
                  ws_url, static_cast<unsigned>(strlen(ws_token)),
                  is_test_token ? "test-token" : "other");
    return true;
}

}  // namespace

XzActivationResult xiaozhi_activation_step()
{
    if (!s_started) {
        s_started = true;
        s_next_poll_ms = 0;
        s_result = XzActivationResult::Pending;
        s_code = "";
        s_error = "";
    }

    xz::WebsocketConfig config{};
    if (xz::get_websocket_config(config)) {
        s_result = XzActivationResult::Activated;
        s_error = "";
        return s_result;
    }

    if (WiFi.status() != WL_CONNECTED) {
        s_result = XzActivationResult::Pending;
        return s_result;
    }

    if (!poll_due()) return s_result;
    s_next_poll_ms = millis() + POLL_INTERVAL_MS;
    post_ota();
    return s_result;
}

const char* xiaozhi_activation_code()
{
    return s_code.c_str();
}

const char* xiaozhi_activation_error()
{
    return s_error.c_str();
}
