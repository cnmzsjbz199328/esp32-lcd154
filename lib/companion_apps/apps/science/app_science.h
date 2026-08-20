#ifndef APPS_SCIENCE_H
#define APPS_SCIENCE_H

#include "apps/iapp.h"
#include "core/types.h"
#include "core/kepler.h"
#include "core/fourier.h"
#include "core/chaos.h"
#include "render/gfx_canvas.h"

namespace apps {

enum class ScienceMode {
    SOLAR_SYSTEM = 0,
    FOURIER_EPICYCLE,
    DOUBLE_PENDULUM
};

class ScienceApp : public IApp {
public:
    ScienceApp();
    ~ScienceApp() override = default;

    void onEnter() override;
    void onUpdate(float deltaTime) override;
    void onRender(render::GfxCanvas& canvas) override;
    void onIntent(const core::Intent& intent) override;
    void onExit() override;

    void setMode(ScienceMode mode) { m_mode = mode; }
    ScienceMode getMode() const { return m_mode; }

private:
    void renderSolarSystem(render::GfxCanvas& canvas);
    void renderFourier(render::GfxCanvas& canvas);
    void renderPendulum(render::GfxCanvas& canvas);

    ScienceMode m_mode{ScienceMode::SOLAR_SYSTEM};
    core::KeplerSolver m_kepler;
    core::FourierSolver m_fourier;
    core::ChaosPendulumSolver m_chaos;
    float m_fourierTime{0.0f};
};

} // namespace apps

#endif // APPS_SCIENCE_H
