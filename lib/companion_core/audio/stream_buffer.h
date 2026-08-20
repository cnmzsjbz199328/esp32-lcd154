#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace audio {

// Single-producer/single-consumer ring. Storage is supplied by the board so a
// later decoder can place a bounded 64 KiB buffer in PSRAM without new/malloc.
class StreamBuffer {
public:
    void init(uint8_t* storage, size_t capacity) {
        m_data = storage;
        m_capacity = capacity;
        reset();
    }
    void reset() { m_write = 0; m_read = 0; m_overruns = 0; m_underruns = 0; }
    bool valid() const { return m_data != nullptr && m_capacity > 1; }
    size_t capacity() const { return m_capacity; }
    size_t used() const {
        return m_write >= m_read ? m_write - m_read : m_capacity - m_read + m_write;
    }
    size_t free_space() const { return m_capacity > 0 ? m_capacity - used() - 1 : 0; }
    float fill_ratio() const {
        return m_capacity > 1 ? static_cast<float>(used()) /
            static_cast<float>(m_capacity - 1) : 0.0f;
    }
    uint32_t overruns() const { return m_overruns; }
    uint32_t underruns() const { return m_underruns; }
    bool empty() const { return m_write == m_read; }

    size_t write(const uint8_t* src, size_t len) {
        if (!valid() || !src || len == 0) return 0;
        const size_t room = free_space();
        if (len > room) { ++m_overruns; len = room; }
        if (len == 0) return 0;
        copy_in(m_write, src, len);
        m_write = advance(m_write, len);
        return len;
    }

    size_t read(uint8_t* dst, size_t len) {
        if (!valid() || !dst || len == 0) return 0;
        const size_t available = used();
        if (len > available) { ++m_underruns; len = available; }
        if (len == 0) return 0;
        copy_out(m_read, dst, len);
        m_read = advance(m_read, len);
        return len;
    }

    size_t peek(uint8_t* dst, size_t len) const {
        if (!valid() || !dst || len == 0) return 0;
        if (len > used()) len = used();
        if (len == 0) return 0;
        copy_out(m_read, dst, len);
        return len;
    }

    size_t discard(size_t len) {
        if (!valid()) return 0;
        if (len > used()) len = used();
        m_read = advance(m_read, len);
        return len;
    }

private:
    size_t advance(size_t index, size_t amount) const {
        index += amount;
        while (index >= m_capacity) index -= m_capacity;
        return index;
    }
    void copy_in(size_t index, const uint8_t* src, size_t len) {
        const size_t first = (m_capacity - index < len) ? m_capacity - index : len;
        memcpy(m_data + index, src, first);
        if (first < len) memcpy(m_data, src + first, len - first);
    }
    void copy_out(size_t index, uint8_t* dst, size_t len) const {
        const size_t first = (m_capacity - index < len) ? m_capacity - index : len;
        memcpy(dst, m_data + index, first);
        if (first < len) memcpy(dst + first, m_data, len - first);
    }

    uint8_t* m_data{nullptr};
    size_t m_capacity{0};
    volatile size_t m_write{0};
    volatile size_t m_read{0};
    uint32_t m_overruns{0};
    uint32_t m_underruns{0};
};

}  // namespace audio
