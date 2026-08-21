#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

// Single-producer/single-consumer byte ring over a caller-owned buffer.
// Exactly one task may call push()/available_for_write() (the producer) and
// exactly one other task may call pop()/available_for_read() (the consumer);
// reset() must only run while both sides are idle (a track boundary, with
// the producer parked -- see bsp_mp3.cpp/bsp_aac.cpp callers). Used to move
// blocking network reads onto a separate task from the one feeding I2S, so
// a slow read stalls only the buffer's fill level, never the audio output
// (Phase 6 step 3, AAC_MP4_PHASE1B_IMPLEMENTATION_PLAN.md).
class SpscByteRing {
public:
    void init(uint8_t *buffer, size_t capacity)
    {
        m_buf = buffer;
        m_cap = capacity;
        reset();
    }

    void reset()
    {
        m_head.store(0, std::memory_order_relaxed);
        m_tail.store(0, std::memory_order_relaxed);
    }

    size_t available_for_read() const
    {
        const size_t tail = m_tail.load(std::memory_order_acquire);
        const size_t head = m_head.load(std::memory_order_relaxed);
        return tail - head;
    }

    size_t available_for_write() const
    {
        const size_t head = m_head.load(std::memory_order_acquire);
        const size_t tail = m_tail.load(std::memory_order_relaxed);
        return m_cap - (tail - head);
    }

    // Producer only. Returns bytes actually written (may be less than len).
    size_t push(const uint8_t *src, size_t len)
    {
        const size_t space = available_for_write();
        const size_t n = len < space ? len : space;
        if (n == 0) return 0;
        const size_t tail = m_tail.load(std::memory_order_relaxed) % m_cap;
        const size_t first = n < (m_cap - tail) ? n : (m_cap - tail);
        memcpy(m_buf + tail, src, first);
        if (n > first) memcpy(m_buf, src + first, n - first);
        m_tail.fetch_add(n, std::memory_order_release);
        return n;
    }

    // Consumer only. Returns bytes actually read (may be less than len).
    // `dst` may be null to discard the bytes instead of copying them out.
    size_t pop(uint8_t *dst, size_t len)
    {
        const size_t avail = available_for_read();
        const size_t n = len < avail ? len : avail;
        if (n == 0) return 0;
        const size_t head = m_head.load(std::memory_order_relaxed) % m_cap;
        const size_t first = n < (m_cap - head) ? n : (m_cap - head);
        if (dst) {
            memcpy(dst, m_buf + head, first);
            if (n > first) memcpy(dst + first, m_buf, n - first);
        }
        m_head.fetch_add(n, std::memory_order_release);
        return n;
    }

private:
    uint8_t *m_buf{nullptr};
    size_t m_cap{0};
    std::atomic<size_t> m_head{0};
    std::atomic<size_t> m_tail{0};
};
