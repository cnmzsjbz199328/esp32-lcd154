#include "xiaozhi_ws_session.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WebSocketsClient.h>
#include <WiFi.h>
#include <string.h>

namespace {

constexpr uint32_t HELLO_TIMEOUT_MS = 10000;
constexpr uint16_t DEFAULT_WSS_PORT = 443;
constexpr uint16_t DEFAULT_WS_PORT = 80;

WebSocketsClient s_client;
XzWsResult s_result = XzWsResult::Idle;
String s_error;
String s_host;
String s_path;
String s_headers;
bool s_started = false;
bool s_aborted = false;
bool s_close_requested = false;
bool s_close_report_pending = false;
uint32_t s_started_ms = 0;

bool parse_url(const String& url, bool& secure, uint16_t& port, String& host, String& path)
{
    size_t authority_start = 0;
    if (url.startsWith("wss://")) {
        secure = true;
        port = DEFAULT_WSS_PORT;
        authority_start = 6;
    } else if (url.startsWith("ws://")) {
        secure = false;
        port = DEFAULT_WS_PORT;
        authority_start = 5;
    } else {
        return false;
    }

    const int path_start = url.indexOf('/', authority_start);
    const int authority_end = path_start >= 0 ? path_start : url.length();
    if (authority_end <= static_cast<int>(authority_start)) return false;

    String authority = url.substring(authority_start, authority_end);
    const int colon = authority.lastIndexOf(':');
    if (colon > 0 && authority.indexOf(']') < 0) {
        const long parsed_port = authority.substring(colon + 1).toInt();
        if (parsed_port <= 0 || parsed_port > 65535) return false;
        port = static_cast<uint16_t>(parsed_port);
        authority = authority.substring(0, colon);
    }
    if (authority.length() == 0) return false;

    host = authority;
    path = path_start >= 0 ? url.substring(path_start) : "/";
    return path.length() > 0;
}

void set_error(const char* message)
{
    s_error = message ? message : "WebSocket error";
    s_result = XzWsResult::Error;
    Serial.printf("[xiaozhi/ws] %s\n", s_error.c_str());
}

void send_client_hello()
{
    const uint32_t heap_before = ESP.getFreeHeap();
    JsonDocument hello;
    hello["type"] = "hello";
    hello["version"] = 1;
    hello["features"]["mcp"] = true;
    hello["transport"] = "websocket";
    JsonObject audio = hello["audio_params"].to<JsonObject>();
    audio["format"] = "opus";
    audio["sample_rate"] = 16000;
    audio["channels"] = 1;
    audio["frame_duration"] = 60;

    String payload;
    const size_t serialized_bytes = serializeJson(hello, payload);
    Serial.printf("[xiaozhi/ws] hello payload bytes=%u serialized=%u free_heap_before=%u free_heap_after=%u\n",
                  static_cast<unsigned>(payload.length()),
                  static_cast<unsigned>(serialized_bytes),
                  static_cast<unsigned>(heap_before),
                  static_cast<unsigned>(ESP.getFreeHeap()));
    if (!s_client.sendTXT(payload)) {
        set_error("hello send failed");
        s_client.disconnect();
    }
}

void handle_text_frame(uint8_t* payload, size_t length)
{
    if (!payload || length == 0) return;

    JsonDocument document;
    const DeserializationError parse_error = deserializeJson(document, payload, length);
    if (parse_error) {
        Serial.printf("[xiaozhi/ws] ignored non-JSON text frame (%u bytes)\n",
                      static_cast<unsigned>(length));
        return;
    }

    const char* message_type = document["type"] | "";
    if (strcmp(message_type, "hello") == 0) {
        const char* session_id = document["session_id"] | "";
        const int sample_rate = document["audio_params"]["sample_rate"] | 0;
        Serial.printf("[xiaozhi/ws] server hello session=%s sample_rate=%d\n",
                      session_id, sample_rate);
        s_result = XzWsResult::HandshakeOk;
        s_close_requested = true;
        return;
    }

    // Phase 1 deliberately does not handle MCP, audio, TTS, or other server
    // messages. The server may send one immediately after hello; consume it
    // without letting it affect the handshake state.
    Serial.printf("[xiaozhi/ws] ignored server message type=%s (%u bytes)\n",
                  message_type, static_cast<unsigned>(length));
}

void web_socket_event(WStype_t type, uint8_t* payload, size_t length)
{
    switch (type) {
        case WStype_CONNECTED:
            Serial.println("[xiaozhi/ws] connected, sending hello");
            send_client_hello();
            break;

        case WStype_TEXT:
            handle_text_frame(payload, length);
            break;

        case WStype_DISCONNECTED:
            if (s_aborted || s_close_report_pending || s_result == XzWsResult::HandshakeOk ||
                s_result == XzWsResult::Error) {
                return;
            }
            if (payload && length > 0) {
                Serial.printf("[xiaozhi/ws] disconnected before server hello: %.*s\n",
                              static_cast<int>(length), reinterpret_cast<const char*>(payload));
            } else {
                Serial.println("[xiaozhi/ws] disconnected before server hello: no reason");
            }
            set_error("connection closed before server hello");
            break;

        case WStype_ERROR:
            if (!s_aborted) {
                Serial.printf("[xiaozhi/ws] transport event error (%u bytes)\n",
                              static_cast<unsigned>(length));
                set_error("WebSocket transport error");
                s_client.disconnect();
            }
            break;

        default:
            // Binary/ping/pong frames are intentionally not part of Phase 1.
            break;
    }
}

}  // namespace

void xiaozhi_ws_begin(const xz::WebsocketConfig& config)
{
    if (s_started) s_client.disconnect();

    s_started = true;
    s_aborted = false;
    s_close_requested = false;
    s_close_report_pending = false;
    s_result = XzWsResult::Connecting;
    s_error = "";
    s_started_ms = millis();

    bool secure = false;
    uint16_t port = 0;
    if (!parse_url(config.url, secure, port, s_host, s_path)) {
        set_error("unsupported WebSocket URL");
        return;
    }

    const String client_id = xz::get_or_create_client_id();
    String authorization = config.token;
    if (!authorization.startsWith("Bearer ")) authorization = "Bearer " + authorization;
    s_headers = "Authorization: " + authorization;
    s_headers += "\r\nProtocol-Version: 1";
    s_headers += "\r\nDevice-Id: " + WiFi.macAddress();
    s_headers += "\r\nClient-Id: " + client_id;

    s_client.onEvent(web_socket_event);
    if (secure) {
        // WebSockets 2.7.3's ESP32 beginSSL(..., nullptr, ...) selects its
        // insecure TLS branch. Replace this with beginSslWithCA or a pinned
        // certificate before production use.
        s_client.beginSSL(s_host.c_str(), port, s_path.c_str(), nullptr, "");
    } else {
        s_client.begin(s_host.c_str(), port, s_path.c_str(), "");
    }
    s_client.setExtraHeaders(s_headers.c_str());
    const String local_ip = WiFi.localIP().toString();
    Serial.printf("[xiaozhi/ws] begin host=%s port=%u path=%s wifi_status=%d ip=%s free_heap=%u\n",
                  s_host.c_str(), static_cast<unsigned>(port), s_path.c_str(),
                  static_cast<int>(WiFi.status()), local_ip.c_str(),
                  static_cast<unsigned>(ESP.getFreeHeap()));
    // Do not leave a background reconnect loop running after this one-shot
    // Phase 1 handshake attempt; xiaozhi_ws_step stops polling on failure.
    s_client.setReconnectInterval(60000);
}

XzWsResult xiaozhi_ws_step()
{
    if (!s_started) return s_result;
    if (s_result == XzWsResult::Idle || s_result == XzWsResult::Closed ||
        s_result == XzWsResult::Error) {
        return s_result;
    }

    if (s_close_report_pending) {
        s_close_report_pending = false;
        s_result = XzWsResult::Closed;
        return s_result;
    }

    s_client.loop();

    if (s_result == XzWsResult::Connecting &&
        millis() - s_started_ms > HELLO_TIMEOUT_MS) {
        s_client.disconnect();
        const String local_ip = WiFi.localIP().toString();
        Serial.printf("[xiaozhi/ws] hello timeout after %lu ms wifi_status=%d ip=%s\n",
                      static_cast<unsigned long>(millis() - s_started_ms),
                      static_cast<int>(WiFi.status()), local_ip.c_str());
        set_error("server hello timeout");
        return s_result;
    }

    if (s_close_requested && s_result == XzWsResult::HandshakeOk) {
        s_close_requested = false;
        s_close_report_pending = true;
        s_client.disconnect();
        // Keep HandshakeOk visible for this tick so the UI can render the
        // successful protocol milestone before the next tick reports Closed.
    }
    return s_result;
}

const char* xiaozhi_ws_error()
{
    return s_error.c_str();
}

void xiaozhi_ws_abort()
{
    if (s_started) s_client.disconnect();
    s_aborted = true;
    s_started = false;
    s_close_requested = false;
    s_close_report_pending = false;
    s_result = XzWsResult::Closed;
}
