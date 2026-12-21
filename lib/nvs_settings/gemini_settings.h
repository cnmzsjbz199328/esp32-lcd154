#pragma once

#include <stddef.h>
#include <stdint.h>

// Gemini Agent configuration in its own NVS namespace, "ecp_gemini", fully
// separate from ecp_cfg (WiFi, volume, brightness), the game rankings and
// XiaoZhi's old binding data in xz_cfg, which Gemini never touches.
//
// Entries (lib/gemini_core/gemini/gemini_config.cpp decides what goes in them):
//   api_key, backup_key, backup_key2  API keys, plain text (NVS is not encrypted
//                                     on this board: whoever can read the flash
//                                     can read them)
//   model                             legacy model name
//   route_v1                          70-byte route profile blob
// Only these names are accepted. Nothing here logs a value.
namespace ecp {
namespace settings {

bool get_gemini_string(const char* key, char* out, size_t size);
bool set_gemini_string(const char* key, const char* value);
bool get_gemini_blob(const char* key, uint8_t* out, size_t& size);
bool set_gemini_blob(const char* key, const uint8_t* data, size_t size);
// Erases the ecp_gemini namespace and nothing else.
bool clear_gemini(void);

}  // namespace settings
}  // namespace ecp
