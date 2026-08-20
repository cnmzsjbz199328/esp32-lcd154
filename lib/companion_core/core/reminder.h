#ifndef CORE_REMINDER_H
#define CORE_REMINDER_H

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cctype>
#include "core/music_track.h"

namespace core {

struct ReminderItem {
    uint32_t id{0};
    uint8_t  hour{0};      // 0-23
    uint8_t  minute{0};    // 0-59
    char     title[24]{};
    char     category[8]{"VOICE"};
    bool     enabled{true};
    bool     firedToday{false};
};

class ReminderManager {
public:
    static constexpr size_t MAX_ITEMS = 8;
    static constexpr uint32_t SERIAL_MAGIC = 0x52454D31; // "REM1"

    ReminderManager() = default;

    bool add(uint8_t h, uint8_t m, const char* title, const char* category = "VOICE") {
        if (m_count >= MAX_ITEMS || h > 23 || m > 59) return false;

        ReminderItem& item = m_items[m_count++];
        item.id = m_nextId++;
        item.hour = h;
        item.minute = m;
        copyFixed(item.title, sizeof(item.title), title);
        copyFixed(item.category, sizeof(item.category), category);
        item.enabled = true;
        item.firedToday = false;
        m_dirty = true;
        return true;
    }

    bool removeById(uint32_t id) {
        for (size_t i = 0; i < m_count; ++i) {
            if (m_items[i].id == id) {
                for (size_t j = i; j + 1 < m_count; ++j) {
                    m_items[j] = m_items[j + 1];
                }
                m_count--;
                m_dirty = true;
                return true;
            }
        }
        return false;
    }

    // Returns index if found, -1 otherwise.
    int findByQuery(const char* timeStr /*"HH:MM" or nullptr*/, const char* keyword /*or nullptr*/) const {
        if (m_count == 0) return -1;

        int reqH = -1, reqM = -1;
        if (timeStr && strlen(timeStr) >= 5) {
            reqH = (timeStr[0] - '0') * 10 + (timeStr[1] - '0');
            reqM = (timeStr[3] - '0') * 10 + (timeStr[4] - '0');
        }

        for (size_t i = 0; i < m_count; ++i) {
            const auto& item = m_items[i];
            bool timeMatch = (reqH < 0) || (item.hour == reqH && item.minute == reqM);
            bool keyMatch = true;

            if (keyword && keyword[0] != '\0') {
                keyMatch = (ciStrstr(item.title, keyword) != nullptr);
            }

            if (timeMatch && keyMatch && (reqH >= 0 || (keyword && keyword[0] != '\0'))) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void toggle(uint32_t id) {
        for (size_t i = 0; i < m_count; ++i) {
            if (m_items[i].id == id) {
                m_items[i].enabled = !m_items[i].enabled;
                m_dirty = true;
                break;
            }
        }
    }

    bool isDirty() const { return m_dirty; }
    void clearDirty() { m_dirty = false; }

    // Tick per second. Returns index of newly fired item, or -1.
    int tick(uint8_t hour, uint8_t minute, uint8_t second) {
        (void)second;
        // Midnight reset
        if (hour == 0 && minute == 0 && m_lastHour == 23) {
            for (size_t i = 0; i < m_count; ++i) {
                m_items[i].firedToday = false;
            }
        }
        m_lastHour = hour;

        for (size_t i = 0; i < m_count; ++i) {
            auto& item = m_items[i];
            if (item.enabled && !item.firedToday && item.hour == hour && item.minute == minute) {
                item.firedToday = true;
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    size_t count() const { return m_count; }
    const ReminderItem& at(size_t i) const { return m_items[i]; }

    size_t serialize(uint8_t* dst, size_t cap) const {
        size_t needed = sizeof(uint32_t) + sizeof(uint32_t) + m_count * sizeof(ReminderItem);
        if (cap < needed || dst == nullptr) return 0;

        uint32_t magic = SERIAL_MAGIC;
        uint32_t cnt = static_cast<uint32_t>(m_count);
        memcpy(dst, &magic, sizeof(magic));
        memcpy(dst + sizeof(magic), &cnt, sizeof(cnt));
        if (m_count > 0) {
            memcpy(dst + sizeof(magic) + sizeof(cnt), m_items, m_count * sizeof(ReminderItem));
        }
        return needed;
    }

    bool deserialize(const uint8_t* src, size_t len) {
        if (src == nullptr || len < sizeof(uint32_t) * 2) return false;

        uint32_t magic = 0, cnt = 0;
        memcpy(&magic, src, sizeof(magic));
        memcpy(&cnt, src + sizeof(magic), sizeof(cnt));

        if (magic != SERIAL_MAGIC || cnt > MAX_ITEMS) return false;
        size_t needed = sizeof(uint32_t) * 2 + cnt * sizeof(ReminderItem);
        if (len < needed) return false;

        m_count = cnt;
        if (m_count > 0) {
            memcpy(m_items, src + sizeof(uint32_t) * 2, m_count * sizeof(ReminderItem));
        }

        uint32_t maxId = 1;
        for (size_t i = 0; i < m_count; ++i) {
            if (m_items[i].id >= maxId) maxId = m_items[i].id + 1;
        }
        m_nextId = maxId;
        return true;
    }

private:
    static const char* ciStrstr(const char* haystack, const char* needle) {
        if (!haystack || !needle) return nullptr;
        if (!*needle) return haystack;
        for (; *haystack; ++haystack) {
            if (tolower((unsigned char)*haystack) == tolower((unsigned char)*needle)) {
                const char *h = haystack + 1, *n = needle + 1;
                while (*h && *n && tolower((unsigned char)*h) == tolower((unsigned char)*n)) {
                    ++h; ++n;
                }
                if (!*n) return haystack;
            }
        }
        return nullptr;
    }

    ReminderItem m_items[MAX_ITEMS]{};
    size_t m_count{0};
    uint32_t m_nextId{1};
    uint8_t m_lastHour{0};
    bool m_dirty{false};
};

} // namespace core

#endif // CORE_REMINDER_H
