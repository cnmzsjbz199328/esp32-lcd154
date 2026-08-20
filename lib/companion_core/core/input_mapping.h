#pragma once

#include <cstring>

#include "core/types.h"

namespace core {

// The board adapter uses this mapping for both local buttons and BLE remote
// keys. Touch gestures are translated to the same IntentType values by the
// board touch adapter, so an app never needs to know which input transported
// the event.
inline IntentType intent_type_for_companion_key(const char* key)
{
    if (!key) return IntentType::NONE;
    if (std::strcmp(key, "down") == 0) return IntentType::SWIPE_DOWN;
    if (std::strcmp(key, "up") == 0) return IntentType::SWIPE_UP;
    if (std::strcmp(key, "right") == 0) return IntentType::APP_NEXT;
    if (std::strcmp(key, "left") == 0) return IntentType::APP_PREV;
    if (std::strcmp(key, "enter") == 0 || std::strcmp(key, "space") == 0) {
        return IntentType::TAP;
    }
    if (std::strcmp(key, "back") == 0) return IntentType::LONG_PRESS;
    return IntentType::NONE;
}

}  // namespace core
