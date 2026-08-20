#ifndef CORE_KEPLER_H
#define CORE_KEPLER_H

#include <cmath>
#include <vector>
#include <string>
#include "core/constants.h"

namespace core {

struct Planet {
    std::string name;
    float semiMajorAxis; // AU or scaled units
    float period;        // Earth years or speed multiplier
    float size;          // Render radius
    uint16_t color;      // RGB565 color
    float currentAngle;  // Radians
};

class KeplerSolver {
public:
    KeplerSolver() {
        // Built-in Planet Dataset (Mercury, Venus, Earth, Mars, Jupiter)
        m_planets = {
            {"MERCURY", 32.0f,  2.40f, 3.5f, 0xBDD7, 0.0f}, // Grayish
            {"VENUS",   54.0f,  1.60f, 5.0f, 0xF5A0, 0.5f}, // Pale Gold
            {"EARTH",   76.0f,  1.00f, 6.0f, 0x05FF, 1.2f}, // Blue
            {"MARS",    96.0f,  0.72f, 4.5f, 0xFA00, 2.1f}, // Red
            {"JUPITER", 116.0f, 0.40f, 9.0f, 0xFD60, 3.5f}  // Amber
        };
    }

    void update(float deltaTime, float speedScale = 1.0f) {
        for (auto& p : m_planets) {
            p.currentAngle += p.period * deltaTime * speedScale * 0.5f;
            if (p.currentAngle > static_cast<float>(core::TWO_PI)) {
                p.currentAngle -= static_cast<float>(core::TWO_PI);
            }
        }
    }

    const std::vector<Planet>& getPlanets() const { return m_planets; }

private:
    std::vector<Planet> m_planets;
};

} // namespace core

#endif // CORE_KEPLER_H
