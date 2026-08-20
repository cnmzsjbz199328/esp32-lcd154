#ifndef CORE_CONSTANTS_H
#define CORE_CONSTANTS_H

#include <cmath>

// Arduino.h exports PI/TWO_PI as preprocessor macros. They would rewrite the
// namespaced constants below whenever a board adapter includes Arduino first.
#ifdef PI
#undef PI
#endif
#ifdef TWO_PI
#undef TWO_PI
#endif

namespace core {

// scalar_t: use double on native/desktop for test precision.
// On ESP32 targets, define SOLAR_FORCE_FLOAT to use single-precision FPU.
// ESP32-S3 has a hardware FPU for float but emulates double in software.
#if defined(SOLAR_FORCE_FLOAT) || defined(ARDUINO)
using scalar_t = float;
#else
using scalar_t = double;
#endif

constexpr scalar_t PI     = 3.14159265358979323846;
constexpr scalar_t TWO_PI = 2.0 * PI;

} // namespace core

#endif // CORE_CONSTANTS_H
