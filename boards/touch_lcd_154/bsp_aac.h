#pragma once

#include <stdint.h>

#include "core/audio_arbiter.h"

enum class AacState : uint8_t {
    IDLE = 0,
    STARTING,
    PLAYING,
    DONE,
    ERROR_OPEN,
    ERROR_DECODE,
    ERROR_AUDIO,
};

// Lazily creates the single AAC decoder worker. Repeated calls are safe.
bool bsp_aac_start(void);

// UI task only; same cooperative idle-release contract as bsp_mp3_release_idle.
bool bsp_aac_release_idle(void);

// Plays an MP4-contained AAC stream fetched over HTTP(S). Non-blocking;
// the owner must acquire the shared output through this API the same way
// bsp_mp3_play_source() does -- lower-priority requests fail immediately.
bool bsp_aac_play_url(const char* url, core::AudioOwner owner = core::AudioOwner::MUSIC);

// Requests an asynchronous stop only when `owner` currently owns the channel.
bool bsp_aac_stop(core::AudioOwner owner);

AacState bsp_aac_state(void);
core::AudioOwner bsp_aac_owner(void);
core::AudioOwner bsp_aac_take_resume_owner(void);
uint32_t bsp_aac_frames_decoded(void);
uint32_t bsp_aac_sample_rate(void);
uint8_t bsp_aac_channels(void);
uint32_t bsp_aac_bad_frames(void);
uint32_t bsp_aac_starves(void);
const char* bsp_aac_state_text(AacState state);

// Phase 2: log-only MP4 demux probe against real JioSaavn streams.
void bsp_aac_phase2_probe_step(void);

// Phase 3: temporary hardware test driver -- opens two real Music streams
// and plays them end-to-end through bsp_aac_play_url() so the decode task
// can be verified against real hardware before companion_ui.cpp wires it
// in (Phase 4). Gated behind BSP_AAC_MP4_PHASE3_TEST; Phase 5 removes or
// re-gates it once Phase 4 supersedes it.
void bsp_aac_phase3_test_step(void);
