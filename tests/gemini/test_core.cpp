/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c tests/app_gemini/test_core.cpp
 * for the tools of the ESP32-S3-Touch-LCD-1.54 (no timer, SD card or notes).
 */
// Host tests for lib/gemini_core. Run with: make -C tests/gemini test
#include "gemini/conversation.h"
#include "gemini/routing.h"
#include "gemini/live_messages.h"
#include "gemini/live_parser.h"
#include "gemini/provisioning.h"
#include "gemini/sample_ring.h"
#include "gemini/text_layout.h"
#include "gemini/tool_dispatcher.h"
#include "gemini/network_list.h"
#include "gemini/live_setup.h"
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>
#include <string>
#include <utility>
#include <vector>

using namespace gemini;

static int g_checks = 0;
#define CHECK(condition)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(condition)) {                                                    \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            std::exit(1);                                                      \
        }                                                                      \
    } while (0)

/* ------------------------------- Audio ring ------------------------------- */

static void testRing()
{
    int16_t storage[100];
    SampleRing ring;
    ring.attach(storage, 100);
    uint32_t epoch = ring.restart();
    std::vector<int16_t> in(70), out(70);
    for (int round = 0; round < 20; ++round) {  // crosses the wrap point many times
        for (std::size_t i = 0; i < in.size(); ++i) in[i] = static_cast<int16_t>(round * 7919 + i * 331 - 30000);
        CHECK(ring.write(epoch, in.data(), in.size()) == 70);
        CHECK(ring.read(epoch, out.data(), out.size()) == 70);
        CHECK(in == out);
    }
    CHECK(ring.write(epoch, in.data(), 70) == 70);
    CHECK(ring.write(epoch, in.data(), 70) == 30);  // full: reports what it took
    CHECK(ring.write(epoch, in.data(), 1) == 0);
    CHECK(ring.peak() == 100);

    const uint32_t next = ring.restart();
    CHECK(next != epoch && ring.size() == 0);
    CHECK(ring.write(epoch, in.data(), 1) == SampleRing::kStale);
    CHECK(ring.read(epoch, out.data(), 1) == SampleRing::kStale);
    CHECK(ring.size() == 0);
}

/* ------------------------------ Stream parser ----------------------------- */

struct Recorder : LiveListener {
    std::vector<int16_t> audio;
    std::string in, out, log;
    std::vector<ToolCall> calls;
    void onSetupComplete() override
    {
        log += "setup;";
    }
    void onAudio(const int16_t* samples, std::size_t count) override
    {
        if (log.size() < 6 || log.compare(log.size() - 6, 6, "audio;") != 0) log += "audio;";
        audio.insert(audio.end(), samples, samples + count);
    }
    void onInputText(const char* text, std::size_t length) override
    {
        in.append(text, length);
    }
    void onOutputText(const char* text, std::size_t length) override
    {
        out.append(text, length);
    }
    void onToolCall(const ToolCall& call) override
    {
        calls.push_back(call);
        log += "call;";
    }
    void onToolCancel(const char* id) override
    {
        log += std::string("cancel ") + id + ";";
    }
    void onInterrupted() override
    {
        log += "interrupted;";
    }
    void onTurnComplete(bool more) override
    {
        log += more ? "turn+;" : "turn;";
    }
    void onGoAway() override
    {
        log += "goaway;";
    }
};

static bool parse(const std::string& json, Recorder& recorder, std::size_t piece)
{
    LiveParser parser(recorder);
    for (std::size_t i = 0; i < json.size(); i += piece) {
        if (!parser.feed(json.data() + i, std::min(piece, json.size() - i))) return false;
    }
    return true;
}

/// Parses with several fragmentations and insists they all agree.
static Recorder parsed(const std::string& json)
{
    Recorder first;
    CHECK(parse(json, first, json.size()));
    for (std::size_t piece : {1u, 2u, 3u, 7u, 64u}) {
        Recorder other;
        CHECK(parse(json, other, piece));
        CHECK(other.audio == first.audio && other.in == first.in && other.out == first.out && other.log == first.log);
    }
    return first;
}

static std::string audioJson(const std::vector<int16_t>& samples, const char* padding)
{
    std::vector<char> buffer(samples.size() * 4 + 200);
    const std::size_t length = buildSpeech(buffer.data(), buffer.size(), samples.data(), samples.size());
    std::string text(buffer.data(), length);
    const std::size_t start = text.find("\"data\":\"") + 8;
    std::string data        = text.substr(start, text.rfind("\"}}}") - start);
    for (std::size_t at; *padding && (at = data.find('=')) != std::string::npos;) data.replace(at, 1, padding);
    return R"({"serverContent":{"modelTurn":{"parts":[{"inlineData":{"mimeType":"audio/pcm;rate=24000","data":")" +
           data + R"("}}]}}})";
}

static void testParserContent()
{
    CHECK(parsed("{\"setupComplete\": {}}\n").log == "setup;");

    std::mt19937 random(1);
    for (std::size_t count : {1u, 2u, 3u, 95u, 96u, 97u, 5000u, 60000u}) {
        std::vector<int16_t> samples(count);
        for (auto& sample : samples) sample = static_cast<int16_t>(random());
        CHECK(parsed(audioJson(samples, "")).audio == samples);
        CHECK(parsed(audioJson(samples, "\\u003d")).audio == samples);
    }

    Recorder text = parsed(
        "{\"serverContent\":{\"inputTranscription\":{\"text\":\"\\u8c03\\u6697\\u4e00\\u70b9\"},"
        "\"outputTranscription\":{\"text\":\"好的 \\\"60%\\\" \\ud83d\\ude00\\n\"}}}");
    CHECK(text.in == "调暗一点");
    CHECK(text.out == "好的 \"60%\" \xF0\x9F\x98\x80\n");
    CHECK(text.log.empty());

    // Flags wait for the end of the message, whatever the key order.
    CHECK(parsed(R"({"serverContent":{"turnComplete":true,"interactionStatus":"IDLE","modelTurn":{"parts":[)"
                 R"({"text":"x"},{"inlineData":{"data":"AAAA"}}]}},"usageMetadata":{"a":[1,-2.5e3,null,[]]}})")
              .log == "audio;turn;");
    CHECK(parsed(R"({"serverContent":{"interactionStatus":"IN_PROGRESS","turnComplete":true}})").log == "turn+;");
    CHECK(parsed(R"({"serverContent":{"turnComplete":false,"interrupted":true}} {"goAway":{"timeLeft":"5s"}})").log ==
          "interrupted;goaway;");
}

static void testParserTools()
{
    Recorder r = parsed(
        R"({"toolCall":{"functionCalls":[{"name":"set_brightness","args":{"percent":30},"id":"function-call-1"},)"
        R"({"id":"b","name":"adjust_brightness","args":{"direction":"down"}},{"id":"c","name":"get_brightness"},)"
        R"({"id":"d","name":"get_brightness","args":{}}]}})");
    CHECK(r.calls.size() == 4 && r.log == "call;call;call;call;");
    CHECK(!std::strcmp(r.calls[0].id, "function-call-1") && !std::strcmp(r.calls[0].name, "set_brightness"));
    CHECK(r.calls[0].arg_count == 1 && !std::strcmp(r.calls[0].args[0].key, "percent"));
    CHECK(r.calls[0].args[0].type == ToolArg::kNumber && r.calls[0].args[0].number == 30);
    CHECK(!std::strcmp(r.calls[1].textOf(r.calls[1].args[0]), "down"));
    for (const auto& call : r.calls) CHECK(!call.malformed);
    CHECK(r.calls[2].arg_count == 0 && r.calls[3].arg_count == 0);

    // Nested fields inside args must not be mistaken for the call's own.
    r = parsed(R"({"toolCall":{"functionCalls":[{"id":"a","name":"set_brightness",)"
               R"("args":{"percent":{"name":"x","id":"y"},"list":[1,{"percent":5}]}}]}})");
    CHECK(r.calls.size() == 1 && !std::strcmp(r.calls[0].id, "a") && r.calls[0].arg_count == 2);
    CHECK(r.calls[0].args[0].type == ToolArg::kComplex && r.calls[0].args[1].type == ToolArg::kComplex);

    const std::string longer(200, 'x');
    for (const std::string& call :
         {R"({"id":")" + longer + R"(","name":"n"})", R"({"id":"a","name":")" + longer + R"("})",
          std::string(R"({"id":"a"})"), std::string(R"({"id":"a","name":"n","args":[1]})"),
          std::string(R"({"id":"a","name":"n","args":"percent"})"),
          R"({"id":"a","name":"n","args":{"k":")" + longer + R"("}})",
          R"({"id":"a","name":"n","args":{")" + longer + R"(":1}})",
          std::string(R"({"id":"a","name":"n","args":{"a":1,"b":2,"c":3,"d":4}})")}) {
        r = parsed(R"({"toolCall":{"functionCalls":[)" + call + "]}}");
        CHECK(r.calls.size() == 1 && r.calls[0].malformed);
    }

    CHECK(parsed(R"({"toolCallCancellation":{"ids":["a","b"]}})").log == "cancel a;cancel b;");
    CHECK(parsed(R"({"toolCall.functionCalls":[{"id":"a","name":"n"}]})").log.empty());
}

static void testParserRejects()
{
    for (const char* bad : {"[]", "x", "{\"a\" 1}", "{\"a\":1,}", "{\"a\":tru}", "{\"a\":nan}", "{\"a\":0x1}", "{]",
                            "{\"a\":[1}", "{\"a\":\"\\x\"}", "{\"a\":\"\\u12g4\"}", "{,}", "}"}) {
        Recorder r;
        CHECK(!parse(bad, r, 1));
    }
    Recorder deep;
    std::string nested = "{\"a\":";
    nested += std::string(100, '[');
    CHECK(!parse(nested, deep, 1));

    // Random damage must never crash, hang or report success after a failure.
    const std::string good =
        R"({"toolCall":{"functionCalls":[{"id":"a","name":"set_brightness","args":{"percent":30}}]},)"
        R"("serverContent":{"modelTurn":{"parts":[{"inlineData":{"data":"AAECAwQF"}}]},"turnComplete":true}})";
    std::mt19937 random(7);
    for (int i = 0; i < 200000; ++i) {
        std::string damaged = good;
        for (int n = 1 + random() % 4; n > 0; --n) damaged[random() % damaged.size()] = static_cast<char>(random());
        Recorder r;
        LiveParser parser(r);
        const bool ok = parser.feed(damaged.data(), damaged.size());
        if (!ok) CHECK(!parser.feed("{}", 2));
        parser.reset();
        CHECK(parser.feed("{\"setupComplete\":{}}", 20) && r.log.size() >= 6);
    }
}

/* ---------------------------------- Tools --------------------------------- */

/// Simulated device. `percent` is the brightness.
struct MockDevice : DevicePort {
    int percent = 60, volume = 40;
    int writes   = 0;
    bool present = true, stuck = false;
    LocalTime time{2026, 12, 19, 21, 5, 6};
    bool has_clock = true, has_motion = true;
    int battery = 80, signal = -47;
    Motion motion{0, 0, 1, 0};
    Records records;
    bool card_free = true, card_done = false;
    std::vector<Job> jobs;
    JobResult card;

    int& slot(Setting setting)
    {
        return setting == Setting::Brightness ? percent : volume;
    }
    bool readSetting(Setting setting, int& value) override
    {
        value = slot(setting);
        return present;
    }
    bool writeSetting(Setting setting, int value) override
    {
        ++writes;
        if (!stuck) slot(setting) = value;
        return true;
    }
    bool readClock(LocalTime& out) override
    {
        out = time;
        return has_clock;
    }
    int batteryPercent() override
    {
        return battery;
    }
    int signalDbm() override
    {
        return signal;
    }
    bool readMotion(Motion& out) override
    {
        out = motion;
        return has_motion;
    }
    void readRecords(Records& out) override
    {
        out = records;
    }
    bool startJob(const Job& job) override
    {
        if (card_free) jobs.push_back(job);
        return card_free;
    }
    bool jobDone(JobResult& result) override
    {
        if (!card_done) return false;
        card_done = false;
        result    = card;
        return true;
    }
};

static ToolCall callFrom(const std::string& id, const std::string& name, const std::string& args)
{
    Recorder r;
    CHECK(
        parse(R"({"toolCall":{"functionCalls":[{"id":")" + id + R"(","name":")" + name + R"(","args":)" + args + "}]}}",
              r, 5));
    CHECK(r.calls.size() == 1);
    return r.calls[0];
}

struct Bench {
    MockDevice screen;
    ToolDispatcher tools{screen};
    int serial = 0;
    ToolResult last;
    Bench()
    {
        tools.newSession();
        tools.beginTurn();
    }
    std::string run(const std::string& name, const std::string& args)
    {
        tools.beginTurn();
        CHECK(tools.handle(callFrom("id" + std::to_string(++serial), name, args), last) ==
              ToolDispatcher::Outcome::Executed);
        last_name = name;
        return last.status;
    }
    std::string last_name;
    std::string notice() const
    {
        char text[80];
        describeTool(last_name.c_str(), last, text, sizeof(text));
        return text;
    }
};

static void testToolContract()
{
    Bench b;
    CHECK(b.run("get_status", "{}") == "ok" && b.last.number("brightness") == 60 && !b.last.changed);
    CHECK(b.screen.writes == 0);

    CHECK(b.run("set_setting", R"({"setting":"brightness","value":30})") == "ok" && b.last.changed);
    CHECK(b.last.number("before") == 60 && b.last.number("after") == 30 && b.screen.percent == 30 &&
          b.screen.writes == 1);
    CHECK(b.run("set_setting", R"({"setting":"brightness","value":30.0})") == "ok" && !b.last.changed &&
          b.screen.writes == 1);

    CHECK(b.run("adjust_setting", R"({"setting":"brightness","direction":"down"})") == "ok" &&
          b.last.number("after") == 20 && !b.last.reason);
    CHECK(b.run("adjust_setting", R"({"setting":"brightness","direction":"down"})") == "ok" &&
          b.last.number("after") == 10);
    const int writes = b.screen.writes;
    CHECK(b.run("adjust_setting", R"({"setting":"brightness","direction":"down"})") == "at_limit");
    CHECK(!b.last.changed && b.last.number("before") == 10 && b.last.number("after") == 10 &&
          b.last.number("min") == 10);
    CHECK(b.run("set_setting", R"({"setting":"brightness","value":0})") == "at_limit" && b.screen.percent == 10);
    CHECK(b.screen.writes == writes);

    b.screen.percent = 95;
    CHECK(b.run("adjust_setting", R"({"setting":"brightness","direction":"up"})") == "ok" &&
          b.last.number("after") == 100);
    CHECK(!std::strcmp(b.last.reason, "limited_to_maximum"));
    CHECK(b.run("adjust_setting", R"({"setting":"brightness","direction":"up"})") == "at_limit" &&
          b.screen.percent == 100);
    CHECK(b.run("set_setting", R"({"setting":"brightness","value":3})") == "ok" && b.last.number("after") == 10);
    CHECK(!std::strcmp(b.last.reason, "limited_to_minimum"));

    b.screen.percent = 4;  // dimmed below the floor by hand in Settings
    CHECK(b.run("adjust_setting", R"({"setting":"brightness","direction":"down"})") == "at_limit" &&
          b.screen.percent == 4);
    CHECK(b.run("adjust_setting", R"({"setting":"brightness","direction":"up"})") == "ok" && b.screen.percent == 14);
}

static void testToolRejects()
{
    Bench b;
    for (const char* value : {"", R"(,"value":"30")", R"(,"value":30.5)", R"(,"value":-1)", R"(,"value":101)",
                              R"(,"value":1e9)", R"(,"value":null)", R"(,"value":true)", R"(,"value":{"v":1})",
                              R"(,"level":30)", R"(,"value":30,"gpio":5)", R"(,"value":30,"value":40)"}) {
        CHECK(b.run("set_setting", std::string(R"({"setting":"brightness")") + value + "}") == "invalid_args");
        CHECK(b.last.number("before") == 60 && b.last.number("after") == 60 && !b.last.changed);
    }
    for (const char* args : {"[30]", "{}", R"({"value":30})", R"({"setting":"wifi","value":30})",
                             R"({"setting":3,"value":30})", R"({"setting":"Brightness","value":30})"}) {
        CHECK(b.run("set_setting", args) == "invalid_args");
    }
    for (const char* rest : {"", R"(,"direction":"left")", R"(,"direction":1)", R"(,"direction":"UP")",
                             R"(,"direction":"down","step":50)"}) {
        CHECK(b.run("adjust_setting", std::string(R"({"setting":"brightness")") + rest + "}") == "invalid_args");
    }
    for (const char* name : {"get_status", "get_orientation", "get_records"}) {
        CHECK(b.run(name, R"({"x":1})") == "invalid_args" && b.last.fieldCount() == 0);
    }
    for (const char* name : {"reboot", "gpio_write", "set_setting2", "SET_SETTING", "set_brightness", "delete_file"}) {
        CHECK(b.run(name, R"({"setting":"brightness","value":30})") == "unsupported" && b.last.fieldCount() == 0);
    }
    CHECK(b.screen.writes == 0 && b.screen.percent == 60);

    b.screen.present = false;
    CHECK(b.run("set_setting", R"({"setting":"brightness","value":30})") == "unsupported" && b.screen.writes == 0);
    b.screen.present = true;
    b.screen.stuck   = true;
    CHECK(b.run("set_setting", R"({"setting":"brightness","value":30})") == "driver_error");
    CHECK(b.last.number("after") == 60 && !b.last.changed);
}

static void testToolSettings()
{
    Bench b;
    CHECK(b.run("adjust_setting", R"({"setting":"volume","direction":"down"})") == "ok" && b.screen.volume == 30);
    CHECK(b.notice() == "音量 40% → 30%");
    CHECK(b.run("set_setting", R"({"setting":"volume","value":0})") == "ok" && b.screen.volume == 0);
    CHECK(b.run("adjust_setting", R"({"setting":"volume","direction":"down"})") == "at_limit");
    CHECK(b.notice() == "已经是最低音量");

    // Settings this board does not have are unknown, not silently ignored.
    for (const char* setting : {"quiet", "screen_timeout"}) {
        CHECK(b.run("set_setting", std::string(R"({"setting":")") + setting + R"(","value":1})") == "invalid_args");
        CHECK(!std::strcmp(b.last.reason, "unknown_setting"));
        CHECK(b.run("adjust_setting", std::string(R"({"setting":")") + setting + R"(","direction":"up"})") ==
              "invalid_args");
    }
    CHECK(b.run("set_setting", R"({"setting":"volume","value":100})") == "ok" && b.screen.volume == 100);
    CHECK(b.notice() == "音量 0% → 100%");
    CHECK(b.run("adjust_setting", R"({"setting":"volume","direction":"up"})") == "at_limit");
    CHECK(b.notice() == "已经是最高音量");

    // One change per setting and turn, but several settings may change.
    ToolResult result;
    b.screen.percent = 60;
    b.screen.volume  = 40;
    b.tools.beginTurn();
    auto adjust = [&](const char* id, const char* setting) {
        const std::string args = std::string(R"({"direction":"down","setting":")") + setting + "\"}";
        CHECK(b.tools.handle(callFrom(id, "adjust_setting", args), result) == ToolDispatcher::Outcome::Executed);
        return std::string(result.status);
    };
    CHECK(adjust("s1", "brightness") == "ok" && adjust("s2", "volume") == "ok");
    CHECK(adjust("s3", "brightness") == "rejected" && adjust("s4", "volume") == "rejected");
    CHECK(b.screen.percent == 50 && b.screen.volume == 30);
    b.tools.beginTurn();
    CHECK(adjust("s5", "brightness") == "ok" && b.screen.percent == 40);
}

static void testToolReading()
{
    Bench b;
    CHECK(b.run("get_status", "{}") == "ok");
    CHECK(std::string(b.last.text("date")) == "2026-12-19" && std::string(b.last.text("time")) == "21:05");
    CHECK(std::string(b.last.text("weekday")) == "星期六" && b.last.number("battery_percent") == 80);
    CHECK(b.last.number("wifi_signal_dbm") == -47 && b.last.number("volume") == 40);
    CHECK(b.last.number("brightness") == 60 && b.last.number("quiet") == ToolResult::kUnknown);
    b.screen.has_clock = false;
    b.screen.battery   = -1;
    b.screen.signal    = 0;
    CHECK(b.run("get_status", "{}") == "ok" && !b.last.text("time")[0]);
    CHECK(b.last.number("battery_percent") == ToolResult::kUnknown);
    CHECK(b.last.number("wifi_signal_dbm") == ToolResult::kUnknown);

    auto position = [&](Motion motion) {
        b.screen.motion = motion;
        CHECK(b.run("get_orientation", "{}") == "ok");
        return std::string(b.last.text("position"));
    };
    CHECK(position({0, 0, 1, 0}) == "屏幕朝上" && b.last.number("tilt_from_flat_degrees") == 0);
    CHECK(b.last.number("still") == 1);
    CHECK(position({0, 0, -1, 0}) == "屏幕朝下" && b.last.number("tilt_from_flat_degrees") == 180);
    CHECK(position({0, 1, 0, 0}) == "竖直立着" && b.last.number("tilt_from_flat_degrees") == 90);
    CHECK(position({0, -1, 0, 0}) == "上下颠倒" && position({1, 0, 0, 0}) == "左侧朝下");
    CHECK(position({-1, 0, 0, 0}) == "右侧朝下");
    position({0, 0.5f, 0.866f, 0});
    CHECK(b.last.number("tilt_from_flat_degrees") == 30);
    position({0, 0, 1, 40});
    CHECK(b.last.number("still") == 0);
    position({0, 0, 1.3f, 0});
    CHECK(b.last.number("still") == 0);
    CHECK(position({0, 0, 0, 0}) == "" && b.last.number("still") == 0);  // falling: nothing is up
    b.screen.has_motion = false;
    CHECK(b.run("get_orientation", "{}") == "unsupported");

    CHECK(b.run("get_records", "{}") == "ok" && b.last.number("racer_best_lap") == ToolResult::kUnknown);
    CHECK(b.last.number("melon_best_score") == ToolResult::kUnknown);
    CHECK(b.last.number("starship_best_score") == ToolResult::kUnknown);
    b.screen.records.racer_best_lap_ms = 65070;
    b.screen.records.melon_best        = 1200;
    b.screen.records.starship_best     = 4321;
    CHECK(b.run("get_records", "{}") == "ok" && std::string(b.last.text("racer_best_lap")) == "65.07 秒");
    CHECK(b.last.number("melon_best_score") == 1200 && b.last.number("starship_best_score") == 4321);
    CHECK(b.notice() == "已读取设备信息");
}

static void testToolApps()
{
    Bench b;
    Launch launch;
    CHECK(ToolDispatcher::kAppCount == 8);
    for (int i = 0; i < ToolDispatcher::kAppCount; ++i) {
        const std::string app = ToolDispatcher::kApps[i];
        CHECK(b.run("open_app", R"({"app":")" + app + "\"}") == "ok" && b.last.text("app") == app);
        CHECK(b.tools.takeLaunch(launch) && launch.app == app && !b.tools.takeLaunch(launch));
        CHECK(b.notice() == "打开 " + app);
        // What the model may ask for is what the dispatcher accepts.
        CHECK(std::strstr(kSetupTemplate, ("\"" + app + "\"").c_str()));
    }

    for (const char* args :
         {"{}", R"({"app":"Gemini"})", R"({"app":"Launcher"})", R"({"app":"settings"})", R"({"app":1})",
          R"({"app":"Music","path":"/x"})", R"({"app":"Stocks"})", R"({"app":"Piano"})", R"({"app":"XiaoZhi"})",
          R"({"app":"Radio","stock_symbol":"NVDA"})", R"({"app":"Racer","piano_tempo":75})"}) {
        CHECK(b.run("open_app", args) == "invalid_args" && !b.tools.takeLaunch(launch));
    }

    // Music may start with a search: cleaned, whole characters, at most 31 bytes.
    const std::string bytes31(31, 'a');
    std::string chars10;
    for (int i = 0; i < 10; ++i) chars10 += "晴";
    for (const auto& pair : std::initializer_list<std::pair<std::string, std::string>>{
             {R"({"app":"Music","query":"Shape of You"})", "Shape of You"},
             {R"({"app":"Music","query":"  周杰伦\t\n晴天  "})", "周杰伦 晴天"},
             {R"({"app":"Music","query":"a\u0001b\u001fc\u007fd"})", "a b c d"},
             {R"({"app":"Music","query":"\ud800x"})", "x"},  // the parser drops half a pair
             {R"({"app":"Music","query":")" + std::string(40, 'a') + "\"}", bytes31},
             {R"({"app":"Music","query":")" + chars10 + "晴晴\"}", chars10},  // 30 bytes, not 31
             {R"({"app":"Music","query":")" + std::string(30, 'b') + "晴\"}", std::string(30, 'b')},
             {R"({"app":"Music","query":")" + std::string(29, 'c') + " d\"}", std::string(29, 'c') + " d"},
             {R"({"app":"Music","query":")" + std::string(30, 'c') + " d\"}", std::string(30, 'c')},
             {R"({"app":"Music","query":""})", ""},
             {R"({"app":"Music","query":"   "})", ""},
             {R"({"app":"Radio","query":""})", ""},
         }) {
        CHECK(b.run("open_app", pair.first) == "ok");
        CHECK(b.tools.takeLaunch(launch) && std::string(launch.query) == pair.second);
        CHECK(std::strlen(launch.query) < Launch::kQuerySize);
        CHECK(b.last.text("query") == pair.second);
        CHECK(b.notice() == (pair.second.empty() ? "打开 " + std::string(launch.app)
                                                 : "打开 Music 搜索「" + pair.second + "」"));
    }
    for (const auto& pair : std::initializer_list<std::pair<std::string, const char*>>{
             {R"({"app":"Radio","query":"jazz"})", "query_only_for_music"},
             {R"({"app":"Racer","query":"x"})", "query_only_for_music"},
             {R"({"app":"Music","query":5})", "bad_query"},
             {R"({"app":"Music","query":null})", "bad_query"},
             {R"({"app":"Music","query":["a"]})", "bad_query"},
             {std::string(R"({"app":"Music","query":"a)") + "\xC3(" + R"("})", "bad_query"},  // not UTF-8
             {std::string(R"({"app":"Music","query":")") + std::string(40, 'a') + "\xFF" + R"("})", "bad_query"},
             {R"({"app":"Music","query":"a","play":true})", "unexpected_argument"},
         }) {
        const std::string status = b.run("open_app", pair.first);
        CHECK(status == "invalid_args" || std::string(b.last.reason) == "malformed_call");
        CHECK((status == "invalid_args" && std::string(b.last.reason) == pair.second) ||
              std::string(b.last.reason) == "malformed_call");
        CHECK(!b.tools.takeLaunch(launch));
    }
    // A launch without a query does not keep an earlier one.
    CHECK(b.run("open_app", R"({"app":"Music","query":"first"})") == "ok" && b.tools.takeLaunch(launch));
    CHECK(b.run("open_app", R"({"app":"Music"})") == "ok" && b.tools.takeLaunch(launch) && !launch.query[0]);

    // One per turn, and none is left over for the next turn.
    ToolResult result;
    b.tools.beginTurn();
    b.tools.handle(callFrom("o1", "open_app", R"({"app":"Radio"})"), result);
    b.tools.handle(callFrom("o2", "open_app", R"({"app":"Racer"})"), result);
    CHECK(std::string(result.status) == "rejected" && b.tools.takeLaunch(launch) && std::string(launch.app) == "Radio");
    b.tools.handle(callFrom("o1", "open_app", R"({"app":"Radio"})"), result);  // replayed
    CHECK(!b.tools.takeLaunch(launch));
}

static std::string written(const NetworkList& list, std::size_t size = 200)
{
    std::string out(size + 1, '#');
    list.write(&out[0], size);
    CHECK(out[size] == '#');
    return out.c_str();
}

static void testToolChoices()
{
    Bench b;
    Launch launch;
    // A call in the turn still open (Bench::run() starts a new one each time).
    auto sameTurn = [&b](const std::string& name, const std::string& args) {
        CHECK(b.tools.handle(callFrom("x" + std::to_string(++b.serial), name, args), b.last) ==
              ToolDispatcher::Outcome::Executed);
        b.last_name = name;
        return std::string(b.last.status);
    };
    const char* songs = R"({"app":"Music","options":"Espresso Sabrina Carpenter| APT  Rose\tBruno Mars |Yellow"})";

    // Offered: cleaned searches on screen, nothing opens, and the model may
    // not choose for the user in the same answer.
    CHECK(b.run("offer_choices", songs) == "ok" && b.last.number("count") == 3);
    CHECK(b.notice() == "列出 3 个选项，等你挑选" && !b.tools.takeLaunch(launch));
    const Choices* offer = b.tools.choices();
    CHECK(offer && offer->count == 3 && offer->id != 0);
    CHECK(std::string(offer->items[0].app) == "Music" && std::string(offer->items[0].query) == "Espresso Sabrina Carpenter");
    CHECK(std::string(offer->items[1].query) == "APT Rose Bruno Mars" && std::string(offer->items[2].query) == "Yellow");
    CHECK(sameTurn("choose", R"({"option":1})") == "rejected" && !std::strcmp(b.last.reason, "wait_for_user_choice"));
    CHECK(sameTurn("open_app", R"({"app":"Music","query":"Yellow"})") == "rejected" &&
          !std::strcmp(b.last.reason, "wait_for_user_choice"));
    CHECK(sameTurn("offer_choices", R"({"options":"Melon|Racer"})") == "rejected" &&
          !std::strcmp(b.last.reason, "one_offer_per_turn"));
    CHECK(b.tools.choices() == offer && !b.tools.takeLaunch(launch));

    // "The second one", next turn: it opens like open_app, and the list is gone.
    CHECK(b.run("choose", R"({"option":2})") == "ok" && b.last.number("option") == 2);
    CHECK(b.notice() == "打开 Music 搜索「APT Rose Bruno Mars」" && b.last.text("query") == std::string("APT Rose Bruno Mars"));
    CHECK(b.tools.takeLaunch(launch) && std::string(launch.app) == "Music" &&
          std::string(launch.query) == "APT Rose Bruno Mars");
    CHECK(!b.tools.choices() && b.run("choose", R"({"option":1})") == "rejected" &&
          !std::strcmp(b.last.reason, "no_choices"));

    // Apps instead of songs; a number past the end is refused, then a good one.
    CHECK(b.run("offer_choices", R"({"app":"","options":"Melon|Racer|Starship"})") == "ok");
    CHECK(std::string(b.tools.choices()->items[2].app) == "Starship" && !b.tools.choices()->items[2].query[0]);
    CHECK(b.run("choose", R"({"option":4})") == "invalid_args" && !std::strcmp(b.last.reason, "no_such_option"));
    CHECK(sameTurn("choose", R"({"option":3})") == "ok" && b.notice() == "打开 Starship");
    CHECK(b.tools.takeLaunch(launch) && std::string(launch.app) == "Starship" && !launch.query[0]);

    // Lifetime: shown until the next turn begins, choosable in it, gone after it.
    CHECK(b.run("offer_choices", R"({"options":"Melon|Racer"})") == "ok");
    b.tools.endTurn();
    b.tools.endTurn();  // standby or a new connection: no turn happened
    CHECK(b.tools.choices() != nullptr);
    b.tools.beginTurn();
    CHECK(!b.tools.choices());
    CHECK(sameTurn("get_status", "{}") == "ok");
    b.tools.endTurn();
    CHECK(b.run("choose", R"({"option":1})") == "rejected" && !std::strcmp(b.last.reason, "no_choices"));
    CHECK(b.run("offer_choices", R"({"options":"Melon|Racer"})") == "ok");
    CHECK(b.run("get_status", "{}") == "ok");  // the turn after, without endTurn()
    CHECK(b.run("choose", R"({"option":1})") == "rejected");  // and the one after that
    CHECK(b.run("offer_choices", R"({"options":"Melon|Racer"})") == "ok");
    b.tools.newSession();  // its model never saw them
    CHECK(!b.tools.choices());

    // Picked on screen: what opens, once; open_app in the next turn also ends it.
    CHECK(b.run("offer_choices", songs) == "ok");
    b.tools.endTurn();
    CHECK(!b.tools.pick(3, launch) && !b.tools.pick(-1, launch));
    CHECK(b.tools.pick(2, launch) && std::string(launch.query) == "Yellow" && !b.tools.choices());
    CHECK(!b.tools.pick(0, launch));
    CHECK(b.run("offer_choices", songs) == "ok" && b.run("open_app", R"({"app":"Radio"})") == "ok");
    CHECK(b.tools.takeLaunch(launch) && std::string(launch.app) == "Radio");
    CHECK(b.run("choose", R"({"option":1})") == "rejected" && !std::strcmp(b.last.reason, "no_choices"));
    CHECK(b.run("offer_choices", songs) == "ok");
    b.tools.dropChoices();
    CHECK(!b.tools.choices());

    // One app per turn still holds.
    CHECK(b.run("open_app", R"({"app":"Radio"})") == "ok");
    CHECK(sameTurn("offer_choices", R"({"options":"Melon|Racer"})") == "rejected" &&
          !std::strcmp(b.last.reason, "one_app_per_turn"));
    CHECK(b.tools.takeLaunch(launch) && !b.tools.choices());

    // Each option is cut like a Music search: whole characters, 31 bytes.
    CHECK(b.run("offer_choices", R"({"app":"Music","options":")" + std::string(40, 'a') + "|b\"}") == "ok");
    CHECK(std::string(b.tools.choices()->items[0].query) == std::string(31, 'a'));

    for (const auto& pair : std::initializer_list<std::pair<std::string, const char*>>{
             {R"({"options":"Melon"})", "need_2_to_4_options_separated_by_bar"},
             {R"({"options":"Melon, Racer, Starship"})", "unknown_app"},
             {R"({"app":"Music","options":"Espresso, APT"})", "need_2_to_4_options_separated_by_bar"},
             {R"({"options":"Melon|Racer|Starship|Science|Radio"})", "need_2_to_4_options_separated_by_bar"},
             {R"({"options":"Melon|Piano"})", "unknown_app"},
             {R"({"options":"Melon|melon"})", "unknown_app"},
             {R"({"options":"Melon| Melon "})", "duplicate_option"},
             {R"({"app":"Music","options":"a||b"})", "empty_option"},
             {R"({"app":"Music","options":"a| \t |b"})", "empty_option"},
             {R"({"app":"Racer","options":"a|b"})", "app_must_be_music"},
             {R"({"app":5,"options":"Melon|Racer"})", "app_must_be_music"},
             {R"({"options":5})", "missing_options"},
             {"{}", "missing_options"},
             {R"({"app":"Music","options":"a|b","play":true})", "unexpected_argument"},
             {R"({"app":"Music","options":")" + std::string(170, 'a') + "\"}", "options_too_long"},
         }) {
        CHECK(b.run("offer_choices", pair.first) == "invalid_args" && !std::strcmp(b.last.reason, pair.second));
        CHECK(!b.tools.choices());
    }
    CHECK(b.run("offer_choices", R"({"options":"Melon|Racer"})") == "ok");
    for (const char* args : {R"({"option":0})", R"({"option":5})", R"({"option":"2"})", R"({"option":1.5})", "{}"}) {
        CHECK(b.run("choose", args) == "invalid_args" && !std::strcmp(b.last.reason, "option_must_be_1_to_4"));
    }
}

static void testToolScan()
{
    NetworkList list;
    CHECK(list.count() == 0 && written(list).empty());
    list.add("Cafe", -70);
    list.add("", -20);  // hidden
    list.add("Home", -60);
    list.add("Far", -90);
    CHECK(list.count() == 3 && written(list) == "「Home」-60 dBm, 「Cafe」-70 dBm, 「Far」-90 dBm");
    list.add("Cafe", -80);  // the same network, farther away
    list.add("Far", -40);   // and nearer
    CHECK(list.count() == 3 && written(list) == "「Far」-40 dBm, 「Home」-60 dBm, 「Cafe」-70 dBm");
    const std::string all = written(list);
    for (std::size_t size = 1; size < all.size(); ++size) {  // only whole entries
        const std::string part = written(list, size);
        CHECK(part.size() < size && all.compare(0, part.size(), part) == 0);
        CHECK(part.empty() || part.compare(part.size() - 4, 4, " dBm") == 0);
    }
    list.add(std::string(32, 'x').c_str(), -10);
    CHECK(written(list).compare(0, 45, "「" + std::string(32, 'x') + "」-10 dBm") == 0);

    // Against a plain model, with more names than are kept.
    unsigned random = 1;
    auto next       = [&random] { return (random = random * 1103515245 + 12345) >> 16; };
    for (int round = 0; round < 200; ++round) {
        NetworkList found;
        std::vector<std::pair<int, std::string>> model;
        const unsigned names = 1 + next() % 60;
        for (int i = 0; i < 80; ++i) {
            const std::string name = "n" + std::to_string(next() % names);
            const int dbm          = -static_cast<int>(next() % 100 * 80 + i);  // never the same twice
            found.add(name.c_str(), dbm);
            const auto same = std::find_if(model.begin(), model.end(), [&](const auto& e) { return e.second == name; });
            if (same != model.end()) {
                same->first = std::max(same->first, dbm);
            } else {
                model.emplace_back(dbm, name);
            }
        }
        std::stable_sort(model.begin(), model.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        std::string expected;
        for (std::size_t i = 0; i < model.size() && i < NetworkList::kMax; ++i) {
            expected += (i ? ", 「" : "「") + model[i].second + "」" + std::to_string(model[i].first) + " dBm";
        }
        CHECK(found.count() == static_cast<int>(std::min<std::size_t>(model.size(), NetworkList::kMax)));
        CHECK(written(found, 4000) == expected);
    }

    using Outcome = ToolDispatcher::Outcome;
    Bench b;
    ToolResult result;
    ToolCall done;
    CHECK(b.tools.handle(callFrom("s1", "scan_wifi", "{}"), result) == Outcome::Started);
    CHECK(b.screen.jobs.size() == 1 && b.screen.jobs[0].kind == Job::Networks);
    CHECK(b.tools.handle(callFrom("s0", "scan_wifi", "{}"), result) == Outcome::Executed);
    CHECK(std::string(result.status) == "busy" && b.screen.jobs.size() == 1);
    b.screen.card.count = 3;
    std::strcpy(b.screen.card.text, all.c_str());
    b.screen.card_done = true;
    CHECK(b.tools.finishJob(done, result) && std::string(done.name) == "scan_wifi" && !result.changed);
    CHECK(result.number("count") == 3 && result.text("networks_strongest_first") == all);
    char notice[80];
    describeTool(done.name, result, notice, sizeof(notice));
    CHECK(std::string(notice) == "附近找到 3 个 WiFi");

    CHECK(b.tools.handle(callFrom("s2", "scan_wifi", "{}"), result) == Outcome::Started);
    b.screen.card        = JobResult();
    b.screen.card.status = JobResult::ScanFailed;
    b.screen.card_done   = true;
    CHECK(b.tools.finishJob(done, result) && std::string(result.status) == "driver_error");
    describeTool(done.name, result, notice, sizeof(notice));
    CHECK(std::string(notice) == "搜索 WiFi 失败");
    CHECK(b.run("scan_wifi", R"({"ssid":"Home"})") == "invalid_args" && b.screen.jobs.size() == 2);
}

/// Names and files may hold any bytes; one that is not UTF-8 would end the session.
static void testMessageText()
{
    const struct {
        const char *text, *sent;
    } cases[] = {{"家\t\"x\"\\", "家\\u0009\\\"x\\\"\\\\"},
                 {"\xC4\xE3\xBA\xC3", "????"},  // GBK
                 {"a\xE6\x98", "a??"},          // ends too early
                 {"\xF0\x9F\x98\x80\x7F", "\xF0\x9F\x98\x80\x7F"},
                 {"\xC0\x80 \xE0\x80\x80 \xED\xA0\x80 \xF4\x90\x80\x80 \xFF", "?? ??? ??? ???? ?"}};
    for (const auto& c : cases) {
        ToolResult result;
        result.setText("t", c.text);
        char message[512];
        const std::size_t length = buildToolResponse(message, sizeof(message), "i", "n", result);
        CHECK(length > 0 && std::strstr(message, ("\"t\":\"" + std::string(c.sent) + "\"").c_str()));
    }
}

static void testToolResult()
{
    ToolResult result;
    for (int i = 0; i < 2; ++i) {
        result.set("a", 1 + i);  // the second time replaces the first
        result.setFlag("b", true);
    }
    CHECK(result.fieldCount() == 2 && result.number("a") == 2 && result.number("missing") == ToolResult::kUnknown);
    result.setText("c", "你好");
    CHECK(std::string(result.text("c")) == "你好" && result.number("c") == ToolResult::kUnknown);

    // Too much text is cut between characters; too many fields are left out.
    std::string text;
    while (text.size() < 2 * ToolResult::kTextSize) text += "好";
    result.setText("d", text.c_str());
    const std::string kept = result.text("d");
    CHECK(kept.size() > ToolResult::kTextSize / 2 && kept.size() % 3 == 0 && text.compare(0, kept.size(), kept) == 0);
    static const char* kKeys[] = {"k0", "k1", "k2", "k3", "k4", "k5", "k6", "k7", "k8", "k9", "k10", "k11", "k12"};
    for (const char* key : kKeys) result.set(key, INT_MAX);
    CHECK(result.fieldCount() == ToolResult::kMaxFields && result.number("k12") == ToolResult::kUnknown);

    // The fullest result there can be still fits into one message.
    ToolResult full;
    full.status = "invalid_args";
    full.reason = "quiet_mode_so_it_will_only_show_on_screen";
    full.setText("piano_scores_oldest_first", std::string(400, '"').c_str());
    static const char* kLong[] = {"replaced_running_timer_0", "replaced_running_timer_1", "replaced_running_timer_2",
                                  "replaced_running_timer_3", "replaced_running_timer_4", "replaced_running_timer_5",
                                  "replaced_running_timer_6", "replaced_running_timer_7", "replaced_running_timer_8",
                                  "replaced_running_timer_9", "replaced_running_timer_a"};
    for (const char* key : kLong) full.set(key, INT_MAX);
    std::vector<char> buffer(kMessageBufferSize);
    Recorder sink;
    const std::size_t length = buildToolResponse(buffer.data(), buffer.size(), std::string(63, 'i').c_str(),
                                                 std::string(31, 'n').c_str(), full);
    CHECK(length > 0 && parse(std::string(buffer.data(), length), sink, 9));
}

static void testToolOnce()
{
    using Outcome = ToolDispatcher::Outcome;
    Bench b;
    ToolResult result;
    const ToolCall down = callFrom("dup", "adjust_setting", R"({"setting":"brightness","direction":"down"})");
    CHECK(b.tools.handle(down, result) == Outcome::Executed && b.screen.percent == 50);
    result = ToolResult();
    CHECK(b.tools.handle(down, result) == Outcome::Replayed && result.number("before") == 60 &&
          result.number("after") == 50);
    CHECK(b.screen.writes == 1);

    // A new id in the same turn cannot write again, but may still read.
    CHECK(b.tools.handle(callFrom("again", "adjust_setting", R"({"setting":"brightness","direction":"down"})"),
                         result) == Outcome::Executed);
    CHECK(!std::strcmp(result.status, "rejected") && !result.changed && result.number("after") == 50 &&
          b.screen.writes == 1);
    CHECK(b.tools.handle(callFrom("read", "get_status", "{}"), result) == Outcome::Executed &&
          result.number("brightness") == 50);

    // Still remembered in the next turn of the same session.
    b.tools.beginTurn();
    CHECK(b.tools.handle(down, result) == Outcome::Replayed && b.screen.writes == 1);

    // Cancelled before it arrived, cancelled afterwards, and after the turn ended.
    b.tools.cancel("early");
    CHECK(b.tools.handle(callFrom("early", "adjust_setting", R"({"setting":"brightness","direction":"down"})"),
                         result) == Outcome::Dropped);
    b.tools.cancel("dup");
    CHECK(b.tools.handle(down, result) == Outcome::Dropped);
    b.tools.endTurn();
    CHECK(b.tools.handle(callFrom("late", "adjust_setting", R"({"setting":"brightness","direction":"down"})"),
                         result) == Outcome::Dropped);
    b.tools.newSession();
    CHECK(b.tools.handle(callFrom("late", "adjust_setting", R"({"setting":"brightness","direction":"down"})"),
                         result) == Outcome::Dropped);
    CHECK(b.screen.writes == 1 && b.screen.percent == 50);

    ToolCall nameless;
    std::strcpy(nameless.name, "adjust_setting");
    b.tools.beginTurn();
    CHECK(b.tools.handle(nameless, result) == Outcome::Dropped);
}

/* -------------------------------- Messages -------------------------------- */

static void testMessages()
{
    std::vector<char> buffer(kMessageBufferSize);
    Recorder sink;  // the parser doubles as a JSON validity check
    // Every fragment size must give the same text, whatever it cuts through.
    const std::size_t setup = setupLength("gemini-live-1");
    for (std::size_t capacity : {std::size_t(1), std::size_t(7), std::size_t(500), kMessageBufferSize, setup + 1}) {
        std::string whole;
        while (const std::size_t part =
                   copySetup(buffer.data(), std::min(capacity, buffer.size()), "gemini-live-1", whole.size())) {
            whole.append(buffer.data(), part);
        }
        CHECK(whole.size() == setup && parse(whole, sink, 9));
        CHECK(whole.find("\"model\":\"models/gemini-live-1\"") != std::string::npos);
        CHECK(whole.find("%MODEL%") == std::string::npos);
    }
    CHECK(setupLength("bad\",\"x") == 0 && copySetup(buffer.data(), buffer.size(), "bad\",\"x", 0) == 0);
    std::printf("  setup message %u bytes in %u fragments\n", (unsigned)setup,
                (unsigned)((setup + kMessageBufferSize - 1) / kMessageBufferSize));

    std::vector<int16_t> chunk(kSpeechChunkSamples, 0x1234);
    const std::size_t speech = buildSpeech(buffer.data(), buffer.size(), chunk.data(), chunk.size());
    CHECK(speech > 0 && parse(std::string(buffer.data(), speech), sink, 9));
    CHECK(std::strstr(buffer.data(), "\"NBI0EjQS"));  // little-endian

    CHECK(buildText(buffer.data(), buffer.size(), "say \"hi\" \\ \n\x01 你好") > 0);
    CHECK(std::strstr(buffer.data(), R"("say \"hi\" \\ \u000a\u0001 你好")"));
    CHECK(parse(buffer.data(), sink, 4));

    ToolResult result;
    result.status = "at_limit";
    result.reason = "already_minimum";
    result.set("before", 10);
    result.set("after", 10);
    result.set("min", 10);
    result.set("max", ToolResult::kUnknown);
    CHECK(buildToolResponse(buffer.data(), buffer.size(), "id\"1", "adjust_setting", result) > 0);
    CHECK(std::strstr(buffer.data(),
                      R"("id":"id\"1","name":"adjust_setting","response":{"status":"at_limit","changed":false,)"
                      R"("before":10,"after":10,"min":10,"max":null,"reason":"already_minimum"})"));
    CHECK(parse(buffer.data(), sink, 4));
    CHECK(parse(kActivityStart, sink, 4) && parse(kActivityEnd, sink, 4));
}

static void testSetupTools()
{
    // Every declared tool is known to the dispatcher, and the number stays small:
    // the more there are, the more often the model picks a wrong one.
    Bench b;
    int declared = 0;
    for (const char* at = kSetupTemplate; (at = std::strstr(at, "{\"name\":\"")) != nullptr; ++declared) {
        at += 9;
        const std::string name(at, std::strcspn(at, "\""));
        CHECK(b.run(name, R"({"bad":1})") == "invalid_args");
    }
    CHECK(declared == 9);
    // Grounding is Google's own tool, run on its side: nothing to dispatch. It is
    // declared, and the prompt mentions it, only when the build turns it on.
#if GEMINI_GOOGLE_SEARCH
    CHECK(std::strstr(kSetupTemplate, "]},{\"googleSearch\":{}}],") != nullptr);
    CHECK(std::strstr(kSetupTemplate, "Google 搜索") != nullptr);
#else
    CHECK(std::strstr(kSetupTemplate, "googleSearch") == nullptr);
    CHECK(std::strstr(kSetupTemplate, "Google") == nullptr);
    CHECK(std::strstr(kSetupTemplate, "\n]}],\n\"realtimeInputConfig\"") != nullptr);
#endif
    // Tools of the Cardputer that this board does not have are not declared.
    for (const char* name : {"start_timer", "list_files", "save_note"}) {
        CHECK(!std::strstr(kSetupTemplate, (std::string("\"") + name + "\"").c_str()));
        CHECK(b.run(name, "{}") == "unsupported");
    }
}

static void testFailures()
{
    // Texts marked * were received from the real service while developing.
    CHECK(classifyClose(1007, "API key not valid. Please pass a valid API key.") == Failure::KeyRejected);  // *
    CHECK(classifyClose(1008, "Permission denied on the service.") == Failure::AccessDenied);               // *
    CHECK(classifyClose(1008, "Session closed due to client inactivity.") == Failure::SessionEnded);
    CHECK(classifyClose(1011, "You exceeded your current quota, please check your plan") == Failure::Quota);
    CHECK(classifyClose(1011, "RESOURCE_EXHAUSTED") == Failure::Quota);
    CHECK(classifyClose(1008, "models/x is not found for API version v1beta") == Failure::Model);
    CHECK(classifyClose(1007, "User location is not supported for the API use.") == Failure::AccessDenied);
    CHECK(classifyClose(1007, "Invalid JSON payload received.") == Failure::Protocol);
    CHECK(classifyClose(1011, "") == Failure::Server);
    CHECK(classifyClose(1000, "") == Failure::SessionEnded);
    CHECK(classifyHttpStatus(403) == Failure::AccessDenied && classifyHttpStatus(429) == Failure::Quota);
    CHECK(!isTransient(Failure::KeyRejected) && !isTransient(Failure::Quota) && isTransient(Failure::ConnectionLost));

    CHECK(isValidKey("FakeEXAMPLE-0123456789_abcdefghijklmnop") && isValidKey("AQ.Ab8EXAMPLE0123456789"));
    CHECK(!isValidKey("") && !isValidKey("short") && !isValidKey("AIzaEXAMPLE 0123456789 abcdef"));
    CHECK(!isValidKey("AIzaEXAMPLE0123456789\r\nX-Evil: 1"));
}

/* --------------------------------- Layout --------------------------------- */

static void testLayout()
{
    auto lines = [](const std::string& text, int width) {
        std::vector<std::string> out;
        wrapText(text.c_str(), width, GlyphWidths{6, 12},
                 [&](const char* line, std::size_t length) { out.emplace_back(line, length); });
        return out;
    };
    CHECK(lines("", 60).empty());
    CHECK((lines("你好世界啊", 36) == std::vector<std::string>{"你好世", "界啊"}));
    CHECK((lines("亮度 60%", 36) == std::vector<std::string>{"亮度 ", "60%"}));
    CHECK((lines("ab\ncd\n", 60) == std::vector<std::string>{"ab", "cd"}));
    CHECK((lines("hello big world", 60) == std::vector<std::string>{"hello big ", "world"}));
    CHECK((lines("abcdefghijklmn", 60) == std::vector<std::string>{"abcdefghij", "klmn"}));
    CHECK(lines("\xE4\xBD", 60).size() == 1);  // cut-off sequence is tolerated

    std::string text = "一二三四五";
    trimFrontUtf8(text, 8);
    CHECK(text == "四五");
    text = "ab";
    trimFrontUtf8(text, 8);
    CHECK(text == "ab");
}

/* ------------------------------ Conversation ------------------------------ */

struct FakeLink : LinkPort {
    std::string log;
    uint32_t session = 0;
    uint32_t play    = 0;
    std::deque<LiveEvent> events;
    std::deque<ToolRequest> tools;
    ToolResult last_result;
    std::vector<std::string> released;  // "*" for every call still open

    void connect(uint32_t id) override
    {
        session = id;
        log += "connect;";
        play = kDropAudio;
    }
    void disconnect() override
    {
        log += "disconnect;";
    }
    void beginSpeech(uint32_t) override
    {
        log += "begin;";
    }
    void endSpeech() override
    {
        log += "end;";
    }
    void sendText(const char* text) override
    {
        log += std::string("text:") + text + ";";
    }
    void sendToolResult(const ToolCall&, const ToolResult& result) override
    {
        last_result = result;
        log += std::string("result:") + result.status + ";";
    }
    void releaseTool(const char* id) override
    {
        released.push_back(id ? id : "*");
    }
    void playTo(uint32_t epoch) override
    {
        play = epoch;
    }
    bool nextEvent(LiveEvent& event) override
    {
        if (events.empty()) return false;
        event = events.front();
        events.pop_front();
        return true;
    }
    bool nextTool(ToolRequest& request) override
    {
        if (tools.empty()) return false;
        request = tools.front();
        tools.pop_front();
        return true;
    }

    LiveEvent& push(LiveEvent::Type type)
    {
        LiveEvent event;
        event.type    = type;
        event.session = session;
        events.push_back(event);
        return events.back();
    }
    void say(LiveEvent::Type type, const char* text)
    {
        LiveEvent& event = push(type);
        event.length     = static_cast<uint8_t>(std::strlen(text));
        std::memcpy(event.text, text, event.length);
    }
    void ask(const char* id, const char* name, const char* args)
    {
        ToolRequest request;
        request.session = session;
        request.call    = callFrom(id, name, args);
        tools.push_back(request);
        push(LiveEvent::ToolPending);
    }
    void dim(const char* id)
    {
        ask(id, "adjust_setting", R"({"setting":"brightness","direction":"down"})");
    }
};

struct FakeAudio : AudioPort {
    enum Mode { Off, Mic, Speaker } mode = Off;
    uint32_t samples                     = 0;
    uint32_t epoch                       = 0;
    bool overflow = false, broken = false, finishing = false, sounding = false, done = false;

    uint32_t startCapture() override
    {
        CHECK(mode == Off);
        if (broken) return 0;
        mode    = Mic;
        samples = 0;
        return ++epoch;
    }
    uint32_t captured() const override
    {
        return samples;
    }
    bool overflowed() const override
    {
        return overflow;
    }
    void stopCapture() override
    {
        mode = Off;
    }
    uint32_t startPlayback() override
    {
        CHECK(mode == Off);
        if (broken) return 0;
        mode      = Speaker;
        finishing = sounding = done = false;
        return ++epoch;
    }
    void finishPlayback() override
    {
        finishing = true;
    }
    bool playing() const override
    {
        return sounding;
    }
    bool finished() const override
    {
        return done;
    }
    void halt() override
    {
        mode     = Off;
        sounding = false;
    }
};

struct Chat {
    using Phase  = Conversation::Phase;
    using Notice = Conversation::Notice;
    MockDevice screen;
    FakeLink link;
    FakeAudio audio;
    ToolDispatcher tools{screen};
    Conversation talk{link, audio, tools};
    uint32_t now;

    explicit Chat(uint32_t start = 1000) : now(start)
    {
    }
    void step(uint32_t ms = 10)
    {
        now += ms;
        talk.update(now);
    }
    void ready()
    {
        link.push(LiveEvent::Ready);
        step();
        link.log.clear();
        link.released.clear();
    }
    void open()
    {
        talk.connect(now);
        CHECK(talk.phase() == Phase::Connecting);
        ready();
        CHECK(talk.phase() == Phase::Ready);
    }
    void speak(uint32_t ms = 1000)
    {
        talk.pressTalk(now);
        CHECK(talk.phase() == Phase::Recording && audio.mode == FakeAudio::Mic);
        step();
        audio.samples = ms * 16;
        step();
        talk.releaseTalk(now);
    }
    void hear()
    {
        link.push(LiveEvent::FirstAudio);
        step();
        CHECK(audio.mode == FakeAudio::Speaker && link.play == audio.epoch);
        audio.sounding = true;
        step();
        CHECK(talk.phase() == Phase::Playing);
    }
    void finish()
    {
        audio.done = true;
        step();
        CHECK(talk.phase() == Phase::Ready && audio.mode == FakeAudio::Off && link.play == LinkPort::kDropAudio);
    }
};

static void testConversationVoice()
{
    Chat chat;
    chat.open();
    chat.talk.pressTalk(chat.now);
    chat.step();
    CHECK(chat.link.log.empty());  // nothing is sent before it counts as speech
    chat.audio.samples = 16000;
    chat.step();
    CHECK(chat.link.log == "begin;");
    chat.talk.releaseTalk(chat.now);
    CHECK(chat.link.log == "begin;end;" && chat.audio.mode == FakeAudio::Off);
    CHECK(chat.talk.phase() == Chat::Phase::Waiting && chat.link.play == LinkPort::kHoldAudio);
    chat.link.say(LiveEvent::InputText, "\xE4\xBD\xA0\xE5");
    chat.link.say(LiveEvent::InputText, "\xA5\xBD");
    chat.hear();
    CHECK(chat.talk.question() == "你好");
    CHECK(chat.talk.firstAudioMs() >= 0 && chat.talk.firstSoundMs() >= chat.talk.firstAudioMs());
    chat.link.say(LiveEvent::OutputText, "你好！");
    chat.link.push(LiveEvent::TurnComplete);
    chat.step();
    CHECK(chat.audio.finishing && chat.talk.phase() == Chat::Phase::Playing);
    chat.finish();
    CHECK(chat.talk.turns() == 1 && chat.talk.answer() == "你好！");

    // Too short: not sent, session and last answer kept
    chat.link.log.clear();
    chat.speak(100);
    CHECK(chat.link.log.empty() && chat.talk.phase() == Chat::Phase::Ready);
    CHECK(chat.talk.notice() == Chat::Notice::TooShort && chat.talk.answer() == "你好！");

    // A word that ends before the next update still counts
    chat.talk.pressTalk(chat.now);
    chat.audio.samples = 5000;
    chat.talk.releaseTalk(chat.now);
    CHECK(chat.link.log == "begin;end;");

    // 15 s limit sends by itself; releasing the key later changes nothing
    Chat longer;
    longer.open();
    longer.talk.pressTalk(longer.now);
    longer.audio.samples = 8000;
    longer.step();
    longer.audio.samples = 240000;
    longer.step();
    CHECK(longer.link.log == "begin;end;" && longer.talk.notice() == Chat::Notice::MaxLength);
    longer.talk.releaseTalk(longer.now);
    CHECK(longer.link.log == "begin;end;" && longer.talk.phase() == Chat::Phase::Waiting);
}

static void testConversationTools()
{
    Chat chat;
    chat.screen.percent = 60;
    chat.open();
    chat.speak();
    chat.link.log.clear();
    chat.hear();  // speech before the tool call must not survive it
    chat.link.dim("a");
    chat.step();
    CHECK(chat.audio.mode == FakeAudio::Off && chat.link.play == LinkPort::kHoldAudio);
    CHECK(chat.screen.percent == 50 && chat.link.log == "result:ok;");
    CHECK(chat.talk.notice() == Chat::Notice::Tool && chat.talk.toolResult().number("after") == 50);
    chat.link.push(LiveEvent::TurnComplete);  // the part before the call ends first
    chat.step();
    CHECK(chat.talk.phase() == Chat::Phase::Waiting);
    chat.hear();
    chat.link.dim("b");  // second change in one turn is refused, notice keeps the first
    chat.step();
    CHECK(chat.screen.percent == 50 && chat.talk.toolResult().number("after") == 50 && chat.talk.toolResult().changed);
    chat.hear();
    chat.link.push(LiveEvent::TurnComplete);
    chat.step();
    chat.finish();

    // No words after the result: the turn still ends
    CHECK(chat.talk.sendText("darker", chat.now));
    chat.link.dim("c");
    chat.link.push(LiveEvent::TurnComplete);
    chat.step();
    CHECK(chat.screen.percent == 40 && chat.talk.phase() == Chat::Phase::Waiting);
    chat.step(Conversation::kToolGraceMs + 100);
    CHECK(chat.talk.phase() == Chat::Phase::Ready);

    // Cancelled turn: its call arrives late and must not write
    CHECK(chat.talk.sendText("darker", chat.now));
    chat.link.dim("d");
    CHECK(chat.talk.cancel(chat.now));
    CHECK(chat.talk.phase() == Chat::Phase::Failed);
    CHECK(chat.link.tools.empty());  // three left behind would block the real queue
    chat.step();
    CHECK(chat.screen.percent == 40);
    chat.talk.connect(chat.now);
    chat.ready();
    CHECK(chat.talk.sendText("darker", chat.now));
    chat.link.dim("e");
    chat.link.tools.push_front(ToolRequest());  // from the old session, just too late to be drained
    chat.step();
    CHECK(chat.screen.percent == 30);
}

static void testConversationToolRelease()
{
    // A call that will never be answered must release the link's barrier,
    // or every later reply in the session is dropped as "before the result".
    using Strings = std::vector<std::string>;

    // Outside a turn, while the last reply still plays: drained, released and
    // not run; the reply keeps playing; the next turn runs only its own call.
    Chat late;
    late.open();
    CHECK(late.talk.sendText("hello", late.now));
    late.hear();
    late.link.push(LiveEvent::TurnComplete);
    late.step();
    CHECK(late.audio.finishing && late.talk.phase() == Chat::Phase::Playing);
    CHECK((late.link.released == Strings{"*"}));  // the end of every turn
    late.link.released.clear();
    late.link.dim("late");
    late.step();
    CHECK(late.link.tools.empty() && late.screen.percent == 60);
    CHECK((late.link.released == Strings{"late"}) && late.link.log.find("result:") == std::string::npos);
    CHECK(late.audio.mode == FakeAudio::Speaker && late.link.play == late.audio.epoch);
    late.finish();
    late.link.released.clear();
    CHECK(late.talk.sendText("darker", late.now));
    late.link.dim("own");
    late.step();
    CHECK(late.screen.percent == 50 && late.link.log.find("result:ok;") != std::string::npos);
    CHECK(late.link.released.empty());

    // Cancelled, then sent once more: refused and released, the reply goes on.
    Chat again;
    again.open();
    CHECK(again.talk.sendText("hi", again.now));
    again.hear();
    ToolRequest cancel;
    cancel.session = again.link.session;
    cancel.cancel  = true;
    std::strcpy(cancel.call.id, "x");
    again.link.tools.push_back(cancel);
    again.link.push(LiveEvent::ToolPending);
    again.link.dim("x");
    again.step();
    CHECK(again.screen.percent == 60 && again.link.log.find("result:") == std::string::npos);
    CHECK((again.link.released == Strings{"x"}));
    CHECK(again.audio.mode == FakeAudio::Speaker && again.link.play == again.audio.epoch);
    CHECK(again.talk.phase() == Chat::Phase::Playing);
    CHECK(again.talk.cancel(again.now));  // a dropped turn releases the rest
    CHECK((again.link.released == Strings{"x", "*"}));

    // Repeated while its job runs: the job answers both, so nothing is released.
    // The grace then runs out first: the job is given up, and released.
    Chat scan;
    scan.open();
    CHECK(scan.talk.sendText("scan", scan.now));
    scan.link.ask("s", "scan_wifi", "{}");
    scan.step();
    CHECK(scan.screen.jobs.size() == 1 && scan.talk.notice() == Chat::Notice::Working);
    scan.link.ask("s", "scan_wifi", "{}");
    scan.step();
    CHECK(scan.screen.jobs.size() == 1 && scan.link.released.empty());
    scan.link.push(LiveEvent::TurnComplete);  // the part before the call
    scan.step();
    CHECK(scan.talk.phase() == Chat::Phase::Waiting && scan.link.released.empty());
    scan.step(Conversation::kToolGraceMs + 100);
    CHECK(scan.talk.phase() == Chat::Phase::Ready && (scan.link.released == Strings{"*"}));
    scan.screen.card_done = true;
    scan.step();
    CHECK(scan.link.log.find("result:") == std::string::npos);
}

static void testConversationChoices()
{
    // The model offers first and speaks after; the list stays when the answer is over.
    auto offer = [](Chat& chat) {
        CHECK(chat.talk.sendText("最近流行的英文歌，放一首", chat.now));
        chat.link.ask("offer", "offer_choices",
                      R"({"app":"Music","options":"Espresso Sabrina Carpenter|APT Rose Bruno Mars|Yellow Coldplay"})");
        chat.step();
        CHECK(chat.link.last_result.number("count") == 3 && chat.talk.choices() && chat.talk.choices()->count == 3);
        CHECK(!chat.talk.launch() && std::string(chat.talk.toolNotice()) == "列出 3 个选项，等你挑选");
        chat.hear();
        chat.link.push(LiveEvent::TurnComplete);
        chat.step();
        chat.finish();
        CHECK(chat.talk.choices() && !chat.talk.launch());
    };

    // Picked on screen: opens a moment later, without asking the model anything.
    Chat tap;
    tap.open();
    offer(tap);
    tap.link.log.clear();
    CHECK(!tap.talk.pick(3, tap.now) && tap.talk.pick(1, tap.now));
    CHECK(!tap.talk.choices() && std::string(tap.talk.launch()->query) == "APT Rose Bruno Mars");
    CHECK(!tap.talk.launchDue(tap.now));
    tap.step(Conversation::kLaunchAfterReplyMs + 10);
    CHECK(tap.talk.launchDue(tap.now) && tap.link.log.empty());

    // Picked by voice in the next turn: not shown while it runs, opens after it.
    Chat voice;
    voice.open();
    offer(voice);
    CHECK(voice.talk.sendText("第二首", voice.now) && !voice.talk.choices());
    voice.link.ask("choose", "choose", R"({"option":2})");
    voice.step();
    CHECK(voice.talk.launch() && std::string(voice.talk.launch()->query) == "APT Rose Bruno Mars");
    CHECK(std::string(voice.talk.toolNotice()) == "打开 Music 搜索「APT Rose Bruno Mars」");
    voice.hear();
    voice.link.push(LiveEvent::TurnComplete);
    voice.step();
    voice.finish();
    voice.step(Conversation::kLaunchDelayMs);
    CHECK(voice.talk.launchDue(voice.now));

    // Something else next: the list is gone once that turn ends.
    Chat other;
    other.open();
    offer(other);
    CHECK(other.talk.sendText("现在几点", other.now));
    other.link.ask("status", "get_status", "{}");
    other.step();
    other.hear();
    other.link.push(LiveEvent::TurnComplete);
    other.step();
    other.finish();
    CHECK(!other.talk.choices() && !other.talk.pick(0, other.now) && !other.talk.launch());

    // None of them.
    Chat none;
    none.open();
    offer(none);
    CHECK(none.talk.dismissChoices() && !none.talk.choices() && !none.talk.dismissChoices());

    // Picked while "pick one" still plays: opens after the reply, not over it.
    Chat early;
    early.open();
    CHECK(early.talk.sendText("推荐个游戏", early.now));
    early.link.ask("offer", "offer_choices", R"({"options":"Melon|Racer|Starship"})");
    early.step();
    early.hear();
    CHECK(early.talk.pick(2, early.now) && std::string(early.talk.launch()->app) == "Starship");
    early.step(Conversation::kLaunchDelayMs);
    CHECK(!early.talk.launchDue(early.now));
    early.link.push(LiveEvent::TurnComplete);
    early.step();
    early.finish();
    early.step(Conversation::kLaunchAfterReplyMs + 10);
    CHECK(early.talk.launchDue(early.now));

    // Left alone into standby: still there, and picking needs no connection.
    Chat idle;
    idle.open();
    offer(idle);
    idle.step(Conversation::kIdleTimeoutMs + 10);
    CHECK(idle.talk.phase() == Chat::Phase::Standby && idle.talk.choices());
    CHECK(idle.talk.pick(0, idle.now));
    idle.step(Conversation::kLaunchAfterReplyMs + 10);
    CHECK(idle.talk.launchDue(idle.now) && std::string(idle.talk.launch()->query) == "Espresso Sabrina Carpenter");
}

static void testConversationSettings()
{
    // "Darker and quieter": both changes are made, and both are shown.
    Chat chat;
    chat.open();
    CHECK(chat.talk.sendText("darker and quieter", chat.now));
    chat.link.dim("a");
    chat.link.ask("b", "adjust_setting", R"({"setting":"volume","direction":"down"})");
    chat.step();
    CHECK(chat.screen.percent == 50 && chat.screen.volume == 30);
    CHECK(std::string(chat.talk.toolNotice()) == "亮度 60% → 50%  音量 40% → 30%");
    chat.link.dim("c");  // refused: the notice keeps what was done
    chat.step();
    CHECK(std::string(chat.talk.toolNotice()) == "亮度 60% → 50%  音量 40% → 30%");
    chat.hear();
    chat.link.push(LiveEvent::TurnComplete);
    chat.step();
    chat.finish();
    // The next turn starts with a clean line.
    CHECK(chat.talk.sendText("quieter", chat.now));
    chat.link.ask("d", "adjust_setting", R"({"setting":"volume","direction":"down"})");
    chat.step();
    CHECK(std::string(chat.talk.toolNotice()) == "音量 30% → 20%");
}

static void testConversationLaunch()
{
    auto request = [](Chat& chat, const char* id) {
        CHECK(chat.talk.sendText("open it", chat.now));
        chat.link.ask(id, "open_app", R"({"app":"Music"})");
        chat.step();
        CHECK(chat.talk.launch() && std::string(chat.talk.launch()->app) == "Music");
        CHECK(!chat.talk.launchDue(chat.now));
    };
    auto complete = [](Chat& chat) {
        chat.hear();
        chat.link.push(LiveEvent::TurnComplete);
        chat.step();
    };

    // Opens after the last word, however long the answer is
    Chat chat;
    chat.open();
    request(chat, "a");
    complete(chat);
    chat.step(Conversation::kLaunchDelayMs + 5000);
    CHECK(chat.talk.phase() == Chat::Phase::Playing && !chat.talk.launchDue(chat.now));
    chat.finish();
    CHECK(!chat.talk.launchDue(chat.now));
    chat.step(Conversation::kLaunchAfterReplyMs + 10);
    CHECK(chat.talk.launchDue(chat.now));

    // A short or silent answer still leaves time for Esc
    Chat quick;
    quick.open();
    quick.talk.setMuted(true);
    request(quick, "a");
    quick.link.push(LiveEvent::FirstAudio);
    quick.link.push(LiveEvent::TurnComplete);
    quick.step();
    CHECK(quick.talk.phase() == Chat::Phase::Ready && !quick.talk.launchDue(quick.now));
    quick.step(Conversation::kLaunchDelayMs - 100);
    CHECK(!quick.talk.launchDue(quick.now));
    quick.step(100);
    CHECK(quick.talk.launchDue(quick.now));
    CHECK(quick.talk.cancel(quick.now));  // Esc once it is ready
    CHECK(!quick.talk.launch() && quick.talk.notice() == Chat::Notice::Cancelled);
    CHECK(quick.talk.phase() == Chat::Phase::Ready && !quick.talk.cancel(quick.now));

    // Esc during the answer, a new question, and leaving all drop it
    for (int way = 0; way < 4; ++way) {
        Chat other;
        other.open();
        request(other, "a");
        if (way == 0) {
            complete(other);
            CHECK(other.talk.cancel(other.now));
        } else if (way == 1) {
            CHECK(other.talk.cancel(other.now));
        } else if (way == 2) {
            complete(other);
            other.finish();
            other.talk.pressTalk(other.now);
        } else {
            complete(other);
            other.talk.standby();
        }
        other.step(10 * Conversation::kLaunchDelayMs);
        CHECK(!other.talk.launch() && !other.talk.launchDue(other.now));
    }

    // The connection may go once the answer is complete
    Chat gone;
    gone.open();
    request(gone, "a");
    complete(gone);
    gone.finish();
    gone.link.push(LiveEvent::Closed).failure = Failure::SessionEnded;
    gone.step();
    gone.step(Conversation::kLaunchDelayMs);
    CHECK(gone.talk.launchDue(gone.now));

    // A Music search travels with the launch, and is gone with it
    Chat song;
    song.open();
    CHECK(song.talk.sendText("play Yellow", song.now));
    song.link.ask("q", "open_app", R"({"app":"Music","query":"Yellow Coldplay"})");
    song.step();
    CHECK(song.talk.launch() && std::string(song.talk.launch()->query) == "Yellow Coldplay");
    CHECK(std::string(song.talk.toolNotice()) == "打开 Music 搜索「Yellow Coldplay」");
    CHECK(song.talk.cancel(song.now) && !song.talk.launch());
}

static void testConversationInterruptions()
{
    // Esc while recording, waiting and playing
    for (int stage = 0; stage < 3; ++stage) {
        Chat chat;
        chat.open();
        if (stage == 0) {
            chat.talk.pressTalk(chat.now);
            chat.audio.samples = 8000;
            chat.step();
        } else {
            chat.speak();
        }
        if (stage == 2) chat.hear();
        const uint32_t old = chat.link.session;
        CHECK(chat.talk.cancel(chat.now));
        CHECK(chat.audio.mode == FakeAudio::Off && chat.link.play == LinkPort::kDropAudio);
        CHECK(chat.talk.phase() == Chat::Phase::Failed && chat.link.session == old);
        LiveEvent late;
        late.type    = LiveEvent::FirstAudio;
        late.session = old;
        chat.link.events.push_back(late);
        late.type = LiveEvent::Closed;
        chat.link.events.push_back(late);
        chat.step();
        CHECK(chat.audio.mode == FakeAudio::Off && chat.talk.phase() == Chat::Phase::Failed);
        CHECK(!chat.talk.cancel(chat.now));
    }

    // Esc once the server is done keeps the session; so does Esc before speech
    Chat chat;
    chat.open();
    chat.speak();
    chat.hear();
    chat.link.push(LiveEvent::TurnComplete);
    chat.step();
    const uint32_t session = chat.link.session;
    CHECK(chat.talk.cancel(chat.now) && chat.talk.phase() == Chat::Phase::Ready && chat.link.session == session);
    chat.talk.pressTalk(chat.now);
    CHECK(chat.talk.cancel(chat.now) && chat.talk.phase() == Chat::Phase::Ready && chat.link.session == session);

    // Space while the reply plays: new recording, after reconnecting if needed
    chat.talk.releaseTalk(chat.now);
    chat.speak();
    chat.hear();
    chat.talk.pressTalk(chat.now);
    CHECK(chat.talk.phase() == Chat::Phase::Connecting);
    chat.ready();
    CHECK(chat.talk.phase() == Chat::Phase::Recording);

    // Microphone faster than the network: the whole turn is dropped visibly
    chat.audio.samples = 8000;
    chat.step();
    chat.audio.overflow = true;
    chat.step();
    CHECK(chat.talk.notice() == Chat::Notice::TooSlow && chat.talk.phase() == Chat::Phase::Failed);
    chat.audio.overflow = false;
    chat.talk.connect(chat.now);
    chat.ready();
    CHECK(chat.talk.phase() == Chat::Phase::Ready);

    // Silence from the server
    chat.talk.releaseTalk(chat.now);
    chat.speak();
    chat.step(Conversation::kReplyTimeoutMs - 100);
    CHECK(chat.talk.phase() == Chat::Phase::Waiting);
    chat.step(200);
    CHECK(chat.talk.notice() == Chat::Notice::TimedOut && chat.talk.phase() == Chat::Phase::Failed);

    // No microphone, no speaker
    chat.talk.connect(chat.now);
    chat.ready();
    chat.audio.broken = true;
    chat.talk.pressTalk(chat.now);
    CHECK(chat.talk.phase() == Chat::Phase::Ready && chat.talk.notice() == Chat::Notice::NoMicrophone);
    CHECK(chat.talk.sendText("hi", chat.now));
    chat.link.push(LiveEvent::FirstAudio);
    chat.link.say(LiveEvent::OutputText, "hello");
    chat.link.push(LiveEvent::TurnComplete);
    chat.step();
    CHECK(chat.talk.phase() == Chat::Phase::Ready && chat.talk.answer() == "hello");
    CHECK(chat.talk.notice() == Chat::Notice::NoSpeaker);
}

static void testConversationLink()
{
    // Starts close to the 32-bit millisecond wrap on purpose
    Chat chat(UINT32_MAX - 30000);
    chat.talk.pressTalk(chat.now);  // from standby: connects, then records if still held
    CHECK(chat.talk.phase() == Chat::Phase::Connecting && chat.audio.mode == FakeAudio::Off);
    chat.ready();
    CHECK(chat.talk.phase() == Chat::Phase::Recording);
    chat.talk.releaseTalk(chat.now);
    CHECK(chat.talk.phase() == Chat::Phase::Ready);

    chat.step(Conversation::kIdleTimeoutMs - 100);
    CHECK(chat.talk.phase() == Chat::Phase::Ready);
    chat.step(200);
    CHECK(chat.talk.phase() == Chat::Phase::Standby && chat.link.log == "disconnect;");
    CHECK(!chat.talk.sendText("hi", chat.now));

    // A lost turn stops. Advancing time never reconnects or resends text.
    chat.talk.connect(chat.now);
    chat.ready();
    CHECK(chat.talk.sendText("darker", chat.now));
    chat.link.push(LiveEvent::Closed).failure = Failure::ConnectionLost;
    chat.step();
    CHECK(chat.talk.notice() == Chat::Notice::TurnLost);
    CHECK(chat.talk.phase() == Chat::Phase::Failed);
    chat.link.log.clear();
    chat.step(120000);
    CHECK(chat.link.log.empty() && chat.talk.phase() == Chat::Phase::Failed);

    // A rejected key is never retried by itself
    chat.talk.pressTalk(chat.now);
    chat.talk.releaseTalk(chat.now);
    CHECK(chat.talk.phase() == Chat::Phase::Connecting);
    chat.link.push(LiveEvent::Closed).failure = Failure::KeyRejected;
    chat.step();
    CHECK(chat.talk.phase() == Chat::Phase::Failed && chat.talk.failure() == Failure::KeyRejected);

    // Closed while a complete reply still plays: finish it first
    chat.talk.connect(chat.now);
    chat.ready();
    chat.speak();
    chat.hear();
    chat.link.push(LiveEvent::TurnComplete);
    chat.link.push(LiveEvent::Closed).failure = Failure::SessionEnded;
    chat.step();
    CHECK(chat.talk.phase() == Chat::Phase::Playing && chat.audio.mode == FakeAudio::Speaker);
    chat.audio.done = true;
    chat.step();
    CHECK(chat.talk.phase() == Chat::Phase::Failed);

    // Connecting again in the middle of a reply ends that reply
    chat.talk.connect(chat.now);
    chat.ready();
    chat.speak();
    chat.hear();
    chat.talk.connect(chat.now);
    CHECK(chat.audio.mode == FakeAudio::Off && chat.link.play == LinkPort::kDropAudio);

    // Muted: text only
    chat.ready();
    chat.talk.setMuted(true);
    CHECK(chat.talk.sendText("hi", chat.now));
    chat.link.push(LiveEvent::FirstAudio);
    chat.step();
    CHECK(chat.audio.mode == FakeAudio::Off && chat.link.play == LinkPort::kDropAudio);
}

static void testProvisioning()
{
    using Result = ProvisionParser::Result;
    auto send    = [](ProvisionParser& parser, const std::string& line) {
        Result last = Result::None;
        for (char c : line) last = parser.feed(c);
        return last;
    };
    ProvisionParser parser;
    const std::string key = "Test_key-0123456789.abc";
    CHECK(send(parser, "noise\r\n") == Result::None);
    CHECK(send(parser, "GKEY:23:" + key + "\r\n") == Result::Key && key == parser.value());
    CHECK(send(parser, "GKEY2:23:" + key + "\n") == Result::BackupKey && key == parser.value());
    CHECK(send(parser, "GKEY3:23:" + key + "\n") == Result::BackupKey2 && key == parser.value());
    CHECK(send(parser, "GKEY3:24:" + key + "\n") == Result::Invalid && !*parser.value());
    CHECK(send(parser, "GKEY3:0:\n") == Result::Invalid);
    CHECK(send(parser, "GKEY2:24:" + key + "\n") == Result::Invalid && !*parser.value());
    CHECK(send(parser, "GKEY2:0:\n") == Result::Invalid);
    CHECK(send(parser, "GKEY2:23:Test key-0123456789.abc\n") == Result::Invalid);
    CHECK(send(parser, "GMODEL:13:gemini-live-1\n") == Result::Model);
    CHECK(std::string(parser.value()) == "gemini-live-1");
    CHECK(send(parser, "GKEY:24:" + key + "\n") == Result::Invalid && !*parser.value());
    CHECK(send(parser, "GKEY::" + key + "\n") == Result::Invalid);
    CHECK(send(parser, "GKEY:-1:\n") == Result::Invalid);
    CHECK(send(parser, "GKEY:23:Test key-0123456789.abc\n") == Result::Invalid);
    CHECK(send(parser, "GKEY:300:" + std::string(300, 'a') + "\n") == Result::Invalid);
    CHECK(send(parser, "GKEY:23:" + key + "\n") == Result::Key && key == parser.value());
}

static void testRouting()
{
    const char* keys[] = {"primary", "backup", "backup2"};
    RoutingOptions options;
    RouteCache cache;
    const char* four = modelName(Model::Four);
    RoutePlan fixed(cache, four, keys, options);
    CHECK(fixed.first(0, 0));
    CHECK(!fixed.failed(Failure::Quota, LimitKind::Unknown, false, 1, 0));
    CHECK(fixed.attempts() == 1);
    RoutePlan cooled(cache, four, keys, options);
    CHECK(!cooled.first(2, 0) && cooled.unavailable() == Failure::Quota);
    CHECK(cooled.attempts() == 0);  // shared/unknown project: no other-key probing
    CHECK(cooled.first(60001, 0));
    options.automatic         = true;
    options.allow_three_eight = true;
    RouteCache automatic;
    RoutePlan plan(automatic, four, keys, options);
    CHECK(plan.first(10, 0));
    CHECK(plan.failed(Failure::Quota, LimitKind::Minute, false, 20, 0));
    CHECK(modelKind(plan.route().model) == Model::ThreeEight && plan.route().key == 0);
    CHECK(!plan.failed(Failure::KeyRejected, LimitKind::Unknown, false, 30, 0));
    CHECK(plan.attempts() == 2);
    RouteCache rejected;
    RoutePlan auth(rejected, four, keys, options);
    CHECK(auth.first(0, 0));
    CHECK(auth.failed(Failure::KeyRejected, LimitKind::Unknown, false, 1, 0));
    CHECK(auth.route().key == 1);
    CHECK(!auth.failed(Failure::KeyRejected, LimitKind::Unknown, false, 2, 0));
    RoutePlan next(rejected, four, keys, options);
    CHECK(next.first(3, 0) && next.route().key == 2);
    for (Failure error : {Failure::NoInternet, Failure::ConnectionLost, Failure::Server, Failure::Model}) {
        RouteCache local;
        RoutePlan route(local, four, keys, options);
        CHECK(route.first(0, 0));
        CHECK(!route.failed(error, LimitKind::Unknown, false, 1, 0));
        CHECK(route.attempts() == 1);
    }
    RouteCache live;
    RoutePlan ready(live, four, keys, options);
    CHECK(ready.first(0, 0));
    CHECK(!ready.failed(Failure::Quota, LimitKind::Unknown, true, 1, 0));
    RoutePlan limited(live, four, keys, options);
    CHECK(limited.first(2, 0) && modelKind(limited.route().model) == Model::ThreeEight);
    RouteCache manual;
    RoutePlan liveone(manual, modelName(Model::LiveOne), keys, options);
    CHECK(liveone.first(0, 0));
    CHECK(!liveone.failed(Failure::Quota, LimitKind::Unknown, false, 1, 0));
    options.groups[1] = 1;
    CHECK(manual.cooling(0, Model::LiveOne, 2, 0));
    CHECK(!manual.cooling(1, Model::LiveOne, 2, 0));
    RouteCache wrap;
    wrap.limit(0, Model::Four, LimitKind::Unknown, UINT32_MAX - 100, 0);
    CHECK(wrap.cooling(0, Model::Four, 100, 0));
    CHECK(!wrap.cooling(0, Model::Four, 60000, 0));
    CHECK(limitKind("You exceeded your current quota") == LimitKind::Unknown);
    CHECK(limitKind("Requests_per_day") == LimitKind::Day);
    CHECK(limitKind("limit RPM") == LimitKind::Minute);
    CHECK(nextQuotaReset(0) == 0);
    // Pacific spring/fall transition days: midnight is before each clock change.
    CHECK(nextQuotaReset(1772956799ULL) == 1772956800ULL);  // 2026-03-08 07:59:59Z -> 08:00Z
    CHECK(nextQuotaReset(1772956800ULL) == 1773039600ULL);  // next day 07:00Z (23-hour day)
    CHECK(nextQuotaReset(1793516400ULL) == 1793606400ULL);  // Nov 1 07:00Z -> Nov 2 08:00Z (25h)
    wrap.limit(2, Model::Four, LimitKind::Day, 0, 1772956800ULL);
    CHECK(wrap.cooling(2, Model::Four, 999999, 1773039599ULL));
    CHECK(!wrap.cooling(2, Model::Four, 1000000, 1773039600ULL));
    CHECK(!wrap.tested38());
    wrap.completed(Model::Four);
    CHECK(!wrap.tested38());
    wrap.completed(Model::ThreeEight);
    CHECK(wrap.tested38());
}

int main()
{
    struct {
        const char* name;
        void (*run)();
    } tests[] = {{"routing", testRouting},
                 {"ring", testRing},
                 {"parser content", testParserContent},
                 {"parser tools", testParserTools},
                 {"parser rejects", testParserRejects},
                 {"tool contract", testToolContract},
                 {"tool rejects", testToolRejects},
                 {"tool settings", testToolSettings},
                 {"tool reading", testToolReading},
                 {"tool apps", testToolApps},
                 {"tool scan", testToolScan},
                 {"tool choices", testToolChoices},
                 {"message text", testMessageText},
                 {"tool result", testToolResult},
                 {"tool once", testToolOnce},
                 {"messages", testMessages},
                 {"setup tools", testSetupTools},
                 {"failures", testFailures},
                 {"layout", testLayout},
                 {"provisioning", testProvisioning},
                 {"chat voice", testConversationVoice},
                 {"chat tools", testConversationTools},
                 {"chat tool release", testConversationToolRelease},
                 {"chat choices", testConversationChoices},
                 {"chat settings", testConversationSettings},
                 {"chat launch", testConversationLaunch},
                 {"chat interruptions", testConversationInterruptions},
                 {"chat link", testConversationLink}};
    for (auto& test : tests) {
        std::printf("%s\n", test.name);
        test.run();
    }
    std::printf("OK, %d checks\n", g_checks);
}
