#ifndef CORE_SYSTEM_STATUS_H
#define CORE_SYSTEM_STATUS_H

#include <cstdint>

namespace core {

struct SystemStatus {
    float cpuUsagePercent{0.0f};    // Render load % (1 - frameElapsed/16ms) or CPU load
    uint32_t freeRamBytes{320000};  // Free SRAM in Bytes
    uint32_t totalRamBytes{327680}; // Total SRAM (320KB SRAM)
    uint8_t batteryPercent{100};    // Battery percentage
    bool isCharging{false};         // USB power status
    int8_t wifiRssi{-58};           // WiFi RSSI signal strength (dBm)
    bool wifiConnected{false};      // WiFi status
    uint8_t currentCardIndex{0};    // Dashboard active card index (0: Clock, 1: Telemetry, 2: Weather, 3: Launcher)
    uint8_t totalCards{4};

    void updateSimulation(float deltaTime, float uptime) {
        // No-op: simulation replaced by real telemetry push via setTelemetry
        (void)deltaTime;
        (void)uptime;
    }

    void setTelemetry(uint32_t freeRam, uint32_t totalRam, uint8_t batteryPct, bool charging, int8_t rssi, float renderLoad = 0.0f) {
        freeRamBytes = freeRam;
        totalRamBytes = totalRam;
        batteryPercent = batteryPct;
        isCharging = charging;
        wifiRssi = rssi;
        cpuUsagePercent = renderLoad;
    }
};

} // namespace core

#endif // CORE_SYSTEM_STATUS_H
