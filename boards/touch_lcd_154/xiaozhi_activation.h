#pragma once

enum class XzActivationResult {
    Pending,
    NeedsBinding,
    Activated,
    Error,
};

// One small non-blocking state-machine tick. HTTPClient itself may spend up
// to its configured timeout inside a request; this function never delays or
// busy-waits and schedules the next request internally.
XzActivationResult xiaozhi_activation_step();

const char* xiaozhi_activation_code();
const char* xiaozhi_activation_error();
