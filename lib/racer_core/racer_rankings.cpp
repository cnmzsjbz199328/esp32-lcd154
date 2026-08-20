#include "racer_rankings.h"

#include <string.h>

namespace racer {
namespace {

constexpr uint8_t kFormatVersion = 1;
constexpr size_t kHeaderBytes = 8;
constexpr size_t kEntryBytes = 16;
constexpr size_t kCrcOffset = kHeaderBytes + kRankingEntryCount * kEntryBytes;

void put_u16(uint8_t* dst, uint16_t value)
{
    dst[0] = static_cast<uint8_t>(value & 0xFFU);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
}

void put_u32(uint8_t* dst, uint32_t value)
{
    dst[0] = static_cast<uint8_t>(value & 0xFFU);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
    dst[2] = static_cast<uint8_t>((value >> 16) & 0xFFU);
    dst[3] = static_cast<uint8_t>((value >> 24) & 0xFFU);
}

uint16_t get_u16(const uint8_t* src)
{
    return static_cast<uint16_t>(src[0]) |
           static_cast<uint16_t>(static_cast<uint16_t>(src[1]) << 8);
}

uint32_t get_u32(const uint8_t* src)
{
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

}  // namespace

uint32_t racer_crc32(const uint8_t* data, size_t length)
{
    uint32_t crc = 0xFFFFFFFFUL;
    for (size_t i = 0; i < length; ++i) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; ++bit) {
            crc = (crc & 1U) ? (crc >> 1) ^ 0xEDB88320UL : crc >> 1;
        }
    }
    return crc ^ 0xFFFFFFFFUL;
}

RacerRankings::RacerRankings()
    : _count(0)
{
    clear();
}

void RacerRankings::clear()
{
    _count = 0;
    for (size_t i = 0; i < kRankingEntryCount; ++i) _entries[i] = RacerRunResult();
}

bool RacerRankings::better(const RacerRunResult& lhs, const RacerRunResult& rhs)
{
    if (lhs.score != rhs.score) return lhs.score > rhs.score;
    if (lhs.total_time_ms != rhs.total_time_ms) return lhs.total_time_ms < rhs.total_time_ms;
    if (lhs.best_lap_ms != rhs.best_lap_ms) return lhs.best_lap_ms < rhs.best_lap_ms;
    return false;
}

bool RacerRankings::equal(const RacerRunResult& lhs, const RacerRunResult& rhs)
{
    return lhs.score == rhs.score && lhs.total_time_ms == rhs.total_time_ms &&
           lhs.best_lap_ms == rhs.best_lap_ms && lhs.collisions == rhs.collisions &&
           lhs.mode == rhs.mode;
}

bool RacerRankings::insert(const RacerRunResult& result, uint8_t& rank)
{
    rank = 0;
    if (result.total_time_ms == 0 || result.best_lap_ms == 0) return false;
    size_t position = _count;
    for (size_t i = 0; i < _count; ++i) {
        if (equal(_entries[i], result)) return false;
        if (better(result, _entries[i])) {
            position = i;
            break;
        }
    }
    if (position >= kRankingEntryCount) return false;
    const size_t new_count = _count < kRankingEntryCount ? _count + 1 : kRankingEntryCount;
    for (size_t i = new_count - 1; i > position; --i) _entries[i] = _entries[i - 1];
    _entries[position] = result;
    _count = static_cast<uint8_t>(new_count);
    rank = static_cast<uint8_t>(position + 1);
    return true;
}

size_t RacerRankings::encode(uint8_t* dst, size_t capacity) const
{
    if (!dst || capacity < kRankingBlobSize) return 0;
    dst[0] = 'R'; dst[1] = 'C'; dst[2] = 'R'; dst[3] = '1';
    dst[4] = kFormatVersion;
    dst[5] = _count;
    put_u16(dst + 6, 0);
    for (size_t i = 0; i < kRankingEntryCount; ++i) {
        const size_t offset = kHeaderBytes + i * kEntryBytes;
        put_u32(dst + offset, _entries[i].score);
        put_u32(dst + offset + 4, _entries[i].total_time_ms);
        put_u32(dst + offset + 8, _entries[i].best_lap_ms);
        put_u16(dst + offset + 12, _entries[i].collisions);
        dst[offset + 14] = _entries[i].mode;
        dst[offset + 15] = 0;
    }
    put_u32(dst + kCrcOffset, racer_crc32(dst, kCrcOffset));
    return kRankingBlobSize;
}

bool RacerRankings::decode(const uint8_t* data, size_t length)
{
    clear();
    if (!data || length != kRankingBlobSize) return false;
    if (data[0] != 'R' || data[1] != 'C' || data[2] != 'R' || data[3] != '1' ||
        data[4] != kFormatVersion || data[6] != 0 || data[7] != 0 ||
        data[5] > kRankingEntryCount) return false;
    if (get_u32(data + kCrcOffset) != racer_crc32(data, kCrcOffset)) return false;

    const uint8_t count = data[5];
    RacerRunResult decoded[kRankingEntryCount];
    for (size_t i = 0; i < kRankingEntryCount; ++i) {
        const size_t offset = kHeaderBytes + i * kEntryBytes;
        decoded[i].score = get_u32(data + offset);
        decoded[i].total_time_ms = get_u32(data + offset + 4);
        decoded[i].best_lap_ms = get_u32(data + offset + 8);
        decoded[i].collisions = get_u16(data + offset + 12);
        decoded[i].mode = data[offset + 14];
        if (data[offset + 15] != 0) return false;
        if (i >= count) {
            if (decoded[i].score != 0 || decoded[i].total_time_ms != 0 ||
                decoded[i].best_lap_ms != 0 || decoded[i].collisions != 0 || decoded[i].mode != 0) {
                return false;
            }
        } else if (decoded[i].total_time_ms == 0 || decoded[i].best_lap_ms == 0 ||
                   decoded[i].best_lap_ms > decoded[i].total_time_ms) {
            return false;
        }
    }
    for (size_t i = 1; i < count; ++i) {
        if (better(decoded[i], decoded[i - 1])) return false;
    }
    for (size_t i = 0; i < count; ++i) _entries[i] = decoded[i];
    _count = count;
    return true;
}

}  // namespace racer
