#ifndef CORE_VOICE_STATE_H
#define CORE_VOICE_STATE_H

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace core {

enum class VoiceState {
    IDLE = 0,
    LISTENING,
    THINKING,
    SPEAKING
};

/**
 * @brief A single dialog message (sender + text).
 * Fixed-size char arrays — no heap allocation.
 */
struct DialogMessage {
    char sender[8]{};   // "USER\0" or "AI\0"
    char text[64]{};    // UTF-8, truncated to 63 BYTES max (~21 CJK characters)
};

/**
 * @brief Voice assistant state machine and fixed-capacity dialog ring buffer.
 *
 * MEMORY: Stores at most MAX_DIALOGS messages in a stack-allocated array.
 * No std::string or std::vector — safe for 60 FPS render loop.
 */
class VoiceAssistantEngine {
public:
    static constexpr uint8_t MAX_DIALOGS = 4;

    VoiceAssistantEngine() {
        // Seed the transcript so the panel is not blank on first entry. Deliberately
        // no sample readings here: a canned "气温 20°C" is indistinguishable on
        // screen from a real one, and it survived long past the demo it was for.
        // ASCII, not Chinese. LovyanGFX's and M5GFX's default fonts carry no CJK
        // glyphs, so the Chinese seed these lines used to hold rendered as
        // mojibake on every target — and at 60 bytes it also ran off the right
        // edge of even the 240x240 panel. copyUtf8() below and the codepoint-
        // aware clipping in render::GfxCanvas are still correct and still needed:
        // real transcript text arrives from the assistant at runtime. Restore
        // Chinese here once a CJK font is loaded into the PSRAM font cache.
        addDialog("USER", "What can you do?");
        addDialog("AI",   "Weather, timers");
    }

    VoiceState getState() const { return m_state; }
    void setState(VoiceState s) { m_state = s; }

    uint8_t getDialogCount() const { return m_count; }

    // Logical index: 0 is the OLDEST retained message, getDialogCount()-1 the newest.
    // Must offset by m_head — once the ring wraps, slot 0 is no longer the oldest.
    const DialogMessage& getDialog(uint8_t index) const {
        return m_dialogs[(m_head + index) % MAX_DIALOGS];
    }

    void addDialog(const char* sender, const char* text) {
        uint8_t slot = (m_head + m_count) % MAX_DIALOGS;
        if (m_count == MAX_DIALOGS) {
            // Ring full: overwrite oldest entry, advance head
            m_head = (m_head + 1) % MAX_DIALOGS;
        } else {
            m_count++;
        }
        copyUtf8(m_dialogs[slot].sender, sizeof(m_dialogs[slot].sender), sender);
        copyUtf8(m_dialogs[slot].text,   sizeof(m_dialogs[slot].text),   text);
    }

    const char* getStateStr() const {
        switch (m_state) {
            // 18 characters: the 128x128 panel fits 19 from this label's inset.
            case VoiceState::IDLE:      return "IDLE (SAY XIAOZHI)";
            case VoiceState::LISTENING: return "LISTENING...";
            case VoiceState::THINKING:  return "THINKING...";
            case VoiceState::SPEAKING:  return "SPEAKING...";
        }
        return "IDLE";
    }

private:
    // Copy `src` into a fixed dst[dstSize] buffer, always NUL-terminated.
    //
    // Dialog text is UTF-8 and a CJK codepoint is 3 bytes, so a plain strncpy at
    // the buffer limit can slice a codepoint in half and leave a trailing
    // mojibake glyph on screen. Back the cut off to the last codepoint boundary:
    // continuation bytes match 0b10xxxxxx, so walk back while we are on one.
    static void copyUtf8(char* dst, std::size_t dstSize, const char* src) {
        std::size_t limit = dstSize - 1; // reserve the NUL
        std::size_t n = 0;
        while (n < limit && src[n] != '\0') ++n;

        if (src[n] != '\0') {
            // Truncation happened — do not leave a partial codepoint behind.
            while (n > 0 && (static_cast<unsigned char>(src[n]) & 0xC0) == 0x80) --n;
        }

        std::memcpy(dst, src, n);
        dst[n] = '\0';
    }

    VoiceState    m_state{VoiceState::IDLE};
    DialogMessage m_dialogs[MAX_DIALOGS]{};  // fixed-size ring buffer
    uint8_t       m_head{0};                 // oldest entry index
    uint8_t       m_count{0};               // number of valid entries
};

} // namespace core

#endif // CORE_VOICE_STATE_H
