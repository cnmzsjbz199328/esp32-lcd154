#pragma once

/* Local build configuration shim for the vendored Helix AAC C sources. */

#ifndef AAC_MAX_OUTPUT_SIZE
#define AAC_MAX_OUTPUT_SIZE (1024 * 8)
#endif

#ifndef AAC_MAX_FRAME_SIZE
#define AAC_MAX_FRAME_SIZE 2100
#endif

#ifndef AAC_MIN_FRAME_SIZE
#define AAC_MIN_FRAME_SIZE 1024
#endif

#ifndef HELIX_FEATURE_AUDIO_CODEC_AAC_SBR
#define HELIX_FEATURE_AUDIO_CODEC_AAC_SBR
#endif

