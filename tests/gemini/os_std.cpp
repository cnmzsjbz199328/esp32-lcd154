// os_port on the PC: the C++ standard library stands in for FreeRTOS.
#include "gemini/os_port.h"
#include <chrono>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace gemini {
namespace os {

namespace {

struct QueueImpl {
    std::size_t item_size;
    unsigned length;
    std::deque<std::vector<uint8_t>> items;
    mutable std::mutex mutex;
    std::condition_variable changed;
};

struct TaskImpl {
    std::thread thread;
};

}  // namespace

uint32_t nowMs()
{
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now() - start).count());
}

void sleepMs(uint32_t ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

void randomBytes(void* out, std::size_t length)
{
    static std::mt19937 generator(12345);
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    auto* bytes = static_cast<uint8_t*>(out);
    for (std::size_t i = 0; i < length; ++i) bytes[i] = static_cast<uint8_t>(generator());
}

}  // namespace os
}  // namespace gemini

// Everything the link logs, so the tests can check that no key is ever in it.
std::mutex g_log_mutex;
std::string g_log;

namespace gemini {
namespace os {

void logLine(const char* format, ...)
{
    char line[256];
    va_list args;
    va_start(args, format);
    std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    std::lock_guard<std::mutex> lock(g_log_mutex);
    g_log += line;
    g_log += '\n';
}

Queue::Queue(unsigned length, std::size_t item_size) : _impl(new QueueImpl{item_size, length, {}, {}, {}})
{
}

Queue::~Queue()
{
    delete static_cast<QueueImpl*>(_impl);
}

bool Queue::send(const void* item, uint32_t wait_ms)
{
    auto* q = static_cast<QueueImpl*>(_impl);
    std::unique_lock<std::mutex> lock(q->mutex);
    if (!q->changed.wait_for(lock, std::chrono::milliseconds(wait_ms), [q] { return q->items.size() < q->length; })) {
        return false;
    }
    const auto* bytes = static_cast<const uint8_t*>(item);
    q->items.emplace_back(bytes, bytes + q->item_size);
    q->changed.notify_all();
    return true;
}

bool Queue::receive(void* item, uint32_t wait_ms)
{
    auto* q = static_cast<QueueImpl*>(_impl);
    std::unique_lock<std::mutex> lock(q->mutex);
    if (!q->changed.wait_for(lock, std::chrono::milliseconds(wait_ms), [q] { return !q->items.empty(); })) {
        return false;
    }
    std::memcpy(item, q->items.front().data(), q->item_size);
    q->items.pop_front();
    q->changed.notify_all();
    return true;
}

void Queue::reset()
{
    auto* q = static_cast<QueueImpl*>(_impl);
    std::lock_guard<std::mutex> lock(q->mutex);
    q->items.clear();
    q->changed.notify_all();
}

unsigned Queue::waiting() const
{
    auto* q = static_cast<QueueImpl*>(_impl);
    std::lock_guard<std::mutex> lock(q->mutex);
    return static_cast<unsigned>(q->items.size());
}

Task::~Task()
{
    join();
}

bool Task::start(const char* name, uint32_t stack_bytes, int priority, void (*entry)(void*), void* arg)
{
    if (_impl) return false;
    auto* task   = new TaskImpl;
    task->thread = std::thread(entry, arg);
    _impl        = task;
    return true;
}

void Task::join()
{
    auto* task = static_cast<TaskImpl*>(_impl);
    if (!task) return;
    if (task->thread.joinable()) task->thread.join();
    delete task;
    _impl = nullptr;
}

}  // namespace os
}  // namespace gemini
