#ifndef CORE_FOURIER_H
#define CORE_FOURIER_H

#include <cmath>
#include <vector>

namespace core {

struct Epicycle {
    float radius;
    float freq;
    float phase;
};

class FourierSolver {
public:
    FourierSolver() {
        // Built-in Epicycle Harmonics for 2D Square Wave / Curve
        m_epicycles = {
            {50.0f, 1.0f, 0.0f},
            {20.0f, 3.0f, 0.0f},
            {10.0f, 5.0f, 0.0f},
            {5.0f,  7.0f, 0.0f}
        };
    }

    struct Point2D {
        float x;
        float y;
    };

    Point2D computePosition(float time) const {
        float x = 0.0f;
        float y = 0.0f;
        for (const auto& epi : m_epicycles) {
            float angle = epi.freq * time + epi.phase;
            x += epi.radius * std::cos(angle);
            y += epi.radius * std::sin(angle);
        }
        return {x, y};
    }

    const std::vector<Epicycle>& getEpicycles() const { return m_epicycles; }

private:
    std::vector<Epicycle> m_epicycles;
};

} // namespace core

#endif // CORE_FOURIER_H
