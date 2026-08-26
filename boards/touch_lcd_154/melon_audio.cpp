#include "melon_audio.h"

#include <Arduino.h>
#include <cmath>

#include "audio.h"

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 2.0f * kPi;
constexpr uint8_t kEventQueueCapacity = 8;
constexpr size_t kChunkSamples = 128;
constexpr uint32_t kEatMinIntervalMs = 35;

enum class Priority : uint8_t { Normal = 0, High = 1 };

// "Eat" isn't a MelonAudioEvent slot -- combo tier (0..3) needs a payload
// enum values don't carry, so it rides the same queue/voice machinery via
// a separate `is_eat` flag instead (the `type` field is ignored when set).
struct EventVoice {
    bool active;
    bool is_eat;
    MelonAudioEvent type;
    uint8_t tier;
    uint8_t tone_index;
    uint8_t tone_count;
    uint32_t remaining_samples;
    float phase;
};

struct QueueSlot {
    bool is_eat;
    MelonAudioEvent type;
    uint8_t tier;
};

struct AudioState {
    EventVoice voice;
    QueueSlot queue[kEventQueueCapacity];
    uint8_t queue_count;
    uint32_t last_eat_enqueue_ms;
    bool have_last_eat_ms;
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

Priority event_priority(bool is_eat, MelonAudioEvent type)
{
    if (is_eat) return Priority::Normal;
    if (type == MelonAudioEvent::Bomb || type == MelonAudioEvent::HighScore) return Priority::High;
    return Priority::Normal;
}

uint8_t event_tone_count(bool is_eat, MelonAudioEvent type)
{
    if (is_eat) return 1;
    switch (type) {
        case MelonAudioEvent::Bomb: return 1;
        case MelonAudioEvent::Shield: return 1;
        case MelonAudioEvent::Boost: return 2;
        case MelonAudioEvent::SkillPickup: return 1;
        case MelonAudioEvent::SkillBig: return 2;
        case MelonAudioEvent::SkillShield: return 1;
        case MelonAudioEvent::SkillMagnet: return 3;
        case MelonAudioEvent::HighScore: return 3;
    }
    return 1;
}

float event_frequency(bool is_eat, MelonAudioEvent type, uint8_t tier, uint8_t tone_index)
{
    if (is_eat) return 700.0f + static_cast<float>(tier) * 140.0f;
    switch (type) {
        case MelonAudioEvent::Bomb: return 130.0f;
        case MelonAudioEvent::Shield: return 550.0f;
        case MelonAudioEvent::Boost: return tone_index == 0 ? 520.0f : 900.0f;
        case MelonAudioEvent::SkillPickup: return 1000.0f;
        case MelonAudioEvent::SkillBig: return tone_index == 0 ? 400.0f : 700.0f;
        case MelonAudioEvent::SkillShield: return 600.0f;
        case MelonAudioEvent::SkillMagnet:
            return tone_index == 1 ? 650.0f : 500.0f;
        case MelonAudioEvent::HighScore:
            return tone_index == 0 ? 523.0f : (tone_index == 1 ? 659.0f : 784.0f);
    }
    return 440.0f;
}

uint32_t event_duration_ms(bool is_eat, MelonAudioEvent type, uint8_t tone_index)
{
    if (is_eat) return 40;
    switch (type) {
        case MelonAudioEvent::Bomb: return 170;
        case MelonAudioEvent::Shield: return 70;
        case MelonAudioEvent::Boost: return 50;
        case MelonAudioEvent::SkillPickup: return 50;
        case MelonAudioEvent::SkillBig: return 60;
        case MelonAudioEvent::SkillShield: return 140;
        case MelonAudioEvent::SkillMagnet: return 40;
        case MelonAudioEvent::HighScore: return tone_index == 2 ? 150 : 100;
    }
    return 80;
}

float event_amplitude(bool is_eat, MelonAudioEvent type, uint8_t tier)
{
    if (is_eat) return 0.26f + static_cast<float>(tier) * 0.04f;
    switch (type) {
        case MelonAudioEvent::Bomb: return 0.60f;
        case MelonAudioEvent::Shield: return 0.32f;
        case MelonAudioEvent::Boost: return 0.42f;
        case MelonAudioEvent::SkillPickup: return 0.34f;
        case MelonAudioEvent::SkillBig: return 0.40f;
        case MelonAudioEvent::SkillShield: return 0.38f;
        case MelonAudioEvent::SkillMagnet: return 0.38f;
        case MelonAudioEvent::HighScore: return 0.46f;
    }
    return 0.30f;
}

void start_next_event(AudioState& state)
{
    if (state.voice.active || state.queue_count == 0) return;
    const QueueSlot& slot = state.queue[0];
    state.voice.active = true;
    state.voice.is_eat = slot.is_eat;
    state.voice.type = slot.type;
    state.voice.tier = slot.tier;
    state.voice.tone_index = 0;
    state.voice.tone_count = event_tone_count(slot.is_eat, slot.type);
    state.voice.remaining_samples =
        samples_for_ms(event_duration_ms(slot.is_eat, slot.type, 0));
    state.voice.phase = 0.0f;
    for (uint8_t i = 1; i < state.queue_count; ++i) {
        state.queue[i - 1] = state.queue[i];
    }
    --state.queue_count;
}

void enqueue(AudioState& state, bool is_eat, MelonAudioEvent type, uint8_t tier)
{
    const Priority priority = event_priority(is_eat, type);

    if (priority == Priority::High) {
        if (state.voice.active && event_priority(state.voice.is_eat, state.voice.type) != Priority::High) {
            state.voice.active = false;
            state.voice.remaining_samples = 0;
        }
    }

    if (state.queue_count < kEventQueueCapacity) {
        state.queue[state.queue_count++] = {is_eat, type, tier};
        return;
    }
    if (priority != Priority::High) return;  // queue full, not worth evicting for
    for (uint8_t i = 0; i < state.queue_count; ++i) {
        if (event_priority(state.queue[i].is_eat, state.queue[i].type) != Priority::High) {
            for (uint8_t j = i + 1; j < state.queue_count; ++j) {
                state.queue[j - 1] = state.queue[j];
            }
            --state.queue_count;
            state.queue[state.queue_count++] = {is_eat, type, tier};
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
            const float frequency =
                event_frequency(state.voice.is_eat, state.voice.type, state.voice.tier, state.voice.tone_index);
            const float amplitude = event_amplitude(state.voice.is_eat, state.voice.type, state.voice.tier);
            mixed += sinf(state.voice.phase) * amplitude;
            advance_phase(state.voice.phase, frequency);
            --state.voice.remaining_samples;
            if (state.voice.remaining_samples == 0) {
                if (state.voice.tone_index + 1 < state.voice.tone_count) {
                    ++state.voice.tone_index;
                    state.voice.remaining_samples = samples_for_ms(
                        event_duration_ms(state.voice.is_eat, state.voice.type, state.voice.tone_index));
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

void melon_audio_begin(void)
{
    s_state = AudioState();
    s_started = true;
    bsp_audio_amp(false);
}

void melon_audio_event_eat(uint8_t combo_tier)
{
    if (!s_started) return;
    const uint32_t now = millis();
    if (s_state.have_last_eat_ms && now - s_state.last_eat_enqueue_ms < kEatMinIntervalMs) return;
    s_state.last_eat_enqueue_ms = now;
    s_state.have_last_eat_ms = true;
    enqueue(s_state, true, MelonAudioEvent::Bomb /* unused for is_eat=true */, combo_tier > 3 ? 3 : combo_tier);
}

void melon_audio_event(MelonAudioEvent event)
{
    if (!s_started) return;
    enqueue(s_state, false, event, 0);
}

void melon_audio_step(void)
{
    if (!s_started || (!s_state.voice.active && s_state.queue_count == 0)) return;

    AudioState start = s_state;
    AudioState rendered = start;
    render_samples(s_pcm, kChunkSamples, rendered);
    bsp_audio_amp(true);
    const size_t accepted = bsp_audio_try_write_mono(s_pcm, kChunkSamples);
    if (accepted == 0) return;  // DMA has no space right now -- never block/spin

    AudioState committed = start;
    render_samples(nullptr, accepted, committed);
    s_state = committed;
}

void melon_audio_end(void)
{
    if (!s_started) {
        s_state = AudioState();
        return;
    }
    static const int16_t silence[kChunkSamples] = {};
    (void)bsp_audio_try_write_mono(silence, kChunkSamples);
    bsp_audio_amp(false);
    s_state = AudioState();
    s_started = false;
}
