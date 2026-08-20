#include "starship_rankings.h"

#include <string.h>

namespace starship {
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

uint32_t starship_crc32(const uint8_t* data, size_t length)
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

StarshipRankings::StarshipRankings() : _count(0)
{
    clear();
}

void StarshipRankings::clear()
{
    _count = 0;
    for (size_t i = 0; i < kRankingEntryCount; ++i) _entries[i] = StarshipRunResult();
}

bool StarshipRankings::better(const StarshipRunResult& lhs, const StarshipRunResult& rhs)
{
    if (lhs.deaths != rhs.deaths) return lhs.deaths < rhs.deaths;
    if (lhs.score != rhs.score) return lhs.score > rhs.score;
    return false;
}

bool StarshipRankings::equal(const StarshipRunResult& lhs, const StarshipRunResult& rhs)
{
    return lhs.deaths == rhs.deaths && lhs.score == rhs.score;
}

bool StarshipRankings::insert(const StarshipRunResult& result, uint8_t& rank)
{
    rank = 0;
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

size_t StarshipRankings::encode(uint8_t* dst, size_t capacity) const
{
    if (!dst || capacity < kRankingBlobSize) return 0;
    dst[0] = 'S'; dst[1] = 'H'; dst[2] = 'P'; dst[3] = '1';
    dst[4] = kFormatVersion;
    dst[5] = _count;
    put_u16(dst + 6, 0);
    for (size_t i = 0; i < kRankingEntryCount; ++i) {
        const size_t offset = kHeaderBytes + i * kEntryBytes;
        put_u32(dst + offset, _entries[i].score);
        put_u32(dst + offset + 4, _entries[i].elapsed_ms);
        put_u16(dst + offset + 8, _entries[i].deaths);
        dst[offset + 10] = _entries[i].sectors_cleared;
        dst[offset + 11] = _entries[i].mode;
        put_u32(dst + offset + 12, 0);
    }
    put_u32(dst + kCrcOffset, starship_crc32(dst, kCrcOffset));
    return kRankingBlobSize;
}

bool StarshipRankings::decode(const uint8_t* data, size_t length)
{
    clear();
    if (!data || length != kRankingBlobSize) return false;
    if (data[0] != 'S' || data[1] != 'H' || data[2] != 'P' || data[3] != '1' ||
        data[4] != kFormatVersion || data[6] != 0 || data[7] != 0 ||
        data[5] > kRankingEntryCount) {
        return false;
    }
    if (get_u32(data + kCrcOffset) != starship_crc32(data, kCrcOffset)) return false;

    const uint8_t count = data[5];
    StarshipRunResult decoded[kRankingEntryCount];
    for (size_t i = 0; i < kRankingEntryCount; ++i) {
        const size_t offset = kHeaderBytes + i * kEntryBytes;
        decoded[i].score = get_u32(data + offset);
        decoded[i].elapsed_ms = get_u32(data + offset + 4);
        decoded[i].deaths = get_u16(data + offset + 8);
        decoded[i].sectors_cleared = data[offset + 10];
        decoded[i].mode = data[offset + 11];
        if (get_u32(data + offset + 12) != 0) return false;  // entry reserved must be 0
        if (i >= count) {
            if (decoded[i].score != 0 || decoded[i].elapsed_ms != 0 ||
                decoded[i].deaths != 0 || decoded[i].sectors_cleared != 0 ||
                decoded[i].mode != 0) {
                return false;
            }
        }
    }
    // Reject any blob whose entries are not already sorted best-first, even
    // if it carries a syntactically valid (attacker-recomputed) CRC over
    // forged, out-of-order data.
    for (size_t i = 1; i < count; ++i) {
        if (better(decoded[i], decoded[i - 1])) return false;
    }
    for (size_t i = 0; i < count; ++i) _entries[i] = decoded[i];
    _count = count;
    return true;
}

}  // namespace starship
