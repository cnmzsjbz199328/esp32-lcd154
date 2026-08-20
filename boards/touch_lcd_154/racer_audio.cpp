#include "racer_audio.h"

#include <cmath>
#include <stdint.h>

#include "audio.h"
#include "racer_types.h"

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;
constexpr uint8_t kEventQueueCapacity = 8;
constexpr size_t kChunkSamples = 128;

struct QueuedEvent {
    RacerAudioEvent type;
};

struct EventVoice {
    bool active;
    RacerAudioEvent type;
    uint8_t tone_index;
    uint32_t remaining_samples;
    float phase;
};

struct AudioState {
    float engine_phase;
    EventVoice voice;
    QueuedEvent queue[kEventQueueCapacity];
    uint8_t queue_count;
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

bool is_collision(RacerAudioEvent event)
{
    return event == RacerAudioEvent::Collision;
}

uint32_t event_duration_ms(RacerAudioEvent event, uint8_t tone_index)
{
    if (event == RacerAudioEvent::Collision) return 180;
    if (event == RacerAudioEvent::Finish) return tone_index == 2 ? 150 : 100;
    if (event == RacerAudioEvent::Start) return 100;
    if (event == RacerAudioEvent::Overtake) return 90;
    return 110;
}

float event_frequency(RacerAudioEvent event, uint8_t tone_index)
{
    switch (event) {
        case RacerAudioEvent::Start: return 880.0f;
        case RacerAudioEvent::Collision: return 110.0f;
        case RacerAudioEvent::Overtake: return 660.0f;
        case RacerAudioEvent::Lap: return 520.0f;
        case RacerAudioEvent::Finish:
            return tone_index == 0 ? 523.0f : (tone_index == 1 ? 659.0f : 784.0f);
    }
    return 440.0f;
}

float event_amplitude(RacerAudioEvent event)
{
    switch (event) {
        case RacerAudioEvent::Collision: return 0.62f;
        case RacerAudioEvent::Finish: return 0.46f;
        case RacerAudioEvent::Start: return 0.38f;
        case RacerAudioEvent::Overtake: return 0.34f;
        case RacerAudioEvent::Lap: return 0.30f;
    }
    return 0.30f;
}

void start_next_event(AudioState& state)
{
    if (state.voice.active || state.queue_count == 0) return;
    state.voice.active = true;
    state.voice.type = state.queue[0].type;
    state.voice.tone_index = 0;
    state.voice.remaining_samples = samples_for_ms(event_duration_ms(state.voice.type, 0));
    state.voice.phase = 0.0f;
    for (uint8_t i = 1; i < state.queue_count; ++i) {
        state.queue[i - 1] = state.queue[i];
    }
    --state.queue_count;
}

void enqueue(AudioState& state, RacerAudioEvent event)
{
    /* A collision is the high-priority feedback. It may interrupt a lower
     * priority tone, and it can evict the oldest queued non-collision event. */
    if (is_collision(event) && state.voice.active && !is_collision(state.voice.type)) {
        state.voice.active = false;
        state.voice.remaining_samples = 0;
    }
    if (state.queue_count < kEventQueueCapacity) {
        state.queue[state.queue_count++].type = event;
        return;
    }
    if (!is_collision(event)) return;
    for (uint8_t i = 0; i < state.queue_count; ++i) {
        if (!is_collision(state.queue[i].type)) {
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

void render_samples(int16_t* output, size_t count, AudioState& state,
                    bool racing, float speed)
{
    const float speed_ratio = clamp_float(speed / racer::kMaxBoostedSpeed, 0.0f, 1.0f);
    const float engine_frequency = 90.0f + speed_ratio * 720.0f;
    for (size_t i = 0; i < count; ++i) {
        start_next_event(state);
        float mixed = 0.0f;
        if (racing) {
            const float engine_level = state.voice.active ? 0.07f : 0.14f;
            mixed += sinf(state.engine_phase) * engine_level;
            advance_phase(state.engine_phase, engine_frequency);
        }
        if (state.voice.active) {
            const float frequency = event_frequency(state.voice.type, state.voice.tone_index);
            mixed += sinf(state.voice.phase) * event_amplitude(state.voice.type);
            advance_phase(state.voice.phase, frequency);
            --state.voice.remaining_samples;
            if (state.voice.remaining_samples == 0) {
                if (state.voice.type == RacerAudioEvent::Finish && state.voice.tone_index < 2) {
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

void racer_audio_begin(void)
{
    s_state = AudioState();
    s_started = true;
    bsp_audio_amp(false);
}

void racer_audio_event(RacerAudioEvent event)
{
    if (!s_started) return;
    enqueue(s_state, event);
}

void racer_audio_step(bool racing, float speed)
{
    if (!s_started || (!racing && !s_state.voice.active && s_state.queue_count == 0)) return;

    AudioState start = s_state;
    AudioState rendered = start;
    render_samples(s_pcm, kChunkSamples, rendered, racing, speed);
    bsp_audio_amp(true);
    const size_t accepted = bsp_audio_try_write_mono(s_pcm, kChunkSamples);
    if (accepted == 0) return;

    /* Re-run only the accepted prefix against the pre-render state. This
     * keeps oscillator phase and event duration tied to DMA acceptance even
     * if a zero-wait write accepts a short prefix. */
    AudioState committed = start;
    render_samples(nullptr, accepted, committed, racing, speed);
    s_state = committed;
}

void racer_audio_end(void)
{
    if (!s_started) return;
    static const int16_t silence[kChunkSamples] = {};
    (void)bsp_audio_try_write_mono(silence, kChunkSamples);
    bsp_audio_amp(false);
    s_state = AudioState();
    s_started = false;
}
