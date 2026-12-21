// The little an OS has to offer the Gemini link: a clock, sleeping, fixed-size
// queues, one task, random bytes and a log line. Implemented with FreeRTOS on
// the board (boards/touch_lcd_154/gemini_os.cpp) and with the C++ standard
// library on the PC (tests/gemini/os_std.cpp), so the same link code runs in
// both places.
#pragma once
#include <cstddef>
#include <cstdint>

namespace gemini {
namespace os {

uint32_t nowMs();
void sleepMs(uint32_t ms);
void randomBytes(void* out, std::size_t length);
/// One diagnostic line. Callers never pass a key, a request or a header.
void logLine(const char* format, ...)
#if defined(__GNUC__)
    __attribute__((format(printf, 1, 2)))
#endif
    ;

/// FIFO of items of one size, safe between two tasks. Copies items in and out.
class Queue {
public:
    Queue(unsigned length, std::size_t item_size);
    ~Queue();
    Queue(const Queue&)            = delete;
    Queue& operator=(const Queue&) = delete;

    bool ok() const
    {
        return _impl != nullptr;
    }
    bool send(const void* item, uint32_t wait_ms);
    bool receive(void* item, uint32_t wait_ms);
    void reset();
    unsigned waiting() const;

private:
    void* _impl = nullptr;
};

/// One worker task. join() waits until entry() has returned.
class Task {
public:
    Task() = default;
    ~Task();
    Task(const Task&)            = delete;
    Task& operator=(const Task&) = delete;

    bool start(const char* name, uint32_t stack_bytes, int priority, void (*entry)(void*), void* arg);
    void join();
    bool started() const
    {
        return _impl != nullptr;
    }

private:
    void* _impl = nullptr;
};

}  // namespace os
}  // namespace gemini
