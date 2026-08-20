#ifndef CORE_CHAOS_H
#define CORE_CHAOS_H

#include <cmath>
#include <cstdint>

namespace core {

/**
 * @brief Double pendulum solver using semi-implicit Euler integration.
 *
 * NOTE: This implementation uses semi-implicit (symplectic) Euler, NOT RK4.
 * Semi-implicit Euler conserves energy better than explicit Euler and is
 * sufficient for a visual simulation on constrained hardware.
 * True RK4 would require 4x the angular-acceleration evaluations per frame.
 *
 * Trail: Fixed-size ring buffer (TRAIL_LEN entries) — zero heap allocation.
 */
class ChaosPendulumSolver {
public:
    struct Point2D {
        float x{0.0f};
        float y{0.0f};
    };

    static constexpr uint8_t  TRAIL_LEN  = 70;
    static constexpr float    ARM1       = 45.0f;
    static constexpr float    ARM2       = 40.0f;
    static constexpr float    MASS1      = 10.0f;
    static constexpr float    MASS2      = 10.0f;
    static constexpr float    GRAVITY    = 9.8f;
    static constexpr float    DAMPING    = 0.999f;
    static constexpr float    SIM_SPEED  = 3.0f;  // Visual speedup factor
    static constexpr float    PIVOT_X    = 120.0f;
    static constexpr float    PIVOT_Y    = 90.0f;

    ChaosPendulumSolver() { reset(); }

    void reset() {
        m_theta1 = 1.5707963268f; // PI/2
        m_theta2 = 1.5707963268f;
        m_omega1 = 0.0f;
        m_omega2 = 0.0f;
        m_trailHead  = 0;
        m_trailCount = 0;
        for (uint8_t i = 0; i < TRAIL_LEN; ++i) m_trail[i] = {};
        updateBobPositions();
    }

    void update(float dt) {
        const float eff_dt = dt * SIM_SPEED;

        // Denominator shared by both angular accelerations
        const float dTheta  = m_theta1 - m_theta2;
        const float cosDiff = std::cos(dTheta);
        const float sinDiff = std::sin(dTheta);
        const float denom   = 2.0f * MASS1 + MASS2 - MASS2 * std::cos(2.0f * dTheta);

        // Angular acceleration of bob 1
        const float num1   = -GRAVITY * (2.0f * MASS1 + MASS2) * std::sin(m_theta1)
                             - MASS2  *  GRAVITY * std::sin(m_theta1 - 2.0f * m_theta2)
                             - 2.0f   *  sinDiff * MASS2
                               * (m_omega2 * m_omega2 * ARM2
                                  + m_omega1 * m_omega1 * ARM1 * cosDiff);
        const float alpha1 = num1 / (ARM1 * denom);

        // Angular acceleration of bob 2
        const float num2   = 2.0f * sinDiff
                             * (m_omega1 * m_omega1 * ARM1 * (MASS1 + MASS2)
                                + GRAVITY * (MASS1 + MASS2) * std::cos(m_theta1)
                                + m_omega2 * m_omega2 * ARM2 * MASS2 * cosDiff);
        const float alpha2 = num2 / (ARM2 * denom);

        // Semi-implicit Euler: update velocities first, then positions
        m_omega1 += alpha1 * eff_dt;
        m_omega2 += alpha2 * eff_dt;
        m_omega1 *= DAMPING;
        m_omega2 *= DAMPING;
        m_theta1 += m_omega1 * eff_dt;
        m_theta2 += m_omega2 * eff_dt;

        updateBobPositions();

        // Append bob2 position to ring-buffer trail
        m_trail[m_trailHead] = m_p2;
        m_trailHead = (m_trailHead + 1) % TRAIL_LEN;
        if (m_trailCount < TRAIL_LEN) m_trailCount++;
    }

    Point2D getP1() const { return m_p1; }
    Point2D getP2() const { return m_p2; }

    // Iterate trail from oldest to newest.
    uint8_t getTrailCount() const { return m_trailCount; }
    Point2D getTrailPoint(uint8_t idx) const {
        // Oldest entry is at (m_trailHead - m_trailCount + idx) mod TRAIL_LEN
        uint8_t slot = static_cast<uint8_t>(
            (m_trailHead + TRAIL_LEN - m_trailCount + idx) % TRAIL_LEN);
        return m_trail[slot];
    }

private:
    void updateBobPositions() {
        m_p1.x = PIVOT_X + ARM1 * std::sin(m_theta1);
        m_p1.y = PIVOT_Y + ARM1 * std::cos(m_theta1);
        m_p2.x = m_p1.x  + ARM2 * std::sin(m_theta2);
        m_p2.y = m_p1.y  + ARM2 * std::cos(m_theta2);
    }

    float   m_theta1{0.0f}, m_theta2{0.0f};
    float   m_omega1{0.0f}, m_omega2{0.0f};
    Point2D m_p1{}, m_p2{};

    // Fixed-size ring buffer — TRAIL_LEN * 8 bytes on stack, zero heap.
    Point2D m_trail[TRAIL_LEN]{};
    uint8_t m_trailHead{0};
    uint8_t m_trailCount{0};
};

} // namespace core

#endif // CORE_CHAOS_H
