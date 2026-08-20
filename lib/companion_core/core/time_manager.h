#ifndef CORE_TIME_MANAGER_H
#define CORE_TIME_MANAGER_H

#include <cstdint>
#include <cstdio>

namespace core {

/**
 * @brief Simulated real-time clock with accumulator-based tick.
 *
 * MEMORY: All formatted strings use internal char[] buffers.
 * No heap allocations occur on any call path — safe for 60 FPS render loop.
 */
class TimeManager {
public:
    struct DateTime {
        uint16_t year{2026};
        uint8_t  month{8};
        uint8_t  day{2};
        uint8_t  hours{10};
        uint8_t  minutes{38};
        uint8_t  seconds{0};
        uint8_t  weekday{7}; // 1=Mon … 7=Sun. Recomputed from the date by the ctor.
    };

    // Sakamoto's algorithm. Returns 1=Mon … 7=Sun to match DateTime::weekday.
    // Deriving this from the date keeps the two from drifting apart: the old
    // hardcoded default claimed SAT while 2026-08-02 is in fact a Sunday.
    static uint8_t weekdayFromDate(uint16_t year, uint8_t month, uint8_t day) {
        static const uint8_t MONTH_OFFSET[] = {0,3,2,5,0,3,5,1,4,6,2,4};
        if (month < 1 || month > 12) return 7;
        int y = static_cast<int>(year);
        if (month < 3) y -= 1;
        int w = (y + y/4 - y/100 + y/400 + MONTH_OFFSET[month - 1] + day) % 7; // 0=Sun
        return (w == 0) ? 7 : static_cast<uint8_t>(w);
    }

    TimeManager() {
        m_dt.weekday = weekdayFromDate(m_dt.year, m_dt.month, m_dt.day);
        rebuildCache();
    }

    void update(float deltaTimeSeconds) {
        m_uptimeSeconds += deltaTimeSeconds;
        m_subSecondAcc  += deltaTimeSeconds;

        bool ticked = false;
        while (m_subSecondAcc >= 1.0f) {
            m_subSecondAcc -= 1.0f;
            tickSecond();
            ticked = true;
        }
        if (ticked) rebuildCache();
    }

    void syncFrom(uint16_t y, uint8_t mo, uint8_t d, uint8_t h, uint8_t mi, uint8_t s) {
        m_dt.year = y;
        m_dt.month = mo;
        m_dt.day = d;
        m_dt.hours = h;
        m_dt.minutes = mi;
        m_dt.seconds = s;
        m_dt.weekday = weekdayFromDate(m_dt.year, m_dt.month, m_dt.day);
        m_subSecondAcc = 0.0f;
        m_synced = true;
        rebuildCache();
    }

    bool isSynced() const { return m_synced; }

    const DateTime& getDateTime() const { return m_dt; }
    float getUptimeSeconds()       const { return m_uptimeSeconds; }

    // Returns pointer to internal buffer — valid until next update() call.
    const char* getFormattedTime() const { return m_timeBuf; }
    const char* getFormattedDate() const { return m_dateBuf; }
    const char* getWeekdayStr()    const { return m_weekBuf; }

    // Full "HH:MM:SS | YYYY-MM-DD [DDD]" combined string — used by render.
    const char* getFormattedDateTime() const { return m_fullBuf; }

private:
    static const char* weekdayName(uint8_t wd) {
        static const char* WEEKS[] = {"MON","TUE","WED","THU","FRI","SAT","SUN"};
        return (wd >= 1 && wd <= 7) ? WEEKS[wd - 1] : "SUN";
    }

    // Days in each month (non-leap). Index 0 unused; month 1..12.
    static uint8_t daysInMonth(uint8_t month, uint16_t year) {
        static const uint8_t DAYS[] = {0, 31,28,31,30,31,30,31,31,30,31,30,31};
        if (month == 2) {
            bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
            return leap ? 29 : 28;
        }
        if (month >= 1 && month <= 12) return DAYS[month];
        return 30;
    }

    void tickSecond() {
        m_dt.seconds++;
        if (m_dt.seconds < 60) return;

        m_dt.seconds = 0;
        m_dt.minutes++;
        if (m_dt.minutes < 60) return;

        m_dt.minutes = 0;
        m_dt.hours++;
        if (m_dt.hours < 24) return;

        m_dt.hours = 0;
        m_dt.weekday = static_cast<uint8_t>((m_dt.weekday % 7) + 1);
        m_dt.day++;
        if (m_dt.day <= daysInMonth(m_dt.month, m_dt.year)) return;

        m_dt.day = 1;
        m_dt.month++;
        if (m_dt.month <= 12) return;

        m_dt.month = 1;
        m_dt.year++;
    }

    // Rebuild all static char[] caches after a tick. Called at most once per second.
    void rebuildCache() {
        std::snprintf(m_timeBuf, sizeof(m_timeBuf), "%02d:%02d:%02d",
                      m_dt.hours, m_dt.minutes, m_dt.seconds);
        std::snprintf(m_dateBuf, sizeof(m_dateBuf), "%04d-%02d-%02d",
                      m_dt.year, m_dt.month, m_dt.day);
        const char* wd = weekdayName(m_dt.weekday);
        std::snprintf(m_weekBuf, sizeof(m_weekBuf), "%s", wd);
        std::snprintf(m_fullBuf, sizeof(m_fullBuf), "%s | %s [%s]",
                      m_timeBuf, m_dateBuf, m_weekBuf);
    }

    DateTime m_dt;
    float    m_uptimeSeconds{0.0f};
    float    m_subSecondAcc{0.0f};
    bool     m_synced{false};

    // Stack-allocated format caches — zero heap allocations.
    char m_timeBuf[12]{};   // "HH:MM:SS\0"
    char m_dateBuf[12]{};   // "YYYY-MM-DD\0"
    char m_weekBuf[4]{};    // "MON\0"
    char m_fullBuf[36]{};   // "HH:MM:SS | YYYY-MM-DD [DDD]\0"
};

} // namespace core

#endif // CORE_TIME_MANAGER_H
