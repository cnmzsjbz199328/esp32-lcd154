// The question being typed: on the touch keyboard, with the board's buttons or
// from a BLE controller (input.key "char"/"backspace", or input.text with the
// session "gemini.chat"). All of them edit this one draft, so every input path
// behaves the same.
#pragma once
#include "live_messages.h"
#include <cstddef>

namespace gemini {

class ChatDraft {
public:
    static constexpr std::size_t kMax = kMaxTextBytes;

    void clear();
    /// Appends whole valid UTF-8 characters while they fit; control characters
    /// become spaces. False if anything was left out.
    bool append(const char* text);
    /// Replaces the draft; false if anything was left out.
    bool assign(const char* text);
    /// Removes the last character, however many bytes it has.
    void backspace();

    const char* text() const
    {
        return _text;
    }
    std::size_t size() const
    {
        return _size;
    }
    bool empty() const
    {
        return _size == 0;
    }
    /// Only spaces so far: nothing worth sending.
    bool blank() const;

private:
    char _text[kMax + 1] = {};
    std::size_t _size    = 0;
};

}  // namespace gemini
