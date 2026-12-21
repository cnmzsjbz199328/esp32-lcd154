/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c core/device_port.h for
 * the ESP32-S3-Touch-LCD-1.54: only brightness and volume can be set, there is
 * no countdown, no SD card tool and no note taking.
 */
#pragma once
#include <cstddef>
#include <cstdint>

namespace gemini {

/// Brightness and volume, both in percent.
enum class Setting : uint8_t { Brightness, Volume };
inline constexpr int kSettingCount = 2;

struct LocalTime {
    int year, month, day;  // 2026, 1..12, 1..31
    int hour, minute;
    int weekday;  // 0 is Sunday
};

/// Screen-relative axes: x to the right, y to the top, z out of the screen.
struct Motion {
    float x, y, z;   // g; a device at rest reads +1 on the axis that points up
    float rotation;  // degrees per second, all axes together
};

/// Best results of the games on this board; 0 means none yet.
struct Records {
    int melon_best        = 0;  // points
    int racer_best_lap_ms = 0;
    int starship_best     = 0;  // points
};

/// Something that takes too long for the UI task: a WiFi scan.
struct Job {
    enum Kind : uint8_t { Networks };
    Kind kind = Networks;
};

struct JobResult {
    enum Status : uint8_t { Ok, NoMemory, ScanFailed };
    Status status  = Ok;
    int count      = 0;   // everything found, shown or not
    char text[200] = {};  // networks, strongest first
};

/**
 * @brief Everything the assistant's tools may read or change on the device.
 *
 * Called on the UI task, and no call takes longer than a few milliseconds.
 */
class DevicePort {
public:
    virtual ~DevicePort() = default;

    virtual bool readSetting(Setting setting, int& value) = 0;
    /// Lasts until the next reboot; the stored value stays as it is.
    virtual bool writeSetting(Setting setting, int value) = 0;

    virtual bool readClock(LocalTime& time) = 0;
    virtual int batteryPercent()            = 0;  // negative: unknown
    virtual int signalDbm()                 = 0;  // 0: unknown
    virtual bool readMotion(Motion& motion) = 0;
    virtual void readRecords(Records& out)  = 0;

    /// False if it cannot start: one is still running, or there is no memory.
    virtual bool startJob(const Job& job) = 0;
    /// True once, when the job has ended.
    virtual bool jobDone(JobResult& result) = 0;
};

}  // namespace gemini
