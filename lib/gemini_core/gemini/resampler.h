// Streaming 24 kHz -> 16 kHz resampler for Gemini's reply audio.
//
// The board's I2S runs at 16 kHz for both microphone and speaker (they share
// one full-duplex I2S port), while the Live API sends 24 kHz PCM16. Polyphase
// FIR: upsample by 2, low-pass at 7.5 kHz, keep every third sample. The
// history carries over between calls, so chunks can be of any size.
#pragma once
#include <cstddef>
#include <cstdint>

namespace gemini {

class Resampler24To16 {
public:
    static constexpr int kTapsPerPhase = 32;
    static constexpr int kTaps         = 2 * kTapsPerPhase;  // at 48 kHz

    Resampler24To16();
    /// Forgets all history, for the start of a new reply.
    void reset();
    /// Consumes all `count` input samples; writes at most `capacity` outputs
    /// and returns how many. Two outputs per three inputs on average: a
    /// capacity of count * 2 / 3 + 2 always suffices.
    std::size_t process(const int16_t* in, std::size_t count, int16_t* out, std::size_t capacity);

private:
    int16_t _coefficients[kTaps];       // Q14, two phases interleaved
    int16_t _history[2 * kTapsPerPhase] = {};
    int _newest                         = 0;  // index of the newest sample in _history
    int _offset                         = 0;  // upsampled position of the next output minus 2 * inputs
};

}  // namespace gemini
