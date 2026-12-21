#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace net {

constexpr size_t MAX_URL_LEN = 512;

enum class HttpResult : uint8_t {
    OK = 0,
    NO_NETWORK,
    BAD_URL,
    CONNECT_FAILED,
    HTTP_ERROR,
    READ_FAILED,
    ENDED,
};

class HttpStream {
public:
    virtual ~HttpStream() = default;
    virtual HttpResult open(const char* url) = 0;
    virtual size_t read(uint8_t* dst, size_t len) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;
    virtual HttpResult lastResult() const = 0;
    virtual uint32_t contentLength() const { return 0; }
    // Empty when the server didn't report one. bsp_mp3 uses this to refuse
    // decoding streams it knows aren't MP3 (e.g. AAC) before they ever reach
    // the Helix decoder -- see http_mp3_source.h.
    virtual const char* contentType() const { return ""; }
};

struct ResolveResult {
    bool success{false};
    char url[MAX_URL_LEN]{};
    bool proxied{false};
    bool live{false};
    char error[64]{};
    char episode_title[96]{};
};

namespace detail {

inline const char* value_after_key(const char* json, const char* key)
{
    if (!json || !key) return nullptr;
    char pattern[40];
    const int n = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (n <= 0 || static_cast<size_t>(n) >= sizeof(pattern)) return nullptr;
    const char* at = strstr(json, pattern);
    if (!at) return nullptr;
    at += n;
    while (*at == ' ' || *at == '\t' || *at == ':') ++at;
    return *at ? at : nullptr;
}

inline bool json_bool(const char* json, const char* key, bool& out)
{
    const char* at = value_after_key(json, key);
    if (!at) return false;
    if (strncmp(at, "true", 4) == 0) { out = true; return true; }
    if (strncmp(at, "false", 5) == 0) { out = false; return true; }
    return false;
}

inline bool json_string(const char* json, const char* key, char* out, size_t cap)
{
    if (!out || cap == 0) return false;
    out[0] = '\0';
    const char* at = value_after_key(json, key);
    if (!at || *at != '\"') return false;
    ++at;
    size_t n = 0;
    while (*at && *at != '\"') {
        if (*at == '\\' && *(at + 1)) ++at;
        if (n + 1 >= cap) return false;
        out[n++] = *at++;
    }
    if (*at != '\"') return false;
    out[n] = '\0';
    return true;
}

}  // namespace detail

inline bool parse_resolve_response(const char* json, const char* backend,
                                   ResolveResult& out)
{
    out = ResolveResult{};
    bool success = false;
    if (!detail::json_bool(json, "success", success) || !success) {
        detail::json_string(json, "error", out.error, sizeof(out.error));
        return false;
    }

    char raw[MAX_URL_LEN]{};
    if (!detail::json_string(json, "url", raw, sizeof(raw)) || raw[0] == '\0') return false;
    detail::json_bool(json, "proxied", out.proxied);
    detail::json_bool(json, "live", out.live);
    // Optional display text: truncate safely, keep printable ASCII only,
    // consume escaped quotes and Unicode escapes without printing control data.
    const char* title = detail::value_after_key(json, "episodeTitle");
    if (title && *title == '"') {
        ++title;
        size_t n = 0;
        while (*title && *title != '"') {
            unsigned char c = static_cast<unsigned char>(*title++);
            if (c == '\\' && *title) {
                c = static_cast<unsigned char>(*title++);
                if (c == 'u') {
                    for (int i = 0; i < 4 && *title && *title != '"'; ++i) ++title;
                    c = ' ';
                } else if (c != '"' && c != '\\' && c != '/') c = ' ';
            }
            if (n + 1 < sizeof(out.episode_title)) {
                out.episode_title[n++] = c >= 32 && c <= 126 ? static_cast<char>(c) : ' ';
            }
        }
        out.episode_title[n] = '\0';
    }

    if (raw[0] != '/') {
        if (strlen(raw) + 1 > sizeof(out.url)) return false;
        strcpy(out.url, raw);
    } else {
        if (!backend || strlen(backend) + strlen(raw) + 1 > sizeof(out.url)) return false;
        strcpy(out.url, backend);
        strcat(out.url, raw);
    }
    out.success = true;
    return true;
}

inline bool join_backend_url(const char* backend, const char* path_or_url,
                             char* out, size_t cap)
{
    if (!path_or_url || !out || cap == 0 || path_or_url[0] == '\0') return false;
    if (path_or_url[0] != '/') {
        if (strlen(path_or_url) + 1 > cap) return false;
        strcpy(out, path_or_url);
        return true;
    }
    if (!backend || strlen(backend) + strlen(path_or_url) + 1 > cap) return false;
    strcpy(out, backend);
    strcat(out, path_or_url);
    return true;
}

}  // namespace net
