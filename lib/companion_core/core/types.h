#ifndef CORE_TYPES_H
#define CORE_TYPES_H

#include <cstdint>

namespace core {

// User interaction events (Touch gestures / hardware buttons)
enum class IntentType {
    NONE = 0,
    TAP,
    DOUBLE_TAP,
    LONG_PRESS,
    SWIPE_LEFT,
    SWIPE_RIGHT,
    SWIPE_UP,
    SWIPE_DOWN,
    BUTTON_CLICK,
    VOICE_WAKE,
    VOICE_END,
    // Global navigation between sub-apps. Emitted only by the platform input
    // layer and consumed by AppRouter itself — never forwarded to an IApp, so
    // sub-apps cannot accidentally swallow the only way out of them.
    APP_PREV,
    APP_NEXT
};

struct Intent {
    IntentType type{IntentType::NONE};
    // Coordinates are in the shared 240x240 DESIGN space, not physical pixels.
    // The platform input layer inverse-maps raw touch samples through the
    // active render::Viewport before constructing an Intent, so sub-apps can
    // compare against the same numbers their layouts are written in.
    int16_t x{0};
    int16_t y{0};
    uint32_t timestamp{0};
    bool hasPoint{false};
};

// Screen dimensions for target (Waveshare 1.54" 240x240 LCD)
constexpr int16_t SCREEN_WIDTH = 240;
constexpr int16_t SCREEN_HEIGHT = 240;

// Color helper (RGB565 format for embedded LCDs).
//
// The palette of record is COLORS in simulator/simulator.js — CLAUDE.md makes
// the desktop simulator the reference for rendering. Each entry below encodes
// its sRGB spec as (r>>3)<<11 | (g>>2)<<5 | (b>>3); the trailing hex is what
// the value actually renders back as, which differs slightly from the spec
// wherever RGB565 cannot represent the low bits.
struct Color565 {
    static constexpr uint16_t BLACK       = 0x0000; // spec #000000 -> #000000
    static constexpr uint16_t WHITE       = 0xFFFF; // spec #FFFFFF -> #FFFFFF
    static constexpr uint16_t CYBER_BLUE  = 0x07FF; // spec #00FFFF -> #00FFFF
    static constexpr uint16_t CYBER_PURPLE= 0xB81F; // spec #BB00FF -> #BD00FF
    static constexpr uint16_t CYBER_GREEN = 0x07EC; // spec #00FF66 -> #00FF63
    static constexpr uint16_t CYBER_ORANGE= 0xFC40; // spec #FF8800 -> #FF8A00
    static constexpr uint16_t CYBER_RED   = 0xF90A; // spec #FF2255 -> #FF2052
    static constexpr uint16_t DARK_BG     = 0x0842; // spec #080810 -> #080810
    static constexpr uint16_t CARD_BG     = 0x18E5; // spec #181C28 -> #181C29
    static constexpr uint16_t CARD_BORDER = 0x2989; // spec #2A3048 -> #29304A
    static constexpr uint16_t TEXT_MUTED  = 0x8410; // spec #808080 -> #848284
};

} // namespace core

#endif // CORE_TYPES_H
