#ifndef APPS_RADIO_H
#define APPS_RADIO_H

#include "apps/iapp.h"
#include "core/radio_preset.h"

namespace apps {

struct RadioAudioInfo {
    uint32_t sampleRate{0};
    uint16_t bitrateKbps{0};
    uint8_t channels{0};
    uint8_t bufferPercent{0};
    uint32_t starves{0};
};

// Radio stays hardware-free. The platform publishes actual decoder telemetry.
class RadioApp : public IApp {
public:
    RadioApp() = default;
    void onEnter() override;
    void onUpdate(float deltaTime) override;
    void onRender(render::GfxCanvas& canvas) override;
    void onIntent(const core::Intent& intent) override;
    void onExit() override;
    bool onBack();
    const core::LedRing* ledRing() const override { return &m_ring; }
    const core::RadioManager& getRadioManager() const { return m_radioMgr; }
    core::RadioManager& getRadioManagerMutable() { return m_radioMgr; }
    void setBrowseAutoCommit(bool enabled) { m_autoCommit = enabled; }
    uint8_t category() const { return m_category; }
    uint8_t cursor() const { return m_cursor; }
    bool browsing() const { return m_radioMgr.getView() == core::RadioView::STATION_LIST; }
    void setAudioInfo(const RadioAudioInfo& info) { m_audio = info; }
    void clearBuffer() { m_audio.bufferPercent = 0; }
    void setEpisodeTitle(const char* title);
    const char* statusText() const;
    static constexpr float BROWSE_COMMIT_S = 2.0f;

private:
    void changeCategory(int delta);
    void stepBrowse(int delta);
    void stepPlaying(int delta);
    void commitBrowse();
    void contextAction();
    void updateRing(float deltaTime);
    void renderBrowse(render::GfxCanvas& canvas);
    void renderPlaying(render::GfxCanvas& canvas);
    void textFit(render::GfxCanvas& canvas, float x, float y, float width,
                 const char* text, uint16_t color, uint8_t size = 1);
    static uint8_t firstInCategory(uint8_t category);
    static const char* categoryName(uint8_t category);
    static uint16_t statusColorFor(core::RadioPlaybackState state);

    core::RadioManager m_radioMgr;
    core::LedRing m_ring;
    RadioAudioInfo m_audio;
    char m_episodeTitle[96]{};
    uint8_t m_category{0};
    uint8_t m_cursor{0};
    uint8_t m_firstRow{0};
    float m_rowPitch{28.0f};
    float m_tabEnds[3]{48.0f, 114.0f, 168.0f};
    float m_browseLeft{0.0f};
    bool m_autoCommit{true};
    bool m_hasSelection{false};
};

} // namespace apps
#endif
