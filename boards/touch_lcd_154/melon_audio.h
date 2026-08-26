#pragma once

#include <stdint.h>

/* Board-level, fixed-memory, non-blocking audio service for Melon Bullet.
 * Same shape as starship_audio (own queue/voice state, built on the shared
 * zero-wait bsp_audio_try_write_mono() primitive, no state shared with
 * racer_audio or starship_audio). Assumes bsp_audio_init() already ran in
 * main.cpp.
 *
 * Zero gameplay logic lives here: demo_gravity.cpp decides *when* an event
 * happened and calls melon_audio_event()/melon_audio_event_eat(); this
 * module only turns that into non-blocking PCM. */

enum class MelonAudioEvent : uint8_t {
    Bomb = 0,       // bomb hit, score penalty applied
    Shield,         // bomb blocked by the Shield skill
    Boost,          // wall bounce triggers/re-triggers BOOST
    SkillPickup,    // skill pack collected, three-way skill chosen
    SkillBig,
    SkillShield,
    SkillMagnet,
    HighScore,      // score first passes the persisted high score this run
};

void melon_audio_begin(void);

/* Combo-tiered "eat a melon" chime -- tier 0..3, higher tier = higher pitch.
 * Self-throttled so a same-tick multi-hit never floods the queue. */
void melon_audio_event_eat(uint8_t combo_tier);

void melon_audio_event(MelonAudioEvent event);

/* Call every bsp_demo_gravity_step() invocation (not just on the throttled
 * 20ms game-logic tick) -- see that file for why: the DMA has enough buffer
 * depth (~128ms) but only if fed near the loop's actual call rate, not the
 * game's own frame cadence. */
void melon_audio_step(void);

void melon_audio_end(void);
