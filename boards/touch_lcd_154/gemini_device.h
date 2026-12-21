// What Gemini's tools may read and change on this board (gemini::DevicePort).
#pragma once
#include "gemini/device_port.h"

#include <cstdint>

// The launcher keeps the brightness and volume the Settings page shows
// (interactive_test.cpp). Gemini changes them through these, so the Settings
// page stays right; neither writes NVS, so a change lasts until reboot.
void launcher_apply_brightness(uint8_t percent);
void launcher_apply_volume(uint8_t percent);

namespace gemini {

class BoardDevice : public DevicePort {
public:
    bool readSetting(Setting setting, int& value) override;
    bool writeSetting(Setting setting, int value) override;
    bool readClock(LocalTime& time) override;
    int batteryPercent() override;
    int signalDbm() override;
    bool readMotion(Motion& motion) override;
    void readRecords(Records& out) override;
    bool startJob(const Job& job) override;
    bool jobDone(JobResult& result) override;

    /// Called when Gemini closes: a scan still running is forgotten.
    void abandonJobs();

private:
    bool _scanning = false;
};

}  // namespace gemini
