#ifndef APPS_RADIO_H
#define APPS_RADIO_H

#include "apps/iapp.h"
#include "core/led_cue.h"
#include "core/radio_preset.h"
#include "core/types.h"
#include "render/gfx_canvas.h"

namespace apps {

/**
 * @brief Sub-application for the network radio player.
 *
 * â”€â”€ Why this app has no on-screen buttons â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
 *
 * It used to draw a <PREV / PAUSE / NEXT> bar and a tappable header. None of it
 * was reachable. No target in this repo emits a TAP carrying coordinates:
 * env:waveshare deliberately configures no touch driver (see platformio.ini),
 * the Cardputer's TAP comes from the ENTER key with x/y left at 0, and the
 * LCD-0.85 has three buttons and no panel at all. So the coordinate hit-testing
 * was dead code behind chrome that invited a press the hardware could not
 * deliver â€” the worst kind of UI, because it teaches the user that the device
 * is broken.
 *
 * What the LCD-0.85 actually offers this app is one button (KEY), because BOOT
 * belongs to the router and PWR is the voice assistant's push-to-talk. So the
 * interaction is built for exactly one button, and the panel shows content
 * rather than controls. Boards that do have a confirm key still get the
 * BUTTON_CLICK/TAP paths below; they simply are not advertised on screen.
 *
 * â”€â”€ One button, no reconnect storm â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
 *
 * A press steps the highlight and puts the app in BROWSE (core's STATION_LIST
 * view), which is precisely what that view means in RadioManager::stepPreset():
 * move the selection without reopening the stream. After BROWSE_COMMIT_S of
 * quiet the highlighted station is committed and playback starts.
 *
 * The old behaviour stepped in NOW_PLAYING, so every press tore down and
 * rebuilt the stream â€” walking from station 1 to station 5 meant five
 * connects, four of which nobody wanted.
 *
 * â”€â”€ The ring carries the state â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
 *
 * Playback state is expressed on the 8-LED ring, not in words on a 21-column
 * panel: connecting is a blue chase, on air is the spectrum as a level meter,
 * paused is steady amber, an error is a red blink. The screen only spends a row
 * on state when the state is one the user must act on, which is why "ON AIR"
 * no longer appears anywhere â€” it collided with the bitrate line, and the ring
 * says it better.
 *
 * IApp lifecycle with zero dynamic allocation in onUpdate/onRender.
 */
class RadioApp : public IApp {
public:
    RadioApp();
    ~RadioApp() override = default;

    void onEnter() override;
    void onUpdate(float deltaTime) override;
    void onRender(render::GfxCanvas& canvas) override;
    void onIntent(const core::Intent& intent) override;
    void onExit() override;

    const core::LedRing* ledRing() const override { return &m_ring; }

    const core::RadioManager& getRadioManager() const { return m_radioMgr; }

    // The platform layer drives connect/ready/error from the network task; the app
    // itself stays hardware- and network-free.
    core::RadioManager& getRadioManagerMutable() { return m_radioMgr; }

    // Seconds of no input after which a browsed station is committed.
    static constexpr float BROWSE_COMMIT_S = 2.0f;

private:
    void renderHeader(render::GfxCanvas& canvas, float& y);
    void renderNowPlaying(render::GfxCanvas& canvas, float& y);
    void renderStationList(render::GfxCanvas& canvas, float y);

    void stepBrowse(int8_t delta);
    void commitBrowse();
    void contextAction();
    void updateRing(float deltaTime);

    // The one line of state worth a row of panel. Returns nullptr while playing:
    // the ring is already saying it, and a row saved is a row the station list
    // gets to use.
    const char* screenStatusText() const;
    static uint16_t statusColorFor(core::RadioPlaybackState state);

    core::RadioManager m_radioMgr;
    core::LedRing      m_ring;
    float m_animUptime{0.0f};

    // Counts down while a browsed selection is uncommitted; 0 means "not
    // browsing". Kept in the app rather than in core because it is a property of
    // this device's one-button input, not of what a radio is.
    float m_browseLeft{0.0f};
};

} // namespace apps

#endif // APPS_RADIO_H
