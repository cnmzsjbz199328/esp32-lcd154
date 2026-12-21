#include "chat_draft.h"
#include "utf8.h"
#include <cstring>

namespace gemini {

void ChatDraft::clear()
{
    std::memset(_text, 0, sizeof(_text));
    _size = 0;
}

bool ChatDraft::append(const char* text)
{
    bool complete = true;
    for (std::size_t left = std::strlen(text); left > 0;) {
        const auto c             = static_cast<unsigned char>(*text);
        std::size_t length       = validUtf8Length(text, left);
        if (length == 0) {  // not UTF-8: skip one byte
            complete = false;
            ++text;
            --left;
            continue;
        }
        if (_size + length > kMax) return false;
        if (c < 0x20 || c == 0x7F) {
            _text[_size++] = ' ';
        } else {
            std::memcpy(_text + _size, text, length);
            _size += length;
        }
        _text[_size] = '\0';
        text += length;
        left -= length;
    }
    return complete;
}

bool ChatDraft::assign(const char* text)
{
    clear();
    return append(text);
}

void ChatDraft::backspace()
{
    if (_size == 0) return;
    do {
        --_size;
    } while (_size > 0 && (static_cast<unsigned char>(_text[_size]) & 0xC0) == 0x80);
    _text[_size] = '\0';
}

bool ChatDraft::blank() const
{
    for (std::size_t i = 0; i < _size; ++i) {
        if (_text[i] != ' ') return false;
    }
    return true;
}

}  // namespace gemini
