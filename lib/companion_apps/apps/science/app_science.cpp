#include "apps/science/app_science.h"
#include <cmath>

namespace apps {

ScienceApp::ScienceApp() = default;

void ScienceApp::onEnter() {
    m_fourierTime = 0.0f;
    m_chaos.reset();
}

void ScienceApp::onUpdate(float deltaTime) {
    switch (m_mode) {
        case ScienceMode::SOLAR_SYSTEM:
            m_kepler.update(deltaTime);
            break;
        case ScienceMode::FOURIER_EPICYCLE:
            m_fourierTime += deltaTime * 2.0f;
            break;
        case ScienceMode::DOUBLE_PENDULUM:
            m_chaos.update(deltaTime);
            break;
    }
}

void ScienceApp::onExit() {}

void ScienceApp::onIntent(const core::Intent& intent) {
    if (intent.type == core::IntentType::TAP || intent.type == core::IntentType::BUTTON_CLICK || intent.type == core::IntentType::SWIPE_DOWN) {
        // Toggle modes: Solar -> Fourier -> Pendulum -> Solar
        m_mode = static_cast<ScienceMode>((static_cast<int>(m_mode) + 1) % 3);
        if (m_mode == ScienceMode::DOUBLE_PENDULUM) {
            m_chaos.reset();
        }
    }
}

void ScienceApp::onRender(render::GfxCanvas& canvas) {
    switch (m_mode) {
        case ScienceMode::SOLAR_SYSTEM:
            renderSolarSystem(canvas);
            break;
        case ScienceMode::FOURIER_EPICYCLE:
            renderFourier(canvas);
            break;
        case ScienceMode::DOUBLE_PENDULUM:
            renderPendulum(canvas);
            break;
    }
}

void ScienceApp::renderSolarSystem(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.fillScreen(core::Color565::DARK_BG);

    // Header Title
    canvas.text(10,10,  "SOLAR SYSTEM 2D",  core::Color565::CYBER_BLUE, 1);
    canvas.text(10,224, "[TAP: NEXT LAB]",  core::Color565::TEXT_MUTED, 1);

    int16_t cx = vp.x(120.0f), cy = vp.y(120.0f);

    // Draw Sun
    canvas.fillCircle(cx, cy, vp.px(12.0f), core::Color565::CYBER_ORANGE);

    // Draw Planets & Orbits. Orbit radii come from the solver in design units,
    // so they go through px() — a uniform scale keeps orbits circular.
    const auto& planets = m_kepler.getPlanets();
    for (const auto& p : planets) {
        canvas.drawCircle(cx, cy, vp.px(p.semiMajorAxis), core::Color565::CARD_BORDER);

        int16_t px = cx + vp.px(std::cos(p.currentAngle) * p.semiMajorAxis);
        int16_t py = cy + vp.px(std::sin(p.currentAngle) * p.semiMajorAxis);

        canvas.fillCircle(px, py, vp.px(p.size), p.color);
    }
}

void ScienceApp::renderFourier(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.fillScreen(core::Color565::DARK_BG);

    canvas.text(10,10,  "FOURIER EPICYCLE", core::Color565::CYBER_GREEN, 1);
    canvas.text(10,224, "[TAP: NEXT LAB]",  core::Color565::TEXT_MUTED, 1);

    int16_t cx = vp.x(120.0f), cy = vp.y(120.0f);

    // Compute Epicycle vectors
    auto pos = m_fourier.computePosition(m_fourierTime);
    int16_t px = cx + vp.px(pos.x);
    int16_t py = cy + vp.px(pos.y);

    // Draw Epicycle center & tip
    canvas.drawCircle(cx, cy, vp.px(50.0f), core::Color565::CARD_BORDER);
    canvas.drawLine(cx, cy, px, py, core::Color565::CYBER_BLUE);
    canvas.fillCircle(px, py, vp.px(4.0f), core::Color565::CYBER_GREEN);
}

void ScienceApp::renderPendulum(render::GfxCanvas& canvas) {
    const render::Viewport& vp = canvas.vp();

    canvas.fillScreen(core::Color565::DARK_BG);

    canvas.text(10,10,  "CHAOS PENDULUM",   core::Color565::CYBER_PURPLE, 1);
    canvas.text(10,224, "[TAP: NEXT LAB]",  core::Color565::TEXT_MUTED, 1);

    // The solver works directly in design space, so bob and trail coordinates
    // are absolute design coordinates and map through x()/y(), not px().
    int16_t cx = vp.x(core::ChaosPendulumSolver::PIVOT_X);
    int16_t cy = vp.y(core::ChaosPendulumSolver::PIVOT_Y);

    // Draw Trail from fixed ring buffer — no heap access
    uint8_t trailLen = m_chaos.getTrailCount();
    for (uint8_t i = 1; i < trailLen; ++i) {
        auto prev = m_chaos.getTrailPoint(static_cast<uint8_t>(i - 1));
        auto curr = m_chaos.getTrailPoint(i);
        canvas.drawLine(vp.x(prev.x), vp.y(prev.y),
                        vp.x(curr.x), vp.y(curr.y),
                        core::Color565::CYBER_PURPLE);
    }

    // Draw Pendulum Rods & Bobs
    auto p1 = m_chaos.getP1();
    auto p2 = m_chaos.getP2();

    int16_t x1 = vp.x(p1.x), y1 = vp.y(p1.y);
    int16_t x2 = vp.x(p2.x), y2 = vp.y(p2.y);

    canvas.drawLine(cx, cy, x1, y1, core::Color565::WHITE);
    canvas.drawLine(x1, y1, x2, y2, core::Color565::WHITE);

    canvas.fillCircle(x1, y1, vp.px(5.0f), core::Color565::CYBER_BLUE);
    canvas.fillCircle(x2, y2, vp.px(6.0f), core::Color565::CYBER_PURPLE);
}

} // namespace apps
