#include "resampler.h"
#include <cmath>
#include <cstring>

namespace gemini {

namespace {

constexpr double kPi     = 3.14159265358979323846;
constexpr double kRate   = 48000.0;  // after upsampling by 2
constexpr double kCutoff = 7500.0;   // below the 8 kHz Nyquist frequency of 16 kHz

}  // namespace

Resampler24To16::Resampler24To16()
{
    // Windowed sinc (Hamming), normalised to a gain of 2 to make up for the
    // zeros that upsampling inserts.
    double taps[kTaps];
    double sum           = 0;
    const double centre  = (kTaps - 1) / 2.0;
    const double cutoff  = kCutoff / kRate;
    for (int i = 0; i < kTaps; ++i) {
        const double x      = i - centre;
        const double sinc   = x == 0 ? 2 * cutoff : std::sin(2 * kPi * cutoff * x) / (kPi * x);
        const double window = 0.54 - 0.46 * std::cos(2 * kPi * i / (kTaps - 1));
        taps[i]             = sinc * window;
        sum += taps[i];
    }
    for (int i = 0; i < kTaps; ++i) {
        _coefficients[i] = static_cast<int16_t>(std::lround(taps[i] * 2 / sum * 16384));
    }
    reset();
}

void Resampler24To16::reset()
{
    std::memset(_history, 0, sizeof(_history));
    _newest = 0;
    _offset = 0;
}

std::size_t Resampler24To16::process(const int16_t* in, std::size_t count, int16_t* out, std::size_t capacity)
{
    constexpr int kSize = 2 * kTapsPerPhase;  // power of two
    std::size_t made    = 0;
    for (std::size_t i = 0; i < count; ++i) {
        _newest           = (_newest + 1) & (kSize - 1);
        _history[_newest] = in[i];
        _offset -= 2;
        while (_offset <= -1) {
            // Output at upsampled position t: taps of its parity, the newest
            // input it may use is floor(t / 2), j0 samples back from _newest.
            const int phase = _offset & 1;
            const int back  = -((_offset - phase) / 2) - 1;
            int32_t sum     = 0;
            for (int j = 0; j < kTapsPerPhase; ++j) {
                sum += static_cast<int32_t>(_coefficients[phase + 2 * j]) *
                       _history[(_newest - back - j) & (kSize - 1)];
            }
            sum = (sum + (1 << 13)) >> 14;
            if (sum > 32767) sum = 32767;
            if (sum < -32768) sum = -32768;
            if (made < capacity) out[made++] = static_cast<int16_t>(sum);
            _offset += 3;
        }
    }
    return made;
}

}  // namespace gemini
