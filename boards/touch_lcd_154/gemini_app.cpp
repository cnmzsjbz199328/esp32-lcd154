// Gemini Agent on the ESP32-S3-Touch-LCD-1.54: the screen, the input and the
// life cycle around the shared core (lib/gemini_core).
//
// Adapted from cardputer-adv feat/gemini-agent@4cbdf7c app_gemini.cpp and
// screen.cpp (SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD,
// SPDX-License-Identifier: MIT): the same conversation, setup and closing
// rules, redrawn for a 240x240 touch screen with two buttons and a BLE
// controller instead of a keyboard.
//
// Input equivalence: the touch screen, BOOT/KEY and a BLE controller all end
// in the same actions below (activate the focused item, move the focus, talk,
// type, back). BOOT reaches this page as "next", KEY tap as "enter", KEY hold
// as "back" (interactive_test.cpp).
//
// Nothing here prints a key, a question or an answer: the log has numbers,
// state names and fixed words only. The serial port is read only while the
// settings page is open, for the provisioning lines of
// tools/gemini/provision_key.py; the normal image has no other console.
#include "gemini_app.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstring>
#include <new>
#include <string>

#include "display.h"
#include "bsp_aac.h"
#include "bsp_mp3.h"
#include "ecosystem_ble.h"
#include "gemini/chat_draft.h"
#include "gemini/conversation.h"
#include "gemini/gemini_config.h"
#include "gemini/live_link.h"
#include "gemini/provisioning.h"
#include "gemini/routing.h"
#include "gemini/text_layout.h"
#include "gemini/tool_dispatcher.h"
#include "gemini_audio.h"
#include "gemini_device.h"
#include "gemini_link_esp.h"
#include "gemini_settings.h"

namespace {

using namespace gemini;
using Phase  = Conversation::Phase;
using Notice = Conversation::Notice;

constexpr int kScreen = 240;

// Reply audio arrives at 24 kHz, the microphone at 16 kHz: 2.7 s and 4 s.
constexpr std::size_t kRingSamples = 65536;
constexpr uint32_t kLinkStack      = 12288;
constexpr int kLinkPriority        = 2;
constexpr uint32_t kRecordingFrame = 80;  // ms between redraws of the level bar

constexpr uint16_t kBg     = 0x0000;
constexpr uint16_t kText   = 0xFFFF;
constexpr uint16_t kDim    = 0x8C51;
constexpr uint16_t kUser   = 0x6DDF;
constexpr uint16_t kGood   = 0x47E8;
constexpr uint16_t kHot    = 0xFB20;
constexpr uint16_t kBad    = 0xF9E7;
constexpr uint16_t kPanel  = 0x18E3;
constexpr uint16_t kFocus  = 0xFEA0;
constexpr uint16_t kAccent = 0x4C1F;

// Chat layout
constexpr int kHeaderH       = 24;
constexpr int kTranscriptTop = 27;
constexpr int kLineH         = 16;
constexpr int kTranscriptLines = 9;  // 27..171
constexpr int kNoticeY       = 176;
constexpr int kButtonsY      = 198;
constexpr int kButtonH       = 40;
constexpr int kTextLeft      = 6;
constexpr int kTextWidth     = 228;
// Options offered by the model take the transcript's place: the question on
// its first line, then one row per option. chat_focus 0..2 are the buttons,
// kFocusChoice + i option i.
constexpr int kChoiceTop   = kTranscriptTop + kLineH;
constexpr int kChoiceH     = 32;
constexpr int kFocusChoice = 3;
static_assert(kChoiceTop + Choices::kMax * kChoiceH <= kTranscriptTop + kTranscriptLines * kLineH,
              "every option fits where the transcript was");

// Keyboard layout
constexpr int kKeyTop   = 60;
constexpr int kKeyW     = 24;
constexpr int kKeyH     = 32;
constexpr int kKeyRows  = 4;
constexpr int kKeyCols  = 10;
constexpr int kBottomY  = 192;
constexpr int kBottomKeys = 4;  // shift, space, backspace, send
constexpr int kKeyCount = kKeyRows * kKeyCols + kBottomKeys;
const char* const kKeyRowsText[kKeyRows] = {"1234567890", "qwertyuiop", "asdfghjkl?", "zxcvbnm,.!"};
constexpr int kKeyShift = kKeyRows * kKeyCols;
constexpr int kKeySpace = kKeyShift + 1;
constexpr int kKeyBack  = kKeyShift + 2;
constexpr int kKeySend  = kKeyShift + 3;
struct Span {
    int x;
    int w;
};
constexpr Span kBottomSpans[kBottomKeys] = {{0, 48}, {48, 96}, {144, 48}, {192, 48}};

// Settings layout
constexpr int kRowTop = 26;
constexpr int kRowH   = 18;
enum SetupRow : int {
    RowModel,
    RowAutomatic,
    RowAllow38,
    RowGroup1,
    RowGroup2,
    RowGroup3,
    RowSave,
    RowClear,
    RowBack,
    RowCount,
};

enum class View : uint8_t { Chat, Keyboard, Settings, ConfirmClear };
enum class Holder : uint8_t { None, Touch, Toggle, Remote };
enum class Pending : uint8_t { None, SaveReceived, SaveRouting, Clear };
enum class Note : uint8_t {
    None,
    NeedKey,
    Saved,
    ModelSaved,
    Cleared,
    Invalid,
    StorageFailed,
    TrialRequired,
    FixedModel,
    NoKeys,
    Unsaved,
    Saving,
};
enum class Target : uint8_t { None, Back, Close, Transcript, Button, Key, Row, Choice };

/// ConfigStore over the board's "ecp_gemini" NVS namespace.
class NvsStore : public ConfigStore {
public:
    bool getString(const char* entry, char* out, std::size_t size) override
    {
        return ecp::settings::get_gemini_string(entry, out, size);
    }
    bool setString(const char* entry, const char* value) override
    {
        return ecp::settings::set_gemini_string(entry, value);
    }
    bool getBlob(const char* entry, uint8_t* out, std::size_t& size) override
    {
        return ecp::settings::get_gemini_blob(entry, out, size);
    }
    bool setBlob(const char* entry, const uint8_t* data, std::size_t size) override
    {
        return ecp::settings::set_gemini_blob(entry, data, size);
    }
    bool eraseAll() override
    {
        return ecp::settings::clear_gemini();
    }
};

void logMemory(const char* when)
{
    Serial.printf("[gemini] memory %s: internal %u free, %u largest; psram %u free\n", when,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

template <typename T>
T* takePsram(std::size_t count)
{
    return static_cast<T*>(heap_caps_calloc(count, sizeof(T), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
}

/// An app as an option shows its launcher name and what it is.
const char* appLabel(const char* app)
{
    static constexpr struct {
        const char* app;
        const char* label;
    } kLabels[] = {
        {"Settings", "Settings 设置"},  {"Melon", "Melon 重力小球"},   {"Science", "Science 科学演示"},
        {"Reminder", "Reminder 提醒"},  {"Radio", "Radio 网络电台"},  {"Music", "Music 音乐"},
        {"Racer", "Racer 赛车"},        {"Starship", "Starship 星舰"},
    };
    for (const auto& known : kLabels) {
        if (std::strcmp(known.app, app) == 0) return known.label;
    }
    return app;
}

const char* stageText(Stage stage)
{
    switch (stage) {
        case Stage::Network:
            return "连接 WiFi";
        case Stage::Clock:
            return "校准时间";
        case Stage::Tls:
            return "安全连接";
        default:
            return "准备会话";
    }
}

const char* failureText(Failure failure)
{
    switch (failure) {
        case Failure::NoWifiConfig:
            return "还没有保存 WiFi，请先在设置里连接。";
        case Failure::WifiFailed:
            return "连不上 WiFi，请检查网络或密码。";
        case Failure::NoTime:
            return "无法校准时间，不能验证服务器证书。";
        case Failure::NoMemory:
            return "内存不足，请重启后直接打开 Gemini。";
        case Failure::NoInternet:
            return "WiFi 已连接，但连不上服务器。";
        case Failure::Certificate:
            return "服务器证书验证失败，已停止连接。";
        case Failure::KeyRejected:
            return "API Key 无效，请用电脑重新写入。";
        case Failure::AccessDenied:
            return "此 Key 没有使用权限，请检查项目设置。";
        case Failure::Quota:
            return "服务限额，稍后手动重试；也可在设置中换模型。";
        case Failure::Model:
            return "模型不可用，请检查模型名称。";
        case Failure::SessionEnded:
            return "会话已结束。";
        case Failure::ConnectionLost:
            return "连接已断开。";
        case Failure::Protocol:
            return "收到无法识别的服务器数据。";
        default:
            return "服务器暂时不可用。";
    }
}

const char* noticeText(Notice notice)
{
    switch (notice) {
        case Notice::TooShort:
            return "太短了，请按住「说话」再讲";
        case Notice::MaxLength:
            return "已到 15 秒，自动发送";
        case Notice::Cancelled:
            return "已取消";
        case Notice::TimedOut:
            return "等待超时，本次已取消";
        case Notice::TooSlow:
            return "网络太慢，录音作废，请重说";
        case Notice::TurnLost:
            return "连接中断，本次未完成";
        case Notice::NoMicrophone:
            return "麦克风不可用，可以用键盘输入";
        case Notice::NoSpeaker:
            return "扬声器不可用，仅显示文字";
        case Notice::Working:
            return "正在执行，请稍候…";
        default:
            return "";
    }
}

const char* noteText(Note note)
{
    switch (note) {
        case Note::NeedKey:
            return "需要 API Key：用电脑写入";
        case Note::Saved:
            return "Key 已保存";
        case Note::ModelSaved:
            return "已保存，下次连接生效";
        case Note::Cleared:
            return "Key 已全部清除";
        case Note::Invalid:
            return "格式不对，没有保存";
        case Note::StorageFailed:
            return "保存失败，请重试";
        case Note::TrialRequired:
            return "请先固定 3.8 完成一次对话";
        case Note::FixedModel:
            return "Live 1 只能固定使用";
        case Note::NoKeys:
            return "没有已保存的 Key";
        case Note::Unsaved:
            return "有修改未保存";
        case Note::Saving:
            return "正在保存…";
        default:
            return "";
    }
}

struct Line {
    const char* text;
    uint16_t length;
    uint16_t color;
};

struct Runtime {
    // Audio, device and network
    SampleRing ring;
    BoardAudio audio{ring};
    BoardDevice device;
    ToolDispatcher tools{device};
    BoardNetwork network;
    EspTlsIo io;
    LiveLink link{network, io, ring};
    Conversation talk{link, audio, tools};
    NvsStore store;
    Config config{store};

    int16_t* ring_storage = nullptr;
    uint8_t* send_buffer  = nullptr;
    uint8_t* receive_buffer = nullptr;
    int16_t* speech_buffer  = nullptr;

    LGFX_Sprite canvas{&lcd};
    GlyphWidths glyphs;
    bool screen_ok = false;

    View view    = View::Chat;
    bool dirty   = true;
    bool closing = false;
    bool exit_taken = false;
    Launch next;
    uint32_t drawn_revision = 0;
    unsigned drawn_route    = 0;
    uint32_t drawn_at       = 0;

    // Chat
    ChatDraft draft;
    bool draft_waiting = false;
    bool remote_text   = false;  // input.text pieces are being joined until "final"
    int chat_focus     = 1;  // keyboard, talk, settings, then the options
    int scroll         = 0;  // lines up from the newest
    Holder holder      = Holder::None;
    uint32_t shown_offer = 0;  // Choices::id last seen, to focus a new list

    // Keyboard
    int key_focus = kKeySend;
    bool shifted  = false;

    // Settings
    int setup_row = 0;
    char selected_model[64] = {};
    RoutingOptions selected_routing;
    Note note       = Note::None;
    Pending pending = Pending::None;
    ProvisionParser serial;
    ProvisionParser::Result received = ProvisionParser::Result::None;
    int confirm_focus = 0;  // 0 cancel, 1 clear

    // Touch
    bool touch_down      = false;
    Target touch_target  = Target::None;
    int touch_index      = -1;
    int touch_start_y    = 0;
    int touch_last_x     = 0;
    int touch_last_y     = 0;
    int scroll_at_start  = 0;
    bool touch_dragged   = false;

    // Diagnostics, numbers only
    uint32_t logged_turns     = 0;
    Failure logged_failure    = Failure::None;
    Notice logged_notice      = Notice::None;
    Phase logged_phase        = Phase::Standby;
    uint32_t answered_release = 0;
    int first_screen_ms       = -1;

    ~Runtime()
    {
        serial.wipe();
        if (screen_ok) canvas.deleteSprite();
        heap_caps_free(ring_storage);
        heap_caps_free(send_buffer);
        heap_caps_free(receive_buffer);
        heap_caps_free(speech_buffer);
    }

    bool start();
    void finish();
    void beginClosing();
    void step();

    // Input
    void key(const char* name, const char* event, const char* char_val);
    void chatKey(const char* name, const char* char_val, uint32_t now);
    void keyboardKey(const char* name, const char* char_val, uint32_t now);
    void setupKey(const char* name);
    void confirmKey(const char* name);
    void touch(bool down, int x, int y);
    Target hit(int x, int y, int& index) const;
    void activate(Target target, int index, uint32_t now);
    void text(const char* session, const char* value, bool final);
    void remoteLost();

    // Actions
    void pressTalk(Holder by, uint32_t now);
    void releaseTalk(Holder by, uint32_t now);
    void toggleTalk(Holder by, uint32_t now);
    void back(uint32_t now);
    /// The options on screen, or nullptr (none, or not in view).
    const Choices* shownChoices() const;
    void pickChoice(int index, uint32_t now);
    void typeChar(const char* utf8);
    void pressKey(int index, uint32_t now);
    void submitDraft(uint32_t now);
    void openKeyboard();
    void openSettings();
    void closeSettings();
    void changeRow(int row, int direction);
    bool settingsChanged() const;

    // Settings storage
    void readSerial();
    void applyPending();

    // Logs
    void logTurn();
    void logOutcome();

    // Drawing
    void draw();
    void drawChat();
    void drawHeader(const char* status, uint16_t status_color, const char* right);
    void drawTranscript();
    void drawChoices(const Choices& offer);
    void drawNotice();
    /// Bytes of `text` that fit in `width` pixels, whole characters only.
    std::size_t fitBytes(const char* text, int width) const;
    void drawButtons();
    void drawKeyboard();
    void drawSettings();
    void drawConfirm();
    void drawClosing();
    void drawBack();
    void drawButton(int x, int y, int w, int h, const char* label, uint16_t fill, uint16_t color, bool focused);
    void drawText(const char* text, std::size_t length, int x, int y, uint16_t color);
    void drawCentered(const char* text, int y, uint16_t color);
    int wrapLines(const char* text, uint16_t color, Line* lines, int count, int capacity) const;
};

Runtime* s_runtime = nullptr;

/* ---------------------------------- Start --------------------------------- */

bool Runtime::start()
{
    ring_storage   = takePsram<int16_t>(kRingSamples);
    send_buffer    = takePsram<uint8_t>(ws::kMaxHeader + kMessageBufferSize);
    receive_buffer = takePsram<uint8_t>(LiveLink::kReceiveBufferSize);
    speech_buffer  = takePsram<int16_t>(kSpeechChunkSamples);
    if (!ring_storage || !send_buffer || !receive_buffer || !speech_buffer) {
        Serial.println("[gemini] not enough PSRAM for the buffers");
        return false;
    }
    ring.attach(ring_storage, kRingSamples);

    canvas.setPsram(true);
    canvas.setColorDepth(16);
    screen_ok = canvas.createSprite(kScreen, kScreen) != nullptr;
    if (!screen_ok) {
        Serial.println("[gemini] not enough PSRAM for the screen");
        return false;
    }
    canvas.setFont(&fonts::efontCN_14);
    canvas.setTextDatum(textdatum_t::top_left);
    canvas.setTextWrap(false);
    glyphs.half = canvas.textWidth("M");
    glyphs.full = canvas.textWidth("中");
    if (glyphs.half <= 0 || glyphs.full <= 0) glyphs = GlyphWidths();
    Serial.printf("[gemini] glyphs %d/%d px\n", glyphs.half, glyphs.full);

    config.load();
    std::strcpy(selected_model, config.model);
    selected_routing = config.routing;

    if (!audio.start()) {
        Serial.println("[gemini] audio unavailable: text only");
    }
    talk.setMuted(!audio.started());

    LiveLink::Memory memory{send_buffer, receive_buffer, speech_buffer, kLinkStack, kLinkPriority};
    if (!link.start(memory, config.key, config.model, config.backup_key, config.backup_key2, &config.routing)) {
        Serial.println("[gemini] link task did not start");
        audio.stop();
        return false;
    }
    Serial.printf("[gemini] open: %d key(s), model %s, %s\n", config.keyCount(), modelLabel(config.model),
                  config.routing.automatic ? "automatic" : "fixed");
    return true;
}

void Runtime::beginClosing()
{
    if (closing) return;
    closing = true;
    serial.wipe();
    pending = Pending::None;
    holder  = Holder::None;
    talk.standby();
    link.shutdown();
    dirty = true;
    draw();
}

void Runtime::finish()
{
    link.join();
    audio.stop();
    device.abandonJobs();
}

/* ---------------------------------- Loop ---------------------------------- */

void Runtime::step()
{
    const uint32_t now = millis();
    if (closing) {
        if (dirty) draw();
        return;
    }

    talk.update(now);
    if (talk.launchDue(now)) {
        next = *talk.launch();
        Serial.printf("[gemini] opening %s\n", next.app);
        beginClosing();
        return;
    }

    // A new list takes the focus, so KEY picks its first option at once and
    // BOOT steps through them. Once it is gone the talk button has it again.
    const Choices* offer = talk.choices();
    if ((offer ? offer->id : 0) != shown_offer) {
        shown_offer = offer ? offer->id : 0;
        if (offer) {
            chat_focus = kFocusChoice;
            Serial.printf("[gemini] %d options offered\n", offer->count);
        }
        dirty = true;
    }
    if (chat_focus >= kFocusChoice && (!offer || chat_focus >= kFocusChoice + offer->count)) chat_focus = 1;

    const Phase phase = talk.phase();
    // A talk the board no longer holds (sent at 15 s, failed, interrupted, no
    // microphone) is let go. Held talk turns Ready into Recording within
    // update(), so Ready here means the talk was dropped.
    if (holder != Holder::None && phase != Phase::Connecting && phase != Phase::Recording) {
        holder = Holder::None;
        dirty  = true;
    }
    if (draft_waiting) {
        if (phase == Phase::Ready && talk.sendText(draft.text(), now)) {
            draft.clear();
            draft_waiting = false;
            scroll        = 0;
            dirty         = true;
        } else if (phase == Phase::Failed || phase == Phase::Standby) {
            draft_waiting = false;  // the text stays; sending it again is up to the user
            dirty         = true;
        }
    }

    if (talk.turns() != logged_turns) logTurn();
    logOutcome();

    if (view == View::Settings || view == View::ConfirmClear) {
        readSerial();
        applyPending();
    }

    if (talk.revision() != drawn_revision || link.routeRevision() != drawn_route) dirty = true;
    if (phase == Phase::Recording && now - drawn_at >= kRecordingFrame) dirty = true;
    if (dirty) draw();
}

/* ---------------------------------- Keys ---------------------------------- */

bool is(const char* a, const char* b)
{
    return std::strcmp(a, b) == 0;
}

void Runtime::key(const char* name, const char* event, const char* char_val)
{
    if (closing) return;
    const uint32_t now = millis();
    // Holding "space" on a BLE controller is the talk key.
    if (is(name, "space") && view == View::Chat) {
        if (is(event, "down")) {
            pressTalk(Holder::Remote, now);
        } else if (is(event, "up")) {
            releaseTalk(Holder::Remote, now);
        } else if (is(event, "press")) {
            toggleTalk(Holder::Toggle, now);
        }
        dirty = true;
        return;
    }
    const bool repeatable = is(name, "backspace") || is(name, "up") || is(name, "down") || is(name, "left") ||
                            is(name, "right") || is(name, "next");
    if (!(is(event, "press") || is(event, "down") || (is(event, "repeat") && repeatable))) return;

    talk.touch(now);
    dirty = true;
    switch (view) {
        case View::Chat:
            chatKey(name, char_val, now);
            break;
        case View::Keyboard:
            keyboardKey(name, char_val, now);
            break;
        case View::Settings:
            setupKey(name);
            break;
        case View::ConfirmClear:
            confirmKey(name);
            break;
    }
}

void Runtime::chatKey(const char* name, const char* char_val, uint32_t now)
{
    // Options on screen come first in the focus cycle, then the three buttons;
    // up and down move between the options instead of scrolling.
    const Choices* offer = shownChoices();
    const int options    = offer ? offer->count : 0;
    if (chat_focus >= kFocusChoice + options) chat_focus = 1;
    const int focusable = options + 3;
    const int position  = chat_focus >= kFocusChoice ? chat_focus - kFocusChoice : options + chat_focus;
    auto focusAt        = [&](int at) { chat_focus = at < options ? kFocusChoice + at : at - options; };
    if (is(name, "next") || is(name, "right")) {
        focusAt((position + 1) % focusable);
    } else if (is(name, "left")) {
        focusAt((position + focusable - 1) % focusable);
    } else if (is(name, "up")) {
        if (!options) {
            ++scroll;
        } else if (chat_focus > kFocusChoice) {
            --chat_focus;
        } else if (chat_focus < kFocusChoice) {
            chat_focus = kFocusChoice + options - 1;
        }
    } else if (is(name, "down")) {
        if (!options) {
            scroll = scroll > 0 ? scroll - 1 : 0;
        } else if (chat_focus >= kFocusChoice) {
            chat_focus = chat_focus + 1 < kFocusChoice + options ? chat_focus + 1 : 1;
        }
    } else if (is(name, "enter")) {
        if (chat_focus >= kFocusChoice) {
            activate(Target::Choice, chat_focus - kFocusChoice, now);
        } else {
            activate(Target::Button, chat_focus, now);
        }
    } else if (is(name, "back")) {
        back(now);
    } else if (is(name, "char")) {
        openKeyboard();
        keyboardKey(name, char_val, now);
    } else if (is(name, "backspace")) {
        if (!draft.empty()) {
            draft.backspace();
            draft_waiting = false;
        }
    }
}

void Runtime::keyboardKey(const char* name, const char* char_val, uint32_t now)
{
    if (is(name, "char") || is(name, "space")) {
        typeChar(is(name, "space") ? " " : char_val);
        key_focus = kKeySend;  // a controller that types sends with "enter"
    } else if (is(name, "backspace")) {
        draft.backspace();
        draft_waiting = false;
        remote_text   = false;
        key_focus     = kKeySend;
    } else if (is(name, "next")) {
        key_focus = (key_focus + 1) % kKeyCount;
    } else if (is(name, "left")) {
        key_focus = (key_focus + kKeyCount - 1) % kKeyCount;
    } else if (is(name, "right")) {
        key_focus = (key_focus + 1) % kKeyCount;
    } else if (is(name, "up")) {
        if (key_focus >= kKeyShift) {
            key_focus = (kKeyRows - 1) * kKeyCols + (key_focus - kKeyShift) * kKeyCols / kBottomKeys;
        } else if (key_focus >= kKeyCols) {
            key_focus -= kKeyCols;
        }
    } else if (is(name, "down")) {
        if (key_focus < kKeyShift - kKeyCols) {
            key_focus += kKeyCols;
        } else if (key_focus < kKeyShift) {
            key_focus = kKeyShift + (key_focus % kKeyCols) * kBottomKeys / kKeyCols;
        }
    } else if (is(name, "enter")) {
        pressKey(key_focus, now);
    } else if (is(name, "back")) {
        view = View::Chat;
        ecp_ble_notify_state_now();
    }
}

void Runtime::setupKey(const char* name)
{
    if (pending != Pending::None) return;
    if (is(name, "back")) {
        closeSettings();
    } else if (is(name, "next") || is(name, "down")) {
        setup_row = (setup_row + 1) % RowCount;
    } else if (is(name, "up")) {
        setup_row = (setup_row + RowCount - 1) % RowCount;
    } else if (is(name, "right") || is(name, "enter")) {
        changeRow(setup_row, 1);
    } else if (is(name, "left")) {
        changeRow(setup_row, -1);
    }
}

void Runtime::confirmKey(const char* name)
{
    if (pending != Pending::None) return;
    if (is(name, "back")) {
        view = View::Settings;
    } else if (is(name, "next") || is(name, "left") || is(name, "right") || is(name, "up") || is(name, "down")) {
        confirm_focus ^= 1;
    } else if (is(name, "enter")) {
        if (confirm_focus == 1) {
            pending = Pending::Clear;
            note    = Note::Saving;
        }
        view = View::Settings;
    }
}

/* ---------------------------------- Touch --------------------------------- */

Target Runtime::hit(int x, int y, int& index) const
{
    index = -1;
    switch (view) {
        case View::Chat:
            if (y < kHeaderH && x < 40) return Target::Back;
            if (y >= kButtonsY) {
                index = x < 80 ? 0 : x < 160 ? 1 : 2;
                return Target::Button;
            }
            if (const Choices* offer = shownChoices()) {
                // The list does not scroll: it all fits.
                if (y < kChoiceTop || y >= kChoiceTop + offer->count * kChoiceH) return Target::None;
                index = (y - kChoiceTop) / kChoiceH;
                return Target::Choice;
            }
            if (y >= kTranscriptTop && y < kNoticeY) return Target::Transcript;
            return Target::None;
        case View::Keyboard:
            if (y < 30 && x >= 196) return Target::Close;
            if (y >= kKeyTop && y < kKeyTop + kKeyRows * kKeyH) {
                index = ((y - kKeyTop) / kKeyH) * kKeyCols + x / kKeyW;
                return Target::Key;
            }
            if (y >= kBottomY) {
                for (int i = 0; i < kBottomKeys; ++i) {
                    if (x >= kBottomSpans[i].x && x < kBottomSpans[i].x + kBottomSpans[i].w) index = kKeyShift + i;
                }
                return index >= 0 ? Target::Key : Target::None;
            }
            return Target::None;
        case View::Settings:
            if (y < kHeaderH && x < 40) return Target::Back;
            if (y >= kRowTop && y < kRowTop + RowCount * kRowH) {
                index = (y - kRowTop) / kRowH;
                return Target::Row;
            }
            return Target::None;
        case View::ConfirmClear:
            if (y >= 160 && y < 204) {
                index = x < 120 ? 0 : 1;
                return Target::Choice;
            }
            return Target::None;
    }
    return Target::None;
}

void Runtime::touch(bool down, int x, int y)
{
    if (closing) {
        touch_down = down;
        return;
    }
    const uint32_t now = millis();
    if (down && !touch_down) {
        touch_down      = true;
        touch_target    = hit(x, y, touch_index);
        touch_start_y   = touch_last_y = y;
        touch_last_x    = x;
        scroll_at_start = scroll;
        touch_dragged   = false;
        talk.touch(now);
        // The talk button works while held, like the source's space bar.
        if (touch_target == Target::Button && touch_index == 1) {
            chat_focus = 1;
            if (holder == Holder::Toggle) {
                releaseTalk(Holder::Toggle, now);
                touch_target = Target::None;  // this press was the second half of a toggle
            } else {
                pressTalk(Holder::Touch, now);
            }
            dirty = true;
        }
        if (touch_target == Target::Key && touch_index >= 0) {
            key_focus = touch_index;
            dirty     = true;
        }
        if (touch_target == Target::Choice && view == View::Chat) {
            chat_focus = kFocusChoice + touch_index;  // shows what lifting the finger picks
            dirty      = true;
        }
        return;
    }
    if (down && touch_down) {
        touch_last_x = x;
        touch_last_y = y;
        // Sliding off the held talk button cancels the recording.
        if (touch_target == Target::Button && touch_index == 1 && holder == Holder::Touch &&
            (y < kButtonsY - 16 || x < 82 - 16 || x >= 158 + 16)) {
            holder       = Holder::None;
            touch_target = Target::None;
            talk.cancel(now);
            dirty = true;
            return;
        }
        if (touch_target == Target::Transcript) {
            const int moved = touch_last_y - touch_start_y;
            if (moved > 8 || moved < -8) touch_dragged = true;
            // Dragging down shows older lines.
            const int wanted = scroll_at_start + moved / kLineH;
            if (touch_dragged && wanted != scroll) {
                scroll = wanted < 0 ? 0 : wanted;
                dirty  = true;
            }
        }
        return;
    }
    if (!down && touch_down) {
        touch_down = false;
        if (touch_target == Target::Button && touch_index == 1) {
            releaseTalk(Holder::Touch, now);
            dirty = true;
            return;
        }
        // The release carries no position: where the finger was last counts.
        int index           = -1;
        const Target target = hit(touch_last_x, touch_last_y, index);
        if (target == touch_target && index == touch_index && !touch_dragged) activate(target, index, now);
        touch_target = Target::None;
    }
}

void Runtime::activate(Target target, int index, uint32_t now)
{
    dirty = true;
    switch (target) {
        case Target::Back:
            if (view == View::Chat) {
                back(now);
            } else {
                closeSettings();
            }
            return;
        case Target::Close:
            view = View::Chat;
            ecp_ble_notify_state_now();
            return;
        case Target::Button:
            chat_focus = index;
            if (index == 0) {
                openKeyboard();
            } else if (index == 1) {
                toggleTalk(Holder::Toggle, now);
            } else {
                openSettings();
            }
            return;
        case Target::Key:
            if (index >= 0 && index < kKeyCount) pressKey(index, now);
            return;
        case Target::Row:
            if (pending != Pending::None || index < 0 || index >= RowCount) return;
            setup_row = index;
            changeRow(index, 1);
            return;
        case Target::Choice:
            if (view == View::Chat) {
                pickChoice(index, now);
                return;
            }
            confirm_focus = index;
            confirmKey("enter");
            return;
        default:
            return;
    }
}

/* --------------------------------- Actions -------------------------------- */

void Runtime::pressTalk(Holder by, uint32_t now)
{
    if (holder != Holder::None) return;
    if (!config.hasKey()) {
        openSettings();
        return;
    }
    talk.dropLaunch();
    scroll = 0;
    holder = by;
    talk.pressTalk(now);
}

void Runtime::releaseTalk(Holder by, uint32_t now)
{
    if (holder != by) return;
    holder = Holder::None;
    talk.releaseTalk(now);
}

void Runtime::toggleTalk(Holder by, uint32_t now)
{
    if (holder == by) {
        releaseTalk(by, now);
    } else if (holder == Holder::None) {
        pressTalk(by, now);
    }
}

void Runtime::back(uint32_t now)
{
    if (holder != Holder::None) {
        holder = Holder::None;
        talk.cancel(now);
        return;
    }
    if (talk.dropLaunch()) return;
    if (shownChoices() && talk.dismissChoices()) return;  // none of them
    if (talk.cancel(now)) return;
    if (draft_waiting) {
        draft_waiting = false;
        return;
    }
    if (!draft.empty()) {
        draft.clear();
        remote_text = false;
        return;
    }
    beginClosing();
}

const Choices* Runtime::shownChoices() const
{
    // While recording, the transcript area shows the microphone instead.
    if (view != View::Chat || talk.phase() == Phase::Recording) return nullptr;
    return talk.choices();
}

void Runtime::pickChoice(int index, uint32_t now)
{
    if (!shownChoices() || !talk.pick(index, now)) return;
    Serial.printf("[gemini] option %d picked on screen\n", index + 1);
    chat_focus = 1;
    scroll     = 0;
}

void Runtime::typeChar(const char* utf8)
{
    if (!utf8 || !*utf8) return;
    talk.dropLaunch();  // whoever types wants to stay
    draft.append(utf8);
    draft_waiting = false;
    remote_text   = false;
}

void Runtime::pressKey(int index, uint32_t now)
{
    if (index < kKeyShift) {
        char c[2] = {kKeyRowsText[index / kKeyCols][index % kKeyCols], '\0'};
        if (shifted && c[0] >= 'a' && c[0] <= 'z') c[0] = static_cast<char>(c[0] - 'a' + 'A');
        typeChar(c);
        shifted = false;
    } else if (index == kKeyShift) {
        shifted = !shifted;
    } else if (index == kKeySpace) {
        typeChar(" ");
    } else if (index == kKeyBack) {
        draft.backspace();
        draft_waiting = false;
    } else if (index == kKeySend) {
        submitDraft(now);
    }
}

void Runtime::submitDraft(uint32_t now)
{
    if (draft.blank()) return;
    if (!config.hasKey()) {
        openSettings();
        return;
    }
    talk.dropLaunch();
    draft_waiting = true;
    view          = View::Chat;
    scroll        = 0;
    if (talk.phase() == Phase::Standby || talk.phase() == Phase::Failed) talk.connect(now);
    ecp_ble_notify_state_now();
}

void Runtime::openKeyboard()
{
    talk.dropLaunch();
    view      = View::Keyboard;
    key_focus = kKeySend;
    ecp_ble_notify_state_now();
}

void Runtime::openSettings()
{
    if (holder != Holder::None) holder = Holder::None;
    talk.standby();  // the link reads the configuration while it connects
    draft_waiting = false;
    view          = View::Settings;
    setup_row     = 0;
    std::strcpy(selected_model, config.model);
    selected_routing = config.routing;
    note             = config.hasKey() ? Note::None : Note::NeedKey;
    serial.wipe();
    ecp_ble_notify_state_now();
}

void Runtime::closeSettings()
{
    if (pending != Pending::None) return;
    serial.wipe();
    view = View::Chat;
    note = Note::None;
    ecp_ble_notify_state_now();
}

bool Runtime::settingsChanged() const
{
    if (std::strcmp(selected_model, config.model) != 0) return true;
    if (selected_routing.automatic != config.routing.automatic) return true;
    if (selected_routing.allow_three_eight != config.routing.allow_three_eight) return true;
    for (int i = 0; i < 3; ++i) {
        if (selected_routing.groups[i] != config.routing.groups[i]) return true;
    }
    return false;
}

void Runtime::changeRow(int row, int direction)
{
    note = Note::None;
    switch (row) {
        case RowModel: {
            unsigned model = static_cast<unsigned>(modelKind(selected_model));
            model          = (model + (direction < 0 ? 2 : 1)) % 3;
            std::strcpy(selected_model, modelName(static_cast<Model>(model)));
            if (model == static_cast<unsigned>(Model::LiveOne)) selected_routing.automatic = false;
            break;
        }
        case RowAutomatic:
            if (modelKind(selected_model) == Model::LiveOne || modelKind(selected_model) == Model::Custom) {
                note = Note::FixedModel;
            } else {
                selected_routing.automatic = !selected_routing.automatic;
            }
            break;
        case RowAllow38:
            if (selected_routing.allow_three_eight) {
                selected_routing.allow_three_eight = false;
            } else if (routeCache().tested38()) {
                selected_routing.allow_three_eight = true;
            } else {
                note = Note::TrialRequired;
            }
            break;
        case RowGroup1:
        case RowGroup2:
        case RowGroup3: {
            uint8_t& group = selected_routing.groups[row - RowGroup1];
            group          = static_cast<uint8_t>((group + (direction < 0 ? 3 : 1)) % 4);
            break;
        }
        case RowSave:
            pending = Pending::SaveRouting;
            note    = Note::Saving;
            return;
        case RowClear:
            if (config.keyCount() == 0) {
                note = Note::NoKeys;
            } else {
                confirm_focus = 0;
                view          = View::ConfirmClear;
            }
            return;
        case RowBack:
            closeSettings();
            return;
        default:
            return;
    }
    if (note == Note::None && settingsChanged()) note = Note::Unsaved;
}

/* ------------------------------ Serial and NVS ---------------------------- */

void Runtime::readSerial()
{
    while (pending == Pending::None && Serial.available() > 0) {
        const int c = Serial.read();
        if (c < 0) break;
        const ProvisionParser::Result result = serial.feed(static_cast<char>(c));
        switch (result) {
            case ProvisionParser::Result::Key:
            case ProvisionParser::Result::BackupKey:
            case ProvisionParser::Result::BackupKey2:
            case ProvisionParser::Result::Model:
                received = result;
                pending  = Pending::SaveReceived;
                note     = Note::Saving;
                dirty    = true;
                break;
            case ProvisionParser::Result::Check: {
                const Config::Check check = config.check(serial.slot(), serial.value());
                serial.wipe();
                Serial.println(check == Config::Check::Match      ? "GEMINI:MATCH"
                               : check == Config::Check::Mismatch ? "GEMINI:MISMATCH"
                                                                  : "GEMINI:EMPTY");
                break;
            }
            case ProvisionParser::Result::Invalid:
                note  = Note::Invalid;
                dirty = true;
                Serial.println("GEMINI:INVALID");
                break;
            default:
                break;
        }
    }
}

void Runtime::applyPending()
{
    // The link task reads the configuration while it connects.
    if (pending == Pending::None || !link.idle()) return;

    bool credentials = false;
    switch (pending) {
        case Pending::SaveReceived: {
            bool saved = false;
            switch (received) {
                case ProvisionParser::Result::Model:
                    saved = config.saveModel(serial.value());
                    break;
                case ProvisionParser::Result::BackupKey:
                    saved = config.saveBackupKey(serial.value(), 1);
                    break;
                case ProvisionParser::Result::BackupKey2:
                    saved = config.saveBackupKey(serial.value(), 2);
                    break;
                default:
                    saved = config.saveKey(serial.value());
                    break;
            }
            serial.wipe();
            credentials = saved && received != ProvisionParser::Result::Model;
            note        = !saved ? Note::StorageFailed
                          : received == ProvisionParser::Result::Model ? Note::ModelSaved
                                                                       : Note::Saved;
            Serial.println(saved ? "GEMINI:SAVED" : "GEMINI:FAILED");
            break;
        }
        case Pending::Clear:
            credentials = true;
            note        = config.clear() ? Note::Cleared : Note::StorageFailed;
            Serial.printf("[gemini] keys %s\n", note == Note::Cleared ? "cleared" : "not cleared");
            break;
        case Pending::SaveRouting:
            note = config.saveRouting(selected_model, selected_routing) ? Note::ModelSaved : Note::StorageFailed;
            Serial.printf("[gemini] routing %s: model %s, %s\n", note == Note::ModelSaved ? "saved" : "not saved",
                          modelLabel(config.model), config.routing.automatic ? "automatic" : "fixed");
            break;
        default:
            break;
    }
    link.configureRouting(config.routing, config.model, credentials);
    std::strcpy(selected_model, config.model);
    selected_routing = config.routing;
    received         = ProvisionParser::Result::None;
    pending          = Pending::None;
    dirty            = true;
}

/* ------------------------------ Remote input ------------------------------ */

void Runtime::text(const char* session, const char* value, bool final)
{
    if (closing || !session || !is(session, "gemini.chat")) return;
    talk.touch(millis());
    if (view == View::Chat) openKeyboard();
    if (view != View::Keyboard) return;
    talk.dropLaunch();
    // A text longer than one BLE message comes in pieces cut at UTF-8
    // boundaries; the first piece replaces the draft, "final" sends it.
    // ChatDraft keeps at most kMax bytes of whole characters.
    if (!remote_text) draft.clear();
    remote_text = !final;
    draft.append(value ? value : "");
    draft_waiting = false;
    key_focus     = kKeySend;
    dirty         = true;
    if (final) submitDraft(millis());
}

void Runtime::remoteLost()
{
    if (holder != Holder::Remote) return;
    holder = Holder::None;
    talk.cancel(millis());  // nobody let go on purpose: drop what was recorded
    dirty = true;
}

/* ---------------------------------- Logs ---------------------------------- */

void Runtime::logTurn()
{
    link.completedTurn();
    logged_turns = talk.turns();
    // Numbers only: neither what was said nor what was answered is logged.
    Serial.printf("[gemini] turn %u, ms after release: screen %d, server %d, audio %d, audible %d\n",
                  (unsigned)logged_turns, first_screen_ms, talk.firstEventMs(), talk.firstAudioMs(),
                  talk.firstSoundMs());
    Serial.printf("[gemini] peaks: ring %u/%u, events %u/%u; underruns %u, settings written %u, handshakes %u\n",
                  (unsigned)ring.peak(), (unsigned)ring.capacity(), link.eventPeak(), LiveLink::kEventQueue,
                  (unsigned)audio.underruns(), (unsigned)tools.writeCount(), link.handshakes());
    logMemory("after turn");
}

void Runtime::logOutcome()
{
    static constexpr const char* kFailures[] = {
        "none",        "no WiFi saved", "WiFi failed",     "no time",       "no memory",
        "no internet", "certificate",   "key rejected",    "access denied", "quota",
        "model",       "session ended", "connection lost", "server",        "protocol"};
    static constexpr const char* kNotices[] = {"none",     "too short", "maximum length", "cancelled",  "timed out",
                                               "too slow", "turn lost", "no microphone",  "no speaker", "working",
                                               "tool"};
    static constexpr const char* kPhases[] = {"standby", "connecting", "ready", "recording",
                                              "waiting", "playing",    "failed"};
    static_assert(sizeof(kFailures) / sizeof(kFailures[0]) == static_cast<std::size_t>(Failure::Protocol) + 1,
                  "failure names");
    static_assert(sizeof(kNotices) / sizeof(kNotices[0]) == static_cast<std::size_t>(Notice::Tool) + 1,
                  "notice names");
    static_assert(sizeof(kPhases) / sizeof(kPhases[0]) == static_cast<std::size_t>(Phase::Failed) + 1,
                  "phase names");

    if (talk.phase() != logged_phase) {
        logged_phase = talk.phase();
        Serial.printf("[gemini] phase %s, model %s, handshakes %u\n", kPhases[static_cast<std::size_t>(logged_phase)],
                      modelLabel(link.activeModel()), link.handshakes());
        if (logged_phase == Phase::Ready) logMemory("ready");
    }
    if (talk.failure() != logged_failure) {
        logged_failure = talk.failure();
        Serial.printf("[gemini] failure: %s\n", kFailures[static_cast<std::size_t>(logged_failure)]);
    }
    if (talk.notice() == logged_notice) return;
    logged_notice = talk.notice();
    if (logged_notice == Notice::Tool) {
        const ToolResult& result = talk.toolResult();
        Serial.printf("[gemini] notice: tool %s (%s)%s%s\n", result.status, result.reason ? result.reason : "-",
                      result.changed ? ", changed " : "", result.changed ? result.text("setting") : "");
    } else {
        Serial.printf("[gemini] notice: %s\n", kNotices[static_cast<std::size_t>(logged_notice)]);
    }
}

/* --------------------------------- Drawing -------------------------------- */

void Runtime::drawText(const char* text, std::size_t length, int x, int y, uint16_t color)
{
    char line[200];
    if (length >= sizeof(line)) length = sizeof(line) - 1;
    std::memcpy(line, text, length);
    line[length] = '\0';
    canvas.setTextColor(color);
    canvas.drawString(line, x, y);
}

void Runtime::drawCentered(const char* text, int y, uint16_t color)
{
    const int width = textWidth(text, glyphs);
    drawText(text, std::strlen(text), (kScreen - width) / 2, y, color);
}

int Runtime::wrapLines(const char* text, uint16_t color, Line* lines, int count, int capacity) const
{
    wrapText(text, kTextWidth, glyphs, [&](const char* line, std::size_t length) {
        if (count < capacity) {
            lines[count++] = Line{line, static_cast<uint16_t>(length), color};
        } else {
            // Keep the newest lines: drop the oldest one.
            std::memmove(lines, lines + 1, sizeof(Line) * (capacity - 1));
            lines[capacity - 1] = Line{line, static_cast<uint16_t>(length), color};
        }
    });
    return count;
}

void Runtime::drawBack()
{
    canvas.drawLine(14, 5, 7, 12, kText);
    canvas.drawLine(7, 12, 14, 19, kText);
    canvas.drawLine(15, 5, 8, 12, kText);
    canvas.drawLine(8, 12, 15, 19, kText);
}

void Runtime::drawHeader(const char* status, uint16_t status_color, const char* right)
{
    canvas.fillRect(0, 0, kScreen, kHeaderH, kPanel);
    drawBack();
    canvas.fillCircle(30, 12, 4, status_color);
    drawText(status, std::strlen(status), 40, 5, kText);
    if (right && *right) {
        const int width = textWidth(right, glyphs);
        drawText(right, std::strlen(right), kScreen - 6 - width, 5, kDim);
    }
}

void Runtime::drawButton(int x, int y, int w, int h, const char* label, uint16_t fill, uint16_t color,
                         bool focused)
{
    canvas.fillRoundRect(x, y, w, h, 6, fill);
    if (focused) {
        canvas.drawRoundRect(x, y, w, h, 6, kFocus);
        canvas.drawRoundRect(x + 1, y + 1, w - 2, h - 2, 5, kFocus);
    }
    const int width = textWidth(label, glyphs);
    drawText(label, std::strlen(label), x + (w - width) / 2, y + (h - 15) / 2, color);
}

void Runtime::drawTranscript()
{
    const Phase phase = talk.phase();
    const int top     = kTranscriptTop;

    if (phase == Phase::Recording) {
        const uint32_t ms = audio.captured() / (Conversation::kSampleRate / 1000);
        char line[32];
        std::snprintf(line, sizeof(line), "%u / %u 秒", (unsigned)(ms / 1000),
                      (unsigned)(Conversation::kMaxSpeechMs / 1000));
        drawCentered("请说话", top + 34, kText);
        drawCentered(line, top + 58, kDim);
        const int level = audio.level();
        const int width = level >= 32767 ? 200 : level * 200 / 32767;
        canvas.drawRoundRect(19, top + 90, 202, 14, 4, kDim);
        if (width > 0) canvas.fillRoundRect(20, top + 91, width, 12, 3, kHot);
        return;
    }

    if (const Choices* offer = shownChoices()) {
        drawChoices(*offer);
        return;
    }

    const std::string& question = talk.question();
    const std::string& answer   = talk.answer();
    const bool failed           = phase == Phase::Failed;
    if (question.empty() && answer.empty() && !failed) {
        if (!config.hasKey()) {
            drawCentered("还没有 API Key", top + 30, kText);
            drawCentered("在电脑上运行", top + 56, kDim);
            drawCentered("provision_key.py", top + 74, kDim);
            drawCentered("然后点「设置」查看", top + 100, kDim);
        } else if (phase == Phase::Connecting) {
            drawCentered("连接中…", top + 40, kText);
            drawCentered(stageText(talk.stage()), top + 64, kDim);
        } else if (phase == Phase::Standby) {
            drawCentered("已休眠", top + 30, kText);
            drawCentered("按住「说话」重新连接", top + 56, kDim);
            drawCentered("或点「键盘」输入", top + 76, kDim);
        } else {
            drawCentered("按住「说话」提问", top + 24, kText);
            drawCentered("或点「键盘」输入", top + 48, kText);
            drawCentered("试试：“屏幕暗一点”", top + 80, kDim);
            drawCentered("“现在几点了”", top + 100, kDim);
        }
        return;
    }

    constexpr int kCapacity = 96;
    static Line lines[kCapacity];
    int count = 0;
    char asked[Conversation::kMaxQuestion + 16];
    if (!question.empty()) {
        std::snprintf(asked, sizeof(asked), "你：%s", question.c_str());
        count = wrapLines(asked, kUser, lines, count, kCapacity);
    }
    if (!answer.empty()) count = wrapLines(answer.c_str(), kText, lines, count, kCapacity);
    if (failed) count = wrapLines(failureText(talk.failure()), kBad, lines, count, kCapacity);

    const int max_scroll = count > kTranscriptLines ? count - kTranscriptLines : 0;
    if (scroll > max_scroll) scroll = max_scroll;
    const int first = count > kTranscriptLines ? count - kTranscriptLines - scroll : 0;
    for (int i = 0; i < kTranscriptLines && first + i < count; ++i) {
        const Line& line = lines[first + i];
        drawText(line.text, line.length, kTextLeft, top + i * kLineH, line.color);
    }
    if (scroll > 0) {
        // More below: a small marker at the bottom right.
        canvas.fillTriangle(226, kNoticeY - 9, 234, kNoticeY - 9, 230, kNoticeY - 4, kAccent);
    }
}

void Runtime::drawChoices(const Choices& offer)
{
    // What they answer, on the first line.
    const std::string& question = talk.question();
    char asked[Conversation::kMaxQuestion + 16];
    std::snprintf(asked, sizeof(asked), question.empty() ? "选一个：" : "你：%s", question.c_str());
    drawText(asked, fitBytes(asked, kTextWidth), kTextLeft, kTranscriptTop, kUser);

    for (int i = 0; i < offer.count; ++i) {
        const int y         = kChoiceTop + i * kChoiceH;
        const Launch& item  = offer.items[i];
        const char* label   = item.query[0] ? item.query : appLabel(item.app);
        const bool focused  = chat_focus == kFocusChoice + i;
        canvas.fillRoundRect(2, y + 1, kScreen - 4, kChoiceH - 2, 6, kPanel);
        if (focused) {
            canvas.drawRoundRect(2, y + 1, kScreen - 4, kChoiceH - 2, 6, kFocus);
            canvas.drawRoundRect(3, y + 2, kScreen - 6, kChoiceH - 4, 5, kFocus);
        }
        char number[4];
        std::snprintf(number, sizeof(number), "%d", i + 1);
        const int text_y = y + (kChoiceH - 15) / 2;
        drawText(number, std::strlen(number), 12, text_y, kAccent);
        constexpr int kLabelLeft = 28;
        drawText(label, fitBytes(label, kScreen - kLabelLeft - 10), kLabelLeft, text_y, kText);
    }
}

std::size_t Runtime::fitBytes(const char* text, int width) const
{
    std::size_t length = 0;
    int used           = 0;
    while (text[length]) {
        const std::size_t size = utf8Length(text + length);
        const int glyph        = static_cast<unsigned char>(text[length]) < 0x80 ? glyphs.half : glyphs.full;
        if (used + glyph > width) break;
        used += glyph;
        length += size;
    }
    return length;
}

void Runtime::drawNotice()
{
    char line[96];
    const char* text = nullptr;
    uint16_t color   = kDim;
    if (const Launch* launch = talk.launch()) {
        std::snprintf(line, sizeof(line), launch->query[0] ? "即将打开 %s 搜歌，点返回取消" : "即将打开 %s，点返回取消",
                      launch->app);
        text  = line;
        color = kFocus;
    } else if (draft_waiting) {
        text  = "发送中…";
        color = kUser;
    } else if (shownChoices()) {
        // Without a connection only the screen can choose: talking starts anew.
        const Phase phase = talk.phase();
        text  = phase == Phase::Standby || phase == Phase::Failed ? "点选一项，返回取消" : "点选或说“第几个”，返回取消";
        color = kFocus;
    } else if (talk.notice() == Notice::Tool) {
        text  = talk.toolNotice();
        color = kGood;
    } else if (talk.notice() != Notice::None) {
        text  = noticeText(talk.notice());
        color = talk.notice() == Notice::Working ? kDim : kHot;
    } else if (!draft.empty()) {
        // The end of the draft, as much as fits on one line.
        const char* start = draft.text();
        while (textWidth(start, glyphs) > kTextWidth - 2 * glyphs.half) start += utf8Length(start);
        std::snprintf(line, sizeof(line), "> %s", start);
        text  = line;
        color = kUser;
    }
    if (!text || !*text) return;
    drawText(text, fitBytes(text, kTextWidth), kTextLeft, kNoticeY + 2, color);  // one line: cut the rest
}

void Runtime::drawButtons()
{
    const Phase phase   = talk.phase();
    const char* talk_label = "说话";
    uint16_t talk_fill  = kAccent;
    if (holder == Holder::Toggle) {
        talk_label = phase == Phase::Recording ? "再按发送" : "再按取消";
        talk_fill  = kHot;
    } else if (holder != Holder::None) {
        talk_label = "松开发送";
        talk_fill  = kHot;
    } else if (phase == Phase::Waiting || phase == Phase::Playing) {
        talk_label = "打断";
    }
    drawButton(2, kButtonsY, 76, kButtonH, "键盘", kPanel, kText, chat_focus == 0);
    drawButton(82, kButtonsY, 76, kButtonH, talk_label, talk_fill, kText, chat_focus == 1);
    drawButton(162, kButtonsY, 76, kButtonH, "设置", kPanel, kText, chat_focus == 2);
}

void Runtime::drawChat()
{
    const Phase phase = talk.phase();
    const char* model = modelLabel(link.activeModel());
    switch (phase) {
        case Phase::Standby:
            drawHeader("已休眠", kDim, model);
            break;
        case Phase::Connecting:
            drawHeader("连接中", kUser, stageText(talk.stage()));
            break;
        case Phase::Ready:
            drawHeader(audio.started() ? "就绪" : "就绪（静音）", kGood, model);
            break;
        case Phase::Recording:
            drawHeader("录音", kHot, model);
            break;
        case Phase::Waiting:
            drawHeader("等待回答", kUser, model);
            break;
        case Phase::Playing:
            drawHeader("回答", kGood, model);
            break;
        case Phase::Failed:
            drawHeader("未连接", kBad, model);
            break;
    }
    drawTranscript();
    canvas.drawFastHLine(0, kNoticeY - 2, kScreen, kPanel);
    drawNotice();
    drawButtons();
}

void Runtime::drawKeyboard()
{
    canvas.fillRect(0, 0, kScreen, 56, kPanel);
    // Close at the top right.
    canvas.drawLine(214, 8, 226, 20, kText);
    canvas.drawLine(226, 8, 214, 20, kText);
    drawText("输入问题", std::strlen("输入问题"), 6, 4, kDim);

    // The last two lines of the draft, with a cursor.
    char shown[ChatDraft::kMax + 2];
    std::snprintf(shown, sizeof(shown), "%s_", draft.text());
    Line lines[16];
    int count = 0;
    wrapText(shown, 200, glyphs, [&](const char* line, std::size_t length) {
        if (count < 16) lines[count++] = Line{line, static_cast<uint16_t>(length), kUser};
    });
    const int first = count > 2 ? count - 2 : 0;
    for (int i = first; i < count; ++i) drawText(lines[i].text, lines[i].length, 6, 22 + (i - first) * 16, kText);

    for (int i = 0; i < kKeyShift; ++i) {
        const int x = (i % kKeyCols) * kKeyW;
        const int y = kKeyTop + (i / kKeyCols) * kKeyH;
        char c[2]   = {kKeyRowsText[i / kKeyCols][i % kKeyCols], '\0'};
        if (shifted && c[0] >= 'a' && c[0] <= 'z') c[0] = static_cast<char>(c[0] - 'a' + 'A');
        drawButton(x + 1, y + 1, kKeyW - 2, kKeyH - 2, c, kPanel, kText, key_focus == i);
    }
    const char* labels[kBottomKeys] = {shifted ? "大写" : "小写", "空格", "删除", "发送"};
    for (int i = 0; i < kBottomKeys; ++i) {
        const uint16_t fill = i == 3 ? kAccent : kPanel;
        drawButton(kBottomSpans[i].x + 1, kBottomY + 2, kBottomSpans[i].w - 2, kScreen - kBottomY - 4, labels[i],
                   fill, kText, key_focus == kKeyShift + i);
    }
}

void Runtime::drawSettings()
{
    char counts[24];
    std::snprintf(counts, sizeof(counts), "%d 个 Key", config.keyCount());
    drawHeader("Gemini 设置", config.hasKey() ? kGood : kHot, counts);

    const Model kind = modelKind(selected_model);
    for (int row = 0; row < RowCount; ++row) {
        const int y = kRowTop + row * kRowH;
        if (row == setup_row) canvas.fillRect(0, y, kScreen, kRowH, kPanel);
        const char* label = "";
        char value[32]    = "";
        switch (row) {
            case RowModel:
                label = "模型";
                std::snprintf(value, sizeof(value), "%s", modelLabel(selected_model));
                break;
            case RowAutomatic:
                label = "自动备用";
                std::snprintf(value, sizeof(value), "%s",
                              kind == Model::LiveOne || kind == Model::Custom ? "固定"
                              : selected_routing.automatic                   ? "开"
                                                                             : "关");
                break;
            case RowAllow38:
                label = "允许 3.8 备用";
                std::snprintf(value, sizeof(value), "%s", selected_routing.allow_three_eight ? "允许" : "关闭");
                break;
            case RowGroup1:
            case RowGroup2:
            case RowGroup3: {
                static const char* const kLabels[] = {"主 Key 项目", "备用 1 项目", "备用 2 项目"};
                const uint8_t group                = selected_routing.groups[row - RowGroup1];
                label                              = kLabels[row - RowGroup1];
                if (group == 0) {
                    std::snprintf(value, sizeof(value), "共享");
                } else {
                    std::snprintf(value, sizeof(value), "项目 %u", (unsigned)group);
                }
                break;
            }
            case RowSave:
                label = "保存设置";
                break;
            case RowClear:
                label = "清除全部 Key";
                break;
            case RowBack:
                label = "返回";
                break;
        }
        const uint16_t color = row == RowClear ? kBad : kText;
        drawText(label, std::strlen(label), 10, y + 2, color);
        if (*value) {
            const int width = textWidth(value, glyphs);
            drawText(value, std::strlen(value), kScreen - 10 - width, y + 2, row == setup_row ? kFocus : kDim);
        }
    }

    const int footer = kRowTop + RowCount * kRowH + 4;
    canvas.drawFastHLine(0, footer - 2, kScreen, kPanel);
    char keys[64];
    std::snprintf(keys, sizeof(keys), "主 %s  备用1 %s  备用2 %s", config.key[0] ? "有" : "无",
                  config.backup_key[0] ? "有" : "无", config.backup_key2[0] ? "有" : "无");
    drawText(keys, std::strlen(keys), 6, footer, kDim);
    const char* message = noteText(note);
    if (*message) {
        const uint16_t color = note == Note::Saved || note == Note::ModelSaved || note == Note::Cleared ? kGood
                               : note == Note::Saving || note == Note::Unsaved                     ? kFocus
                                                                                                   : kHot;
        drawText(message, std::strlen(message), 6, footer + 17, color);
    } else {
        drawText("电脑写 Key：provision_key.py", std::strlen("电脑写 Key：provision_key.py"), 6, footer + 17, kDim);
    }
}

void Runtime::drawConfirm()
{
    drawCentered("清除全部 Key？", 40, kText);
    drawCentered("主 Key 和两个备用 Key", 72, kDim);
    drawCentered("以及模型设置都会删除，", 90, kDim);
    drawCentered("之后需要用电脑重新写入。", 108, kDim);
    drawButton(8, 160, 108, 44, "取消", kPanel, kText, confirm_focus == 0);
    drawButton(124, 160, 108, 44, "清除", kBad, kText, confirm_focus == 1);
}

void Runtime::drawClosing()
{
    char message[48] = "正在断开…";
    if (next.app) std::snprintf(message, sizeof(message), "正在打开 %s…", next.app);
    drawCentered(message, 110, kText);
    if (next.app && next.query[0]) drawCentered(next.query, 134, kDim);
}

void Runtime::draw()
{
    dirty          = false;
    drawn_at       = millis();
    drawn_revision = talk.revision();
    drawn_route    = link.routeRevision();
    canvas.fillScreen(kBg);
    if (closing) {
        drawClosing();
    } else {
        switch (view) {
            case View::Chat:
                drawChat();
                break;
            case View::Keyboard:
                drawKeyboard();
                break;
            case View::Settings:
                drawSettings();
                break;
            case View::ConfirmClear:
                drawConfirm();
                break;
        }
        if (talk.phase() == Phase::Waiting && talk.releasedAt() != answered_release) {
            answered_release = talk.releasedAt();
            first_screen_ms  = static_cast<int>(millis() - answered_release);
        }
    }
    canvas.pushSprite(&lcd, 0, 0);
}

}  // namespace

/* ------------------------------- Public API ------------------------------- */

bool gemini_app_enter(void)
{
    if (s_runtime) return true;
    logMemory("before open");
    // Companion's stop is asynchronous. Wait for source/TLS teardown, then
    // return idle decoder buffers and internal task stacks before allocating
    // the Gemini runtime or TLS. Workers park outside locks before deletion.
    const core::AudioOwner mp3_owner = bsp_mp3_owner();
    const core::AudioOwner aac_owner = bsp_aac_owner();
    if (mp3_owner != core::AudioOwner::NONE) bsp_mp3_stop(mp3_owner);
    if (aac_owner != core::AudioOwner::NONE) bsp_aac_stop(aac_owner);
    const uint32_t started = millis();
    for (;;) {
        const bool mp3_released = bsp_mp3_release_idle();
        const bool aac_released = bsp_aac_release_idle();
        if (mp3_released && aac_released) break;
        if (millis() - started >= 10000) {
            Serial.println("[gemini] player release timed out");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    logMemory("players released");
    // Internal RAM: the runtime holds atomics, which must not live in PSRAM on
    // the ESP32-S3; its large buffers are in PSRAM.
    void* memory = heap_caps_malloc(sizeof(Runtime), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!memory) {
        Serial.printf("[gemini] not enough memory for the runtime (%u bytes)\n", (unsigned)sizeof(Runtime));
        return false;
    }
    Runtime* runtime = new (memory) Runtime();
    if (!runtime->start()) {
        runtime->link.shutdown();
        runtime->finish();
        runtime->~Runtime();
        heap_caps_free(memory);
        logMemory("open failed");
        return false;
    }
    s_runtime = runtime;
    Serial.printf("[gemini] runtime %u bytes\n", (unsigned)sizeof(Runtime));
    logMemory("opened");

    if (runtime->config.hasKey()) {
        runtime->talk.connect(millis());  // opening the app is asking to talk
    } else {
        runtime->openSettings();
    }
    runtime->draw();
    return true;
}

void gemini_app_exit(void)
{
    if (!s_runtime) return;
    Runtime* runtime = s_runtime;
    s_runtime        = nullptr;
    if (!runtime->closing) runtime->beginClosing();
    runtime->finish();
    runtime->~Runtime();
    heap_caps_free(runtime);
    logMemory("closed");
}

bool gemini_app_active(void)
{
    return s_runtime != nullptr;
}

void gemini_app_step(void)
{
    if (s_runtime) s_runtime->step();
}

void gemini_app_key(const char* key, const char* event, const char* char_val)
{
    if (s_runtime && key && event) s_runtime->key(key, event, char_val ? char_val : "");
}

void gemini_app_touch(bool down, int x, int y)
{
    if (s_runtime) s_runtime->touch(down, x, y);
}

void gemini_app_text(const char* session, const char* text, bool final)
{
    if (s_runtime) s_runtime->text(session, text, final);
}

void gemini_app_remote_lost(void)
{
    if (s_runtime) s_runtime->remoteLost();
}

bool gemini_app_take_exit(const char** open_app, char* query, size_t query_size)
{
    if (open_app) *open_app = nullptr;
    if (query && query_size) query[0] = '\0';
    if (!s_runtime || !s_runtime->closing || s_runtime->exit_taken || !s_runtime->link.finished()) return false;
    s_runtime->exit_taken = true;
    if (open_app) *open_app = s_runtime->next.app;
    // Copied: the runtime and its Launch are freed by gemini_app_exit().
    if (query && query_size >= sizeof(s_runtime->next.query)) {
        std::memcpy(query, s_runtime->next.query, sizeof(s_runtime->next.query));
    }
    return true;
}

const char* gemini_app_state_name(void)
{
    if (!s_runtime) return "closed";
    const Runtime& runtime = *s_runtime;
    if (runtime.closing) return "closing";
    switch (runtime.view) {
        case View::Keyboard:
            return "keyboard";
        case View::Settings:
        case View::ConfirmClear:
            return "setup";
        default:
            break;
    }
    switch (runtime.talk.phase()) {
        case Phase::Standby:
            return "standby";
        case Phase::Connecting:
            return "connecting";
        case Phase::Ready:
            return "ready";
        case Phase::Recording:
            return "recording";
        case Phase::Waiting:
            return "waiting";
        case Phase::Playing:
            return "playing";
        default:
            return "failed";
    }
}

void gemini_app_text_prompt(JsonObject& state)
{
    if (!s_runtime || s_runtime->closing || s_runtime->view != View::Keyboard) return;
    JsonObject prompt  = state["text_prompt"].to<JsonObject>();
    prompt["session"]  = "gemini.chat";
    prompt["label"]    = "Gemini";
    prompt["password"] = false;
}
