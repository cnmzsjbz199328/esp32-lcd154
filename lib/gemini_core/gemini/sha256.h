// SHA-256 (FIPS 180-4), for answering GCHK without sending a key back.
#pragma once
#include <cstddef>
#include <cstdint>

namespace gemini {

void sha256(const uint8_t* data, std::size_t length, uint8_t out[32]);
/// Lower-case hex of SHA-256(text), 64 characters and '\0'.
void sha256Hex(const char* text, char out[65]);

}  // namespace gemini
