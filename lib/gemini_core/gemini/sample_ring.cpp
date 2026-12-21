/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c core/sample_ring.cpp.
 */
#include "sample_ring.h"
#include <algorithm>

namespace gemini {

void SampleRing::attach(int16_t* storage, std::size_t capacity)
{
    std::lock_guard<std::mutex> lock(_mutex);
    _storage  = storage;
    _capacity = storage ? capacity : 0;
    _head = _size = _peak = 0;
    if (++_epoch == 0) _epoch = 1;
}

uint32_t SampleRing::restart()
{
    std::lock_guard<std::mutex> lock(_mutex);
    _head = _size = 0;
    if (++_epoch == 0) _epoch = 1;
    return _epoch;
}

bool SampleRing::isCurrent(uint32_t epoch) const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return epoch == _epoch;
}

int SampleRing::write(uint32_t epoch, const int16_t* samples, std::size_t count)
{
    std::lock_guard<std::mutex> lock(_mutex);
    if (epoch != _epoch) return kStale;
    count           = std::min(count, _capacity - _size);
    std::size_t pos = _head + _size;
    if (pos >= _capacity) pos -= _capacity;
    for (std::size_t i = 0; i < count; ++i) {
        _storage[pos] = samples[i];
        if (++pos == _capacity) pos = 0;
    }
    _size += count;
    _peak = std::max(_peak, _size);
    return static_cast<int>(count);
}

int SampleRing::read(uint32_t epoch, int16_t* samples, std::size_t count)
{
    std::lock_guard<std::mutex> lock(_mutex);
    if (epoch != _epoch) return kStale;
    count = std::min(count, _size);
    for (std::size_t i = 0; i < count; ++i) {
        samples[i] = _storage[_head];
        if (++_head == _capacity) _head = 0;
    }
    _size -= count;
    return static_cast<int>(count);
}

std::size_t SampleRing::size() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _size;
}

std::size_t SampleRing::peak() const
{
    std::lock_guard<std::mutex> lock(_mutex);
    return _peak;
}

}  // namespace gemini
