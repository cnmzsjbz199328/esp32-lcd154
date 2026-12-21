#include "gemini_settings.h"

#include <Preferences.h>
#include <string.h>

namespace ecp {
namespace settings {

namespace {

constexpr const char* GEMINI_NAMESPACE = "ecp_gemini";
constexpr const char* const GEMINI_KEYS[] = {"api_key", "backup_key", "backup_key2", "model", "route_v1"};
constexpr size_t GEMINI_BLOB_MAX_BYTES = 128;

Preferences s_gemini_prefs;
bool s_gemini_inited = false;

bool gemini_ready()
{
    if (!s_gemini_inited) s_gemini_inited = s_gemini_prefs.begin(GEMINI_NAMESPACE, false);
    return s_gemini_inited;
}

bool known_key(const char* key)
{
    if (!key) return false;
    for (const char* known : GEMINI_KEYS) {
        if (strcmp(key, known) == 0) return true;
    }
    return false;
}

}  // namespace

bool get_gemini_string(const char* key, char* out, size_t size)
{
    if (!known_key(key) || !out || size == 0 || !gemini_ready()) return false;
    out[0] = '\0';
    if (!s_gemini_prefs.isKey(key)) return false;
    // Copies straight into the caller's buffer: no String holds a key.
    return s_gemini_prefs.getString(key, out, size) > 0;
}

bool set_gemini_string(const char* key, const char* value)
{
    if (!known_key(key) || !value || !gemini_ready()) return false;
    return s_gemini_prefs.putString(key, value) == strlen(value);
}

bool get_gemini_blob(const char* key, uint8_t* out, size_t& size)
{
    if (!known_key(key) || !out || !gemini_ready()) return false;
    if (!s_gemini_prefs.isKey(key)) return false;
    const size_t length = s_gemini_prefs.getBytesLength(key);
    if (length == 0 || length > size || length > GEMINI_BLOB_MAX_BYTES) return false;
    if (s_gemini_prefs.getBytes(key, out, length) != length) return false;
    size = length;
    return true;
}

bool set_gemini_blob(const char* key, const uint8_t* data, size_t size)
{
    if (!known_key(key) || !data || size == 0 || size > GEMINI_BLOB_MAX_BYTES || !gemini_ready()) return false;
    return s_gemini_prefs.putBytes(key, data, size) == size;
}

bool clear_gemini(void)
{
    return gemini_ready() && s_gemini_prefs.clear();
}

}  // namespace settings
}  // namespace ecp
