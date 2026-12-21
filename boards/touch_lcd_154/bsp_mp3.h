#pragma once

#include <stddef.h>
#include <stdint.h>

#include "core/audio_arbiter.h"

enum class Mp3State : uint8_t {
    IDLE = 0,
    STARTING,
    PLAYING,
    DONE,
    ERROR_OPEN,
    ERROR_DECODE,
    ERROR_AUDIO,
};

// A non-owning byte source. It must remain alive until playback reaches a
// terminal state or the owning caller stops and observes IDLE.
struct Mp3Source {
    virtual ~Mp3Source() = default;
    virtual size_t read(uint8_t* dst, size_t len) = 0;
    virtual bool more() = 0;
    // True once the source has given up trying to open/read and will never
    // produce data. Lets decode() report ERROR_OPEN instead of a silent
    // DONE when a network source never connected.
    virtual bool failed() const { return false; }
    // Called by decode() the moment it stops reading this source (stop
    // request, arbiter preemption, or natural end), before decode() returns.
    // A network source (HttpMp3Source) must drop its underlying connection
    // here rather than waiting to be reset() for reuse -- leaving a stopped
    // Radio/Music stream's TLS session open while the next one is resolved
    // and opened is what caused a real-hardware reset from stacked TLS
    // memory pressure (AAC_MP4_PHASE1B_IMPLEMENTATION_PLAN.md, Phase 7
    // follow-up #2).
    virtual void close() {}
};

// Lazily creates the single decoder worker. Repeated calls are safe.
bool bsp_mp3_start(void);

// UI task only: cooperatively release idle workers/decoder, polling until
// true. Active playback is never destroyed. The next play starts them again.
bool bsp_mp3_release_idle(void);

// Playback requests are non-blocking. The owner must acquire the shared output
// through this API; lower-priority requests fail immediately instead of queueing.
bool bsp_mp3_play(const char* path,
                  core::AudioOwner owner = core::AudioOwner::SD_TEST);
bool bsp_mp3_play_source(Mp3Source* source, core::AudioOwner owner);

// Requests an asynchronous stop only when `owner` currently owns the channel.
bool bsp_mp3_stop(core::AudioOwner owner);

Mp3State bsp_mp3_state(void);
core::AudioOwner bsp_mp3_owner(void);
core::AudioOwner bsp_mp3_take_resume_owner(void);
uint32_t bsp_mp3_frames_decoded(void);
uint32_t bsp_mp3_sample_rate(void);
uint8_t bsp_mp3_channels(void);
uint32_t bsp_mp3_bad_frames(void);
uint32_t bsp_mp3_starves(void);
const char* bsp_mp3_state_text(Mp3State state);
