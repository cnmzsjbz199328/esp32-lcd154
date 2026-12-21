#include "gemini_device.h"

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include <cmath>

#include "audio.h"
#include "bsp_pins.h"
#include "display.h"
#include "gemini/network_list.h"
#include "imu.h"
#include "nvs_settings.h"
#include "racer_rankings.h"
#include "starship_rankings.h"

int bsp_battery_level(void);  // board.cpp

namespace gemini {

namespace {

constexpr time_t kValidClock = 1700000000;
// QMI8658 as configured in imu.cpp: +-8 g, and +-512 dps (64 LSB/dps; only
// used to tell whether the device is still).
constexpr float kAccelPerG  = BSP_QMI8658_ACC_LSB_PER_G;
constexpr float kGyroPerDps = 64.0f;

}  // namespace

bool BoardDevice::readSetting(Setting setting, int& value)
{
    if (setting == Setting::Brightness) {
        value = bsp_display_get_brightness();
        return value >= 0;
    }
    return bsp_audio_get_volume(&value);
}

bool BoardDevice::writeSetting(Setting setting, int value)
{
    if (value < 0 || value > 100) return false;
    if (setting == Setting::Brightness) {
        launcher_apply_brightness(static_cast<uint8_t>(value));
    } else {
        launcher_apply_volume(static_cast<uint8_t>(value));
    }
    return true;  // the dispatcher reads the hardware back to confirm it
}

bool BoardDevice::readClock(LocalTime& out)
{
    const time_t now = time(nullptr);
    struct tm local {};
    if (now < kValidClock || !localtime_r(&now, &local)) return false;
    out.year    = local.tm_year + 1900;
    out.month   = local.tm_mon + 1;
    out.day     = local.tm_mday;
    out.hour    = local.tm_hour;
    out.minute  = local.tm_min;
    out.weekday = local.tm_wday;
    return true;
}

int BoardDevice::batteryPercent()
{
    const int level = bsp_battery_level();  // coarse steps from the battery voltage
    return level > 0 ? level : -1;
}

int BoardDevice::signalDbm()
{
    return WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;
}

bool BoardDevice::readMotion(Motion& motion)
{
    bsp_imu_raw_t raw{};
    if (!bsp_imu_ready() || !bsp_imu_read(&raw)) return false;
    // The raw axes point right, down and out of the screen and read gravity
    // (screen up gives az = -1 g; verified on this board, see demo_gravity.cpp).
    // Motion wants the vector that points up, with y towards the top edge.
    motion.x = -raw.ax / kAccelPerG;
    motion.y = raw.ay / kAccelPerG;
    motion.z = -raw.az / kAccelPerG;
    const float gx = raw.gx / kGyroPerDps, gy = raw.gy / kGyroPerDps, gz = raw.gz / kGyroPerDps;
    motion.rotation = std::sqrt(gx * gx + gy * gy + gz * gz);
    return true;
}

void BoardDevice::readRecords(Records& out)
{
    out            = Records();
    out.melon_best = static_cast<int>(ecp::settings::get_melon_high_score(0));

    uint8_t blob[ecp::settings::RACER_RANKING_BLOB_MAX_BYTES];
    size_t length = 0;
    racer::RacerRankings racer;
    if (ecp::settings::get_racer_ranking_blob(blob, sizeof(blob), length) && racer.decode(blob, length)) {
        for (uint8_t i = 0; i < racer.size(); ++i) {
            const uint32_t lap = racer.at(i).best_lap_ms;
            if (lap > 0 && (out.racer_best_lap_ms == 0 || lap < static_cast<uint32_t>(out.racer_best_lap_ms))) {
                out.racer_best_lap_ms = static_cast<int>(lap);
            }
        }
    }
    starship::StarshipRankings starship;
    if (ecp::settings::get_starship_ranking_blob(blob, sizeof(blob), length) && starship.decode(blob, length)) {
        for (uint8_t i = 0; i < starship.size(); ++i) {
            out.starship_best = std::max(out.starship_best, static_cast<int>(starship.at(i).score));
        }
    }
}

bool BoardDevice::startJob(const Job& job)
{
    if (_scanning || job.kind != Job::Networks) return false;
    const int16_t result = WiFi.scanNetworks(/*async=*/true);
    if (result == WIFI_SCAN_FAILED) return false;
    _scanning = true;
    return true;
}

bool BoardDevice::jobDone(JobResult& result)
{
    if (!_scanning) return false;
    const int16_t found = WiFi.scanComplete();
    if (found == WIFI_SCAN_RUNNING) return false;
    _scanning = false;
    result    = JobResult();
    if (found < 0) {
        result.status = JobResult::ScanFailed;
        return true;
    }
    NetworkList list;
    for (int16_t i = 0; i < found; ++i) list.add(WiFi.SSID(i).c_str(), WiFi.RSSI(i));
    WiFi.scanDelete();
    result.count = list.count();
    list.write(result.text, sizeof(result.text));
    return true;
}

void BoardDevice::abandonJobs()
{
    if (!_scanning) return;
    _scanning = false;
    if (WiFi.scanComplete() != WIFI_SCAN_RUNNING) WiFi.scanDelete();
}

}  // namespace gemini
