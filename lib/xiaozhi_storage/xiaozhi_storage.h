#pragma once

#include <Arduino.h>

namespace xz {

// First call generates and persists one RFC 4122 version 4 UUID. Every later
// call returns the same client id.
String get_or_create_client_id();

// Persisted WebSocket credentials returned by the activation endpoint.
// activated is false when either value is missing.
struct WebsocketConfig {
    bool activated;
    String url;
    String token;
};

bool get_websocket_config(WebsocketConfig& out);
bool set_websocket_config(const char* url, const char* token);

// Debug/rebinding helper: remove the client id and saved WebSocket config.
void clear_all();

}  // namespace xz
