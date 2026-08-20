#ifndef APPS_IAPP_H
#define APPS_IAPP_H

#include "core/led_cue.h"
#include "core/types.h"
#include "render/gfx_canvas.h"

namespace apps {

/**
 * @brief Abstract base interface for all sub-applications.
 *
 * Every app registered in AppRouter MUST implement the full lifecycle:
 *   onEnter()  â†’ called once when switching to this app
 *   onUpdate() â†’ called every frame with elapsed time (seconds)
 *   onRender() â†’ called every frame to draw the screen
 *   onIntent() â†’ called when a user input event is received
 *   onExit()   â†’ called once when switching away from this app
 *
 * MEMORY RULE: No dynamic heap allocations inside onUpdate/onRender.
 */
class IApp {
public:
    virtual ~IApp() = default;

    virtual void onEnter() = 0;
    virtual void onUpdate(float deltaTime) = 0;
    virtual void onRender(render::GfxCanvas& canvas) = 0;
    virtual void onIntent(const core::Intent& intent) = 0;
    virtual void onExit() = 0;

    /**
     * @brief The 8-LED ring's contents this frame, or nullptr to leave it dark.
     *
     * The ring is a second display, so it is driven the same way as the first:
     * the app decides what it says, and the platform layer just copies pixels.
     * Returning nullptr is the honest default â€” an app with nothing to express
     * should leave the ring off rather than animate for decoration.
     *
     * Apps that use it own a core::LedRing, feed it in onUpdate(), and return
     * it here. Keeping the mapping next to the app's own state is what stops
     * src/main.cpp from growing a switch over every app's playback enum.
     */
    virtual const core::LedRing* ledRing() const { return nullptr; }
};

} // namespace apps

#endif // APPS_IAPP_H
