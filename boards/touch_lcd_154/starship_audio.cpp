#include "starship_audio.h"

#include <Arduino.h>
#include <cmath>

#include "audio.h"

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;
constexpr uint8_t kEventQueueCapacity = 8;
constexpr size_t kChunkSamples = 128;
constexpr uint8_t kMaxTonesPerEvent = 3;
constexpr uint32_t kPlayerShotMinIntervalMs = 60;

enum class Priority : uint8_t { Low = 0, Normal = 1, High = 2 };

struct QueuedEvent {
    StarshipAudioEvent type;
};

struct EventVoice {
    bool active;
    StarshipAudioEvent type;
    uint8_t tone_index;
    uint8_t tone_count;
    uint32_t remaining_samples;
    float phase;
};

struct AudioState {
    EventVoice voice;
    QueuedEvent queue[kEventQueueCapacity];
    uint8_t queue_count;
    uint32_t last_shot_enqueue_ms;
    bool have_last_shot_ms;
};

AudioState s_state = {};
int16_t s_pcm[kChunkSamples] = {};
bool s_started = false;

float clamp_float(float value, float low, float high)
{
    return value < low ? low : (value > high ? high : value);
}

uint32_t sample_rate()
{
    const uint32_t rate = bsp_audio_sample_rate();
    return rate == 0 ? 16000U : rate;
}

uint32_t samples_for_ms(uint32_t duration_ms)
{
    const uint64_t samples = static_cast<uint64_t>(sample_rate()) * duration_ms / 1000U;
    return samples == 0 ? 1U : static_cast<uint32_t>(samples);
}

void advance_phase(float& phase, float frequency_hz)
{
    phase += kTwoPi * frequency_hz / static_cast<float>(sample_rate());
    if (phase >= kTwoPi) phase -= kTwoPi;
}

Priority event_priority(StarshipAudioEvent event)
{
    if (event == StarshipAudioEvent::PlayerDestroyed) return Priority::High;
    if (event == StarshipAudioEvent::PlayerShot) return Priority::Low;
    return Priority::Normal;
}

uint8_t event_tone_count(StarshipAudioEvent event)
{
    switch (event) {
        case StarshipAudioEvent::Start:
        case StarshipAudioEvent::SectorClear:
        case StarshipAudioEvent::PlayerDestroyed:
        case StarshipAudioEvent::EnemyDestroyed:
        case StarshipAudioEvent::XpCollected:
        case StarshipAudioEvent::PlayerShot:
        case StarshipAudioEvent::SkillActivatedLaser:
            return 1;
        case StarshipAudioEvent::SkillActivatedRapid:
        case StarshipAudioEvent::SkillActivatedInvincible:
            return 2;
        case StarshipAudioEvent::SkillActivatedSpiral:
        case StarshipAudioEvent::SkillActivatedSpread:
        case StarshipAudioEvent::Finish:
            return 3;
    }
    return 1;
}

/* Frequency/duration per (event, tone_index). Each of the five skill events
 * is deliberately distinguishable from the others by tone count and/or
 * pitch/rhythm, not just amplitude -- see plan section 6.3. */
float event_frequency(StarshipAudioEvent event, uint8_t tone_index)
{
    switch (event) {
        case StarshipAudioEvent::Start: return 660.0f;
        case StarshipAudioEvent::SectorClear: return 740.0f;
        case StarshipAudioEvent::PlayerShot: return 1000.0f;
        case StarshipAudioEvent::EnemyDestroyed: return tone_index == 0 ? 520.0f : 260.0f;
        case StarshipAudioEvent::PlayerDestroyed: return 90.0f;
        case StarshipAudioEvent::XpCollected: return 1250.0f;
        // Rapid: two quick high beeps, ascending -- fast "rat-a-tat" rhythm.
        case StarshipAudioEvent::SkillActivatedRapid: return tone_index == 0 ? 700.0f : 1000.0f;
        // Spiral: three-step smooth ascending sweep.
        case StarshipAudioEvent::SkillActivatedSpiral:
            return tone_index == 0 ? 500.0f : (tone_index == 1 ? 650.0f : 800.0f);
        // Spread: two same-pitch taps then a higher tap -- distinct rhythm
        // from Spiral's smooth sweep even though both use 3 tones.
        case StarshipAudioEvent::SkillActivatedSpread:
            return tone_index == 2 ? 900.0f : 600.0f;
        // Laser: single low sustained tone -- lowest pitch of the five,
        // held rather than stepped.
        case StarshipAudioEvent::SkillActivatedLaser: return 350.0f;
        // Invincible: low-then-high "shield up" whoosh.
        case StarshipAudioEvent::SkillActivatedInvincible: return tone_index == 0 ? 300.0f : 750.0f;
        case StarshipAudioEvent::Finish:
            return tone_index == 0 ? 523.0f : (tone_index == 1 ? 659.0f : 784.0f);
    }
    return 440.0f;
}

uint32_t event_duration_ms(StarshipAudioEvent event, uint8_t tone_index)
{
    switch (event) {
        case StarshipAudioEvent::Start: return 90;
        case StarshipAudioEvent::SectorClear: return 110;
        case StarshipAudioEvent::PlayerShot: return 16;
        case StarshipAudioEvent::EnemyDestroyed: return tone_index == 0 ? 35 : 55;
        case StarshipAudioEvent::PlayerDestroyed: return 220;
        case StarshipAudioEvent::XpCollected: return 45;
        case StarshipAudioEvent::SkillActivatedRapid: return 40;
        case StarshipAudioEvent::SkillActivatedSpiral: return 55;
        case StarshipAudioEvent::SkillActivatedSpread: return tone_index == 2 ? 60 : 35;
        case StarshipAudioEvent::SkillActivatedLaser: return 220;
        case StarshipAudioEvent::SkillActivatedInvincible: return tone_index == 0 ? 60 : 100;
        case StarshipAudioEvent::Finish: return tone_index == 2 ? 150 : 100;
    }
    return 80;
}

float event_amplitude(StarshipAudioEvent event)
{
    switch (event) {
        case StarshipAudioEvent::PlayerDestroyed: return 0.68f;
        case StarshipAudioEvent::Finish: return 0.46f;
        case StarshipAudioEvent::Start: return 0.38f;
        case StarshipAudioEvent::SectorClear: return 0.36f;
        case StarshipAudioEvent::EnemyDestroyed: return 0.34f;
        case StarshipAudioEvent::XpCollected: return 0.32f;
        case StarshipAudioEvent::PlayerShot: return 0.16f;
        case StarshipAudioEvent::SkillActivatedRapid:
        case StarshipAudioEvent::SkillActivatedSpiral:
        case StarshipAudioEvent::SkillActivatedSpread:
        case StarshipAudioEvent::SkillActivatedLaser:
        case StarshipAudioEvent::SkillActivatedInvincible:
            return 0.40f;
    }
    return 0.30f;
}

void start_next_event(AudioState& state)
{
    if (state.voice.active || state.queue_count == 0) return;
    state.voice.active = true;
    state.voice.type = state.queue[0].type;
    state.voice.tone_index = 0;
    state.voice.tone_count = event_tone_count(state.voice.type);
    state.voice.remaining_samples = samples_for_ms(event_duration_ms(state.voice.type, 0));
    state.voice.phase = 0.0f;
    for (uint8_t i = 1; i < state.queue_count; ++i) {
        state.queue[i - 1] = state.queue[i];
    }
    --state.queue_count;
}

void enqueue(AudioState& state, StarshipAudioEvent event)
{
    const Priority priority = event_priority(event);

    if (event == StarshipAudioEvent::PlayerDestroyed) {
        // Exactly-once-per-frame guard: never stack a second PlayerDestroyed
        // voice/queue entry even if the caller fires it twice for the same
        // tick (defense in depth -- the core already collapses same-tick
        // multi-hit deaths to a single event).
        if (state.voice.active && state.voice.type == StarshipAudioEvent::PlayerDestroyed) return;
        for (uint8_t i = 0; i < state.queue_count; ++i) {
            if (state.queue[i].type == StarshipAudioEvent::PlayerDestroyed) return;
        }
        // Highest priority: interrupt whatever lower-priority voice is
        // currently playing so the destroyed sound is always heard promptly.
        if (state.voice.active && event_priority(state.voice.type) != Priority::High) {
            state.voice.active = false;
            state.voice.remaining_samples = 0;
        }
    }

    if (state.queue_count < kEventQueueCapacity) {
        state.queue[state.queue_count++].type = event;
        return;
    }
    if (priority != Priority::High) return;  // queue full, not worth evicting for
    for (uint8_t i = 0; i < state.queue_count; ++i) {
        if (event_priority(state.queue[i].type) != Priority::High) {
            for (uint8_t j = i + 1; j < state.queue_count; ++j) {
                state.queue[j - 1] = state.queue[j];
            }
            --state.queue_count;
            state.queue[state.queue_count++].type = event;
            return;
        }
    }
}

int16_t saturate_sample(float sample)
{
    const float scaled = clamp_float(sample, -1.0f, 1.0f) * 32767.0f;
    return static_cast<int16_t>(scaled);
}

void render_samples(int16_t* output, size_t count, AudioState& state)
{
    for (size_t i = 0; i < count; ++i) {
        start_next_event(state);
        float mixed = 0.0f;
        if (state.voice.active) {
            const float frequency = event_frequency(state.voice.type, state.voice.tone_index);
            mixed += sinf(state.voice.phase) * event_amplitude(state.voice.type);
            advance_phase(state.voice.phase, frequency);
            --state.voice.remaining_samples;
            if (state.voice.remaining_samples == 0) {
                if (state.voice.tone_index + 1 < state.voice.tone_count) {
                    ++state.voice.tone_index;
                    state.voice.remaining_samples =
                        samples_for_ms(event_duration_ms(state.voice.type, state.voice.tone_index));
                    state.voice.phase = 0.0f;
                } else {
                    state.voice.active = false;
                }
            }
        }
        if (output) output[i] = saturate_sample(mixed);
    }
}

}  // namespace

void starship_audio_begin(void)
{
    s_state = AudioState();
    s_started = true;
    bsp_audio_amp(false);
}

void starship_audio_event(StarshipAudioEvent event)
{
    if (!s_started) return;
    if (event == StarshipAudioEvent::PlayerShot) {
        const uint32_t now = millis();
        if (s_state.have_last_shot_ms && now - s_state.last_shot_enqueue_ms < kPlayerShotMinIntervalMs) {
            return;  // throttle: never queue every single shot at high fire rates
        }
        s_state.last_shot_enqueue_ms = now;
        s_state.have_last_shot_ms = true;
    }
    enqueue(s_state, event);
}

void starship_audio_skill_activated(starship::SkillType skill)
{
    switch (skill) {
        case starship::SkillType::Rapid: starship_audio_event(StarshipAudioEvent::SkillActivatedRapid); return;
        case starship::SkillType::Spiral: starship_audio_event(StarshipAudioEvent::SkillActivatedSpiral); return;
        case starship::SkillType::Spread: starship_audio_event(StarshipAudioEvent::SkillActivatedSpread); return;
        case starship::SkillType::Laser: starship_audio_event(StarshipAudioEvent::SkillActivatedLaser); return;
        case starship::SkillType::Invincible: starship_audio_event(StarshipAudioEvent::SkillActivatedInvincible); return;
        case starship::SkillType::None: return;
    }
}

void starship_audio_step(void)
{
    if (!s_started || (!s_state.voice.active && s_state.queue_count == 0)) return;

    AudioState start = s_state;
    AudioState rendered = start;
    render_samples(s_pcm, kChunkSamples, rendered);
    bsp_audio_amp(true);
    const size_t accepted = bsp_audio_try_write_mono(s_pcm, kChunkSamples);
    if (accepted == 0) return;  // DMA has no space right now -- never block/spin

    // Re-run only the accepted prefix against the pre-render state so
    // oscillator phase and event duration stay tied to what the DMA
    // actually took, even on a short/partial zero-wait write.
    AudioState committed = start;
    render_samples(nullptr, accepted, committed);
    s_state = committed;
}

void starship_audio_end(void)
{
    if (!s_started) {
        // Still clear state even if begin() was never called for this
        // session, so a second run never inherits stale queue/phase data.
        s_state = AudioState();
        return;
    }
    static const int16_t silence[kChunkSamples] = {};
    (void)bsp_audio_try_write_mono(silence, kChunkSamples);
    bsp_audio_amp(false);
    s_state = AudioState();
    s_started = false;
}
