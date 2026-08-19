#include "xiaozhi_storage.h"

#include <Preferences.h>
#include <esp_system.h>
#include <stdio.h>
#include <string.h>

namespace xz {

namespace {
constexpr const char* NVS_NAMESPACE = "xz_cfg";
constexpr const char* KEY_CLIENT_ID = "client_id";
constexpr const char* KEY_WS_URL = "ws_url";
constexpr const char* KEY_WS_TOKEN = "ws_token";

Preferences s_prefs;
bool s_inited = false;

void init()
{
    if (s_inited) return;
    s_prefs.begin(NVS_NAMESPACE, false);
    s_inited = true;
}
}  // namespace

String get_or_create_client_id()
{
    init();

    String client_id = s_prefs.getString(KEY_CLIENT_ID, "");
    if (client_id.length() > 0) return client_id;

    uint8_t bytes[16];
    esp_fill_random(bytes, sizeof(bytes));
    // RFC 4122 section 4.4: version 4 and the RFC variant.
    bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0f) | 0x40);
    bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3f) | 0x80);

    char uuid[37];
    snprintf(uuid, sizeof(uuid),
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             bytes[0], bytes[1], bytes[2], bytes[3],
             bytes[4], bytes[5], bytes[6], bytes[7],
             bytes[8], bytes[9], bytes[10], bytes[11], bytes[12], bytes[13],
             bytes[14], bytes[15]);
    client_id = uuid;
    s_prefs.putString(KEY_CLIENT_ID, client_id);
    return client_id;
}

bool get_websocket_config(WebsocketConfig& out)
{
    init();
    out.url = s_prefs.getString(KEY_WS_URL, "");
    out.token = s_prefs.getString(KEY_WS_TOKEN, "");
    out.activated = out.url.length() > 0 && out.token.length() > 0;
    return out.activated;
}

bool set_websocket_config(const char* url, const char* token)
{
    if (!url || !token || url[0] == '\0' || token[0] == '\0') return false;
    init();
    s_prefs.putString(KEY_WS_URL, url);
    s_prefs.putString(KEY_WS_TOKEN, token);
    return true;
}

void clear_all()
{
    init();
    s_prefs.remove(KEY_CLIENT_ID);
    s_prefs.remove(KEY_WS_URL);
    s_prefs.remove(KEY_WS_TOKEN);
}

}  // namespace xz
