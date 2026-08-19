#pragma once

#include "xiaozhi_storage.h"

enum class XzWsResult {
    Idle,
    Connecting,
    HandshakeOk,
    Closed,
    Error,
};

// Start one WebSocket attempt with the persisted activation credentials.
void xiaozhi_ws_begin(const xz::WebsocketConfig& config);

// Poll the client and advance the handshake/close state machine.
XzWsResult xiaozhi_ws_step();

const char* xiaozhi_ws_error();

// Stop the attempt and release the socket before leaving the UI page.
void xiaozhi_ws_abort();
