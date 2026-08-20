#ifndef APPS_VOICE_ASSISTANT_H
#define APPS_VOICE_ASSISTANT_H

#include "apps/iapp.h"
#include "core/led_cue.h"
#include "core/types.h"
#include "core/voice_state.h"
#include "render/gfx_canvas.h"

namespace apps {

class VoiceAssistantApp : public IApp {
public:
    VoiceAssistantApp() = default;
    ~VoiceAssistantApp() override = default;

    void onEnter() override;
    void onUpdate(float deltaTime) override;
    void onRender(render::GfxCanvas& canvas) override;
    void onIntent(const core::Intent& intent) override;
    void onExit() override;

    const core::LedRing* ledRing() const override { return &m_ring; }

    const core::VoiceAssistantEngine& getEngine() const { return m_engine; }
    core::VoiceAssistantEngine& getEngineMutable() { return m_engine; }

    // Live capture level, 0..1, pushed by the platform layer from
    // bsp_mic_peak_level() while recording. Drives the ring's LISTENING meter,
    // which is the only feedback the user gets that the microphone is hearing
    // anything at all — the panel cannot show a level bar and the dialog text
    // at the same time in 21 columns.
    void setMicLevel(float norm01) { m_micLevel = norm01; }

private:
    void updateRing(float deltaTime);

    core::VoiceAssistantEngine m_engine;
    core::LedRing m_ring;
    float m_wavePhase{0.0f};
    float m_micLevel{0.0f};
};

} // namespace apps

#endif // APPS_VOICE_ASSISTANT_H
