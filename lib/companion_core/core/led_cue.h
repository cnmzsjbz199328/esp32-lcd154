#ifndef CORE_LED_CUE_H
#define CORE_LED_CUE_H

#include <cmath>
#include <cstdint>

#ifdef TWO_PI
#undef TWO_PI
#endif

namespace core {

/**
 * @brief The 8-LED ring as an output surface, driven from app state.
 *
 * Why this exists as a core/ type rather than as calls into bsp_led: the ring
 * is a display, and every rule about what belongs in core/ applies to it. The
 * pattern maths is pure, deterministic and worth unit-testing (a chase that
 * never reaches the last LED, or a meter that saturates at 7/8, is exactly the
 * kind of off-by-one nobody notices by squinting at a lit board). The platform
 * layer's only job is to copy led(i) into bsp_led_stage(i, ...).
 *
 * â”€â”€ Division of labour with the screen â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€â”€
 *
 * The 128x128 panel is 21x16 characters. That is a terminal's worth of space,
 * and every row spent on a status word is a row not spent on content. So:
 *
 *     the screen says WHAT it is      (station name, track title, time)
 *     the ring says HOW IT IS GOING   (connecting, playing, paused, failed)
 *
 * A ring can express four things and only four: colour (which state), how many
 * LEDs are lit (magnitude), which one is lit (position), and how it moves
 * (transition). Those four happen to cover every "ON AIR" / "CONNECTING..." /
 * spinner / progress bar that was eating panel rows, which is why moving them
 * off the screen is a net gain rather than a trade.
 *
 * Zero allocation, no Arduino, float-safe over long uptimes.
 */

constexpr uint8_t LED_RING_COUNT = 8;

struct LedColor {
    uint8_t r{0}, g{0}, b{0};

    constexpr LedColor() = default;
    constexpr LedColor(uint8_t rr, uint8_t gg, uint8_t bb) : r(rr), g(gg), b(bb) {}

    // Scales toward black. Used for every dimming path so brightness handling
    // stays in one place; WS2812B has no per-LED gamma, so this is linear on
    // purpose and the callers pick perceptually spaced levels.
    LedColor scaled(float k) const {
        if (k <= 0.0f) return LedColor{};
        if (k > 1.0f) k = 1.0f;
        return LedColor{static_cast<uint8_t>(static_cast<float>(r) * k + 0.5f),
                        static_cast<uint8_t>(static_cast<float>(g) * k + 0.5f),
                        static_cast<uint8_t>(static_cast<float>(b) * k + 0.5f)};
    }

    bool operator==(const LedColor& o) const { return r == o.r && g == o.g && b == o.b; }
    bool operator!=(const LedColor& o) const { return !(*this == o); }
};

// The ring's vocabulary. Deliberately small: an indicator that can express
// twelve different things expresses none of them, because nobody memorises
// twelve. Five states and two magnitudes is what a user can actually learn.
enum class LedPattern : uint8_t {
    OFF = 0,
    SOLID,    // whole ring steady            â€” a settled state (paused)
    BREATHE,  // whole ring pulsing slowly    â€” steady but live (on air, idle)
    CHASE,    // one dot orbiting             â€” working on it (connecting, thinking)
    BLINK,    // whole ring hard on/off       â€” needs attention (error, alarm)
    LEVEL,    // first N of 8 lit             â€” progress, volume
    METER,    // per-LED magnitude            â€” spectrum, mic level
};

// Shared colour vocabulary. These are the ring's half of the same status
// language app_radio.cpp uses on screen, so the LED and the panel can never
// disagree about what "connecting" looks like.
namespace LedPalette {
constexpr LedColor GREEN {0,   255, 90};
constexpr LedColor BLUE  {0,   160, 255};
constexpr LedColor PURPLE{170, 60,  255};
constexpr LedColor AMBER {255, 130, 0};
constexpr LedColor RED   {255, 30,  30};
constexpr LedColor WHITE {255, 255, 255};
} // namespace LedPalette

class LedRing {
public:
    // --- Pattern selection ---

    // `speed` is in cycles per second for BREATHE/CHASE/BLINK, ignored
    // otherwise. Re-selecting the pattern already running does not restart its
    // phase, so a status refresh every frame does not freeze the animation.
    void setPattern(LedPattern pattern, const LedColor& color, float speed = 1.0f) {
        if (pattern != m_pattern) {
            m_pattern = pattern;
            m_phase = 0.0f;
        }
        m_color = color;
        m_speed = (speed <= 0.0f) ? 1.0f : speed;
    }

    void off() { setPattern(LedPattern::OFF, LedColor{}); }

    LedPattern pattern() const { return m_pattern; }

    // --- Magnitude inputs ---

    // 0..1 fill for LEVEL.
    void setLevel(float norm) { m_level = clamp01(norm); }

    // Per-band magnitude for METER. Out-of-range indices are ignored rather
    // than clamped into band 7, which would pile every stray write onto one LED.
    void setBand(uint8_t index, float norm) {
        if (index < LED_RING_COUNT) m_band[index] = clamp01(norm);
    }

    // --- Transient overlay ---
    //
    // A short-lived highlight painted on top of whatever pattern is running,
    // for events that are worth one glance and should not become a mode:
    // "you switched to preset 3", "the reminder fired". It expires on its own,
    // so no caller has to remember to clear it.
    void flash(uint8_t index, const LedColor& color, float seconds = 1.0f) {
        if (index >= LED_RING_COUNT) return;
        m_flashIndex = index;
        m_flashColor = color;
        m_flashLeft  = (seconds < 0.0f) ? 0.0f : seconds;
        m_flashTotal = m_flashLeft;
    }

    // Whole-ring version of flash(), for events with no position.
    void flashAll(const LedColor& color, float seconds = 1.0f) {
        flash(LED_RING_COUNT, color, seconds); // index == COUNT means "all"
        m_flashIndex = LED_RING_COUNT;
        m_flashColor = color;
        m_flashLeft  = (seconds < 0.0f) ? 0.0f : seconds;
        m_flashTotal = m_flashLeft;
    }

    bool flashing() const { return m_flashLeft > 0.0f; }

    // --- Frame update ---

    void update(float deltaTime) {
        if (deltaTime < 0.0f) deltaTime = 0.0f;

        // Phase is kept in turns (0..1) and wrapped every cycle rather than
        // accumulated in seconds. An accumulating float loses resolution after
        // a few days of uptime and the animation visibly stutters; this device
        // is meant to sit on a desk for weeks.
        m_phase += deltaTime * m_speed;
        if (m_phase >= 1.0f) m_phase -= std::floor(m_phase);

        if (m_flashLeft > 0.0f) {
            m_flashLeft -= deltaTime;
            if (m_flashLeft < 0.0f) m_flashLeft = 0.0f;
        }

        render();
    }

    const LedColor& led(uint8_t index) const {
        return m_out[index < LED_RING_COUNT ? index : 0];
    }

private:
    static float clamp01(float v) {
        if (!(v > 0.0f)) return 0.0f; // also catches NaN
        return (v > 1.0f) ? 1.0f : v;
    }

    void render() {
        switch (m_pattern) {
            case LedPattern::OFF:
                for (uint8_t i = 0; i < LED_RING_COUNT; ++i) m_out[i] = LedColor{};
                break;

            case LedPattern::SOLID:
                for (uint8_t i = 0; i < LED_RING_COUNT; ++i) m_out[i] = m_color;
                break;

            case LedPattern::BREATHE: {
                // Never fully dark: a breathe that reaches zero reads as a
                // fault, not as a heartbeat.
                const float k = 0.15f + 0.85f * (0.5f - 0.5f * std::cos(m_phase * TWO_PI));
                const LedColor c = m_color.scaled(k);
                for (uint8_t i = 0; i < LED_RING_COUNT; ++i) m_out[i] = c;
                break;
            }

            case LedPattern::CHASE: {
                // A moving head with a trailing comet tail. The tail is what
                // makes 8 discrete LEDs read as motion instead of as a single
                // LED being switched around at random.
                const float head = m_phase * static_cast<float>(LED_RING_COUNT);
                for (uint8_t i = 0; i < LED_RING_COUNT; ++i) {
                    float d = head - static_cast<float>(i);
                    if (d < 0.0f) d += static_cast<float>(LED_RING_COUNT); // wrap the tail
                    const float k = (d < TAIL_LEN) ? (1.0f - d / TAIL_LEN) : 0.0f;
                    m_out[i] = m_color.scaled(k);
                }
                break;
            }

            case LedPattern::BLINK: {
                const bool on = (m_phase < 0.5f);
                const LedColor c = on ? m_color : LedColor{};
                for (uint8_t i = 0; i < LED_RING_COUNT; ++i) m_out[i] = c;
                break;
            }

            case LedPattern::LEVEL: {
                // The partially-filled LED is dimmed by the fractional part, so
                // 8 LEDs resolve about 40 steps instead of 8.
                const float lit = m_level * static_cast<float>(LED_RING_COUNT);
                for (uint8_t i = 0; i < LED_RING_COUNT; ++i) {
                    const float d = lit - static_cast<float>(i);
                    const float k = (d >= 1.0f) ? 1.0f : ((d <= 0.0f) ? 0.0f : d);
                    m_out[i] = m_color.scaled(k);
                }
                break;
            }

            case LedPattern::METER:
                for (uint8_t i = 0; i < LED_RING_COUNT; ++i) {
                    // Floor at MIN_METER rather than 0: a spectrum band that
                    // momentarily hits zero should dim, not drop out of the
                    // ring, or the ring looks broken on quiet passages.
                    const float k = MIN_METER + (1.0f - MIN_METER) * m_band[i];
                    m_out[i] = bandColor(i).scaled(k);
                }
                break;
        }

        applyFlash();
    }

    // METER paints a fixed hue per position so the ring reads as a spectrum
    // (low bands one colour, high bands another) rather than as eight
    // independent lamps. Matches the on-screen bar colouring the radio app used
    // before the bars moved off the panel.
    static LedColor bandColor(uint8_t i) {
        switch (i % 3) {
            case 1:  return LedPalette::GREEN;
            case 2:  return LedPalette::PURPLE;
            default: return LedPalette::BLUE;
        }
    }

    void applyFlash() {
        if (m_flashLeft <= 0.0f || m_flashTotal <= 0.0f) return;
        // Fade out over the flash's lifetime so it decays instead of vanishing.
        const float k = m_flashLeft / m_flashTotal;
        const LedColor c = m_flashColor.scaled(k);
        if (m_flashIndex >= LED_RING_COUNT) {
            for (uint8_t i = 0; i < LED_RING_COUNT; ++i) m_out[i] = c;
        } else {
            m_out[m_flashIndex] = c;
        }
    }

    static constexpr float TWO_PI     = 6.2831853f;
    static constexpr float TAIL_LEN   = 3.0f;  // LEDs of comet tail in CHASE
    static constexpr float MIN_METER  = 0.06f; // floor so a silent band still glows

    LedPattern m_pattern{LedPattern::OFF};
    LedColor   m_color{};
    float      m_speed{1.0f};
    float      m_phase{0.0f};

    float      m_level{0.0f};
    float      m_band[LED_RING_COUNT]{};

    uint8_t    m_flashIndex{LED_RING_COUNT};
    LedColor   m_flashColor{};
    float      m_flashLeft{0.0f};
    float      m_flashTotal{0.0f};

    LedColor   m_out[LED_RING_COUNT]{};
};

} // namespace core

#endif // CORE_LED_CUE_H
