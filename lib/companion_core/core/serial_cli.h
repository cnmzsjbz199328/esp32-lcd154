#ifndef CORE_SERIAL_CLI_H
#define CORE_SERIAL_CLI_H

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "core/types.h"

namespace core {

enum class CliCmdType : uint8_t {
    NONE = 0,        // a complete line arrived that we could not interpret
    PING,
    GET_NET_STATUS,
    GET_RADIO_DIAG,
    TRIGGER_INTENT,
    SWITCH_APP,
    GET_AUDIO_STATUS,
    AUDIO_BEEP,
    SD_LIST,
    MP3_PLAY,
    MP3_STOP,
    MP3_STATUS,
    MIC_LEVEL,
    MIC_RECORD,
    SIM_VOICE,
    DIALOG_DUMP
};

struct CliCommand {
    CliCmdType type{CliCmdType::NONE};
    int32_t argInt{0};
    // Sized for a file path: "/MP3/<name>.mp3" with room for names FatFs will
    // actually hand back. Longer values truncate rather than overflow.
    char argStr[64]{};
};

/**
 * @brief Zero-allocation CLI command parser for Serial test automation.
 *
 * Reads lines from Serial (terminated by '\n' or '\r') and parses flat JSON
 * commands of the form {"cmd":"<name>","<arg>":<int>} into a CliCommand.
 *
 * Every complete non-empty line yields a command, including one we do not
 * recognise â€” that comes back as CliCmdType::NONE so the caller can answer with
 * an error. Staying silent would leave scripts/test_device_automation.py waiting
 * out its full timeout on every typo.
 */
class SerialCliParser {
public:
    // Process one character. Returns true and populates `out` when a full line
    // is ready. Overlong lines are truncated, never overflowed.
    bool feedChar(char ch, CliCommand& out) {
        if (ch == '\r' || ch == '\n') {
            if (m_bufPos == 0) return false;
            m_buf[m_bufPos] = '\0';
            m_bufPos = 0;
            return parseLine(m_buf, out);
        }

        if (m_bufPos < sizeof(m_buf) - 1) {
            m_buf[m_bufPos++] = ch;
        }
        return false;
    }

    // Always returns true for a non-empty line; `out.type` is NONE if the line
    // named no command we know.
    static bool parseLine(const char* line, CliCommand& out) {
        out = CliCommand{};
        if (line == nullptr || line[0] == '\0') return false;

        // Match the "cmd" value specifically. A bare strstr would fire on any
        // line that merely contains the word â€” an argument, a URL, a log echo.
        if (hasCmd(line, "ping"))         { out.type = CliCmdType::PING;             return true; }
        if (hasCmd(line, "net_status"))   { out.type = CliCmdType::GET_NET_STATUS;   return true; }
        if (hasCmd(line, "radio_diag"))   { out.type = CliCmdType::GET_RADIO_DIAG;   return true; }
        if (hasCmd(line, "audio_status")) { out.type = CliCmdType::GET_AUDIO_STATUS; return true; }

        if (hasCmd(line, "mp3_stop"))   { out.type = CliCmdType::MP3_STOP;   return true; }
        if (hasCmd(line, "mp3_status")) { out.type = CliCmdType::MP3_STATUS; return true; }

        // {"cmd":"mp3_play","path":"/MP3/test.mp3"}
        if (hasCmd(line, "mp3_play")) {
            out.type = CliCmdType::MP3_PLAY;
            readStrKey(line, "\"path\":", out.argStr, sizeof(out.argStr));
            return true;
        }

        // {"cmd":"sd_list","path":"/MP3"} â€” path is optional and defaults to root.
        if (hasCmd(line, "sd_list")) {
            out.type = CliCmdType::SD_LIST;
            if (!readStrKey(line, "\"path\":", out.argStr, sizeof(out.argStr))) {
                out.argStr[0] = '/';
                out.argStr[1] = '\0';
            }
            return true;
        }

        // {"cmd":"beep","freq":1000} â€” freq is optional.
        if (hasCmd(line, "beep")) {
            out.type = CliCmdType::AUDIO_BEEP;
            out.argInt = readIntKey(line, "\"freq\":", 1000);
            return true;
        }

        // {"cmd":"switch_app","id":4}
        if (hasCmd(line, "switch_app")) {
            out.type = CliCmdType::SWITCH_APP;
            out.argInt = readIntKey(line, "\"id\":", -1);
            return true;
        }

        if (hasCmd(line, "mic_level"))  { out.type = CliCmdType::MIC_LEVEL;  return true; }
        if (hasCmd(line, "dialog_dump")) { out.type = CliCmdType::DIALOG_DUMP; return true; }

        if (hasCmd(line, "mic_record")) {
            out.type = CliCmdType::MIC_RECORD;
            out.argInt = readIntKey(line, "\"ms\":", 3000);
            return true;
        }

        if (hasCmd(line, "sim_voice")) {
            out.type = CliCmdType::SIM_VOICE;
            readStrKey(line, "\"text\":", out.argStr, sizeof(out.argStr));
            return true;
        }

        // {"cmd":"intent","type":7}
        if (hasCmd(line, "intent")) {
            out.type = CliCmdType::TRIGGER_INTENT;
            out.argInt = readIntKey(line, "\"type\":", -1);
            return true;
        }

        return true; // recognised as a line, just not as a command
    }

private:
    // True when the line carries "cmd":"<name>" exactly, tolerating whitespace
    // around the colon but not accepting a longer name that starts the same way.
    static bool hasCmd(const char* line, const char* name) {
        const char* p = std::strstr(line, "\"cmd\"");
        if (p == nullptr) return false;
        p += 5;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p != ':') return false;
        ++p;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p != '"') return false;
        ++p;

        const size_t len = std::strlen(name);
        if (std::strncmp(p, name, len) != 0) return false;
        return p[len] == '"';
    }

    // Reads a quoted string value into `dst`, truncating to fit. Returns false
    // when the key is absent or its value is not a string, leaving dst untouched
    // so the caller can apply its own default.
    static bool readStrKey(const char* line, const char* key, char* dst, size_t cap) {
        const char* p = std::strstr(line, key);
        if (p == nullptr) return false;
        p += std::strlen(key);
        while (*p == ' ' || *p == '\t') ++p;
        if (*p != '"') return false;
        ++p;

        size_t i = 0;
        for (; i + 1 < cap && *p != '"' && *p != '\0'; ++i, ++p) dst[i] = *p;
        dst[i] = '\0';
        return i > 0;
    }

    static int32_t readIntKey(const char* line, const char* key, int32_t fallback) {
        const char* p = std::strstr(line, key);
        if (p == nullptr) return fallback;
        return (int32_t)std::atoi(p + std::strlen(key));
    }

    char m_buf[128]{};
    uint8_t m_bufPos{0};
};

} // namespace core

#endif // CORE_SERIAL_CLI_H
