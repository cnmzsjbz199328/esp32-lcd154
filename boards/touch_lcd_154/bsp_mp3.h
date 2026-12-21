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

enum class Mp3Failure : uint8_t { NONE, OPEN, OFFLINE, NO_NETWORK, TIMEOUT, UNSUPPORTED, AUDIO };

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
    virtual Mp3Failure failure() const { return Mp3Failure::OPEN; }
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

// True while the decoder may still touch `source`: it is the latest request
// and that request has not finished, or decode() is running on it (until the
// feeder has let go of it and it has been closed). A caller that owns several
// sources and is the only thread passing them to bsp_mp3_play_source() may
// reset() one this returns false for: it cannot become busy again until that
// caller requests it. At most two sources are busy at any time (the one being
// decoded and the latest request), so a caller with three always has a free one.
bool bsp_mp3_source_busy(const Mp3Source* source);

Mp3State bsp_mp3_state(void);
core::AudioOwner bsp_mp3_owner(void);
core::AudioOwner bsp_mp3_take_resume_owner(void);
uint32_t bsp_mp3_frames_decoded(void);
uint32_t bsp_mp3_sample_rate(void);
uint8_t bsp_mp3_channels(void);
uint32_t bsp_mp3_bad_frames(void);
// Times playback ran dry after its first PCM and paused to rebuffer. Waiting
// for the connection and the initial buffer is not counted (it was before
// 2026-12-22, when this counted every 10 ms wait).
uint32_t bsp_mp3_starves(void);
uint16_t bsp_mp3_bitrate_kbps(void);
uint8_t bsp_mp3_buffer_percent(void);
Mp3Failure bsp_mp3_failure(void);
uint32_t bsp_mp3_play_sequence(void);
uint32_t bsp_mp3_done_sequence(void);
const char* bsp_mp3_state_text(Mp3State state);
