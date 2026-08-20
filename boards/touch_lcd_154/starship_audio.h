#pragma once

#include <stdint.h>

#include "starship_types.h"

/* Board-level, fixed-memory, non-blocking audio service for Starship.
 * Independent of Racer's audio state/queue/singleton (plan section 2/6.3) --
 * it owns its own small event queue built on the same zero-wait
 * bsp_audio_try_write_mono() primitive Racer uses, but no state is shared.
 *
 * Zero gameplay logic lives here: callers (the app layer) decide *when* an
 * event happened (by comparing StarshipGame's monotonic event counters, the
 * same pattern racer_app.cpp uses for laps/collisions/overtakes) and call
 * starship_audio_event(); this module only turns that into non-blocking PCM.
 *
 * Assumes the system audio/I2S path has already been initialized by
 * main.cpp (bsp_audio_init()), same precondition as racer_audio. */

enum class StarshipAudioEvent : uint8_t {
    Start = 0,          // Countdown -> Flying, and each sector transition
    SectorClear,        // sector boundary reached
    PlayerShot,         // base auto-fire; internally throttled, never queued 1:1
    EnemyDestroyed,
    PlayerDestroyed,     // highest priority; caller must fire this at most once
                          // per same-tick multi-hit (core already guarantees
                          // at most one death event per tick -- see
                          // StarshipGame::trigger_player_hit()).
    XpCollected,
    SkillActivatedRapid,
    SkillActivatedSpiral,
    SkillActivatedSpread,
    SkillActivatedLaser,
    SkillActivatedInvincible,
    Finish,
};

void starship_audio_begin(void);

/* Non-blocking: appends to (or reprioritizes within) the fixed 8-slot event
 * queue. Never allocates, never blocks. Safe to call every tick for
 * PlayerShot -- it self-throttles instead of flooding the queue. */
void starship_audio_event(StarshipAudioEvent event);

/* Convenience mapping from the core's SkillType to the matching
 * SkillActivated* event; returns without enqueuing for SkillType::None. */
void starship_audio_skill_activated(starship::SkillType skill);

/* Call once per main-loop iteration. Submits at most one fixed-size PCM
 * chunk via bsp_audio_try_write_mono() and returns immediately if the DMA
 * has no space -- never blocks/spins. */
void starship_audio_step(void);

/* Clears the queue, any playing voice, phase and one-shot/throttle state.
 * Call on page exit AND again on run restart (Results -> Countdown) so no
 * audio leaks between sessions. */
void starship_audio_end(void);
