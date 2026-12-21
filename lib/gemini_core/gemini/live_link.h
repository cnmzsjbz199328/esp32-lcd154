/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c live_client.h: the
 * session logic is the same, but the socket, the WebSocket protocol and the
 * operating system are behind SessionIo, ws_codec and os_port, so it runs on
 * ESP-IDF 4.4 (Arduino 2.0.17) and on the PC.
 */
#pragma once
#include "live_parser.h"
#include "os_port.h"
#include "ports.h"
#include "routing.h"
#include "sample_ring.h"
#include "ws_codec.h"
#include <atomic>
#include <cstdint>
#include <functional>

namespace gemini {

/// What the link needs from the system's network. Called on the link task.
class Network {
public:
    virtual ~Network() = default;
    /// Blocks until there is an IP address (None), it fails, or stop() is true.
    virtual Failure up(const std::function<bool()>& stop) = 0;
    virtual bool linkUp()                                  = 0;
    virtual bool timeReady()                               = 0;
    /// Seconds since 1970 (UTC), 0 if unknown.
    virtual uint64_t unixTime() = 0;
};

/**
 * @brief One TLS connection, checked against trusted roots and the host name.
 *
 * An implementation never logs what it sends or receives.
 */
class SessionIo {
public:
    virtual ~SessionIo() = default;
    /// None, NoMemory, NoInternet or Certificate.
    virtual Failure open(const char* host, int port, int timeout_ms) = 0;
    /// Writes all of it; false on error or timeout.
    virtual bool write(const uint8_t* data, std::size_t length, int timeout_ms) = 0;
    /// > 0: bytes read; 0: nothing within timeout_ms; < 0: the connection is over.
    virtual int read(uint8_t* data, std::size_t capacity, int timeout_ms) = 0;
    virtual void close()                                                  = 0;
};

/**
 * @brief One Gemini Live session at a time, on one task.
 *
 * The task owns the socket exclusively, so reading, writing, pings and closing
 * need no locking. When the playback ring is full it simply stops reading and
 * TCP slows the server down. Every public method is called from the UI task,
 * never blocks, and is tagged with the session it belongs to.
 */
class LiveLink : public LinkPort, private LiveListener, private ws::FrameListener {
public:
    static constexpr std::size_t kReceiveBufferSize = 2048;
    static constexpr unsigned kEventQueue           = 16;
    static constexpr int kPort                      = 443;
    static constexpr int kConnectTimeoutMs          = 10000;
    static constexpr int kUpgradeTimeoutMs          = 10000;
    static constexpr int kIoTimeoutMs               = 5000;
    static constexpr int kSetupTimeoutMs            = 10000;
    static constexpr int kClockTimeoutMs            = 10000;
    static constexpr int kLinkCheckMs               = 1000;

    /// Buffers handed over by the app; none is freed by the link.
    struct Memory {
        uint8_t* send_buffer;     // ws::kMaxHeader + kMessageBufferSize
        uint8_t* receive_buffer;  // kReceiveBufferSize
        int16_t* speech_buffer;   // kSpeechChunkSamples
        uint32_t stack_bytes;
        int priority;
    };

    LiveLink(Network& network, SessionIo& io, SampleRing& ring, RouteCache& cache = routeCache());
    ~LiveLink() override;

    /// Credentials and model must stay valid until finished().
    bool start(const Memory& memory, const char* key, const char* model, const char* backup_key = nullptr,
               const char* backup_key2 = nullptr, const RoutingOptions* options = nullptr);
    /// UI thread only, while idle.
    void configureRouting(const RoutingOptions& options, const char* model, bool credentials_changed = false)
    {
        _routing        = options;
        _selected_model = model;
        if (credentials_changed) _cache.credentialsChanged();
    }
    const char* activeModel() const
    {
        return _active_model.load();
    }
    unsigned routeRevision() const
    {
        return _route_revision.load();
    }
    void completedTurn()
    {
        _cache.completed(modelKind(activeModel()));
    }
    /// Ends the session and the task. Poll finished(), then call join().
    void shutdown();
    bool finished() const
    {
        return _finished;
    }
    /// Most events ever waiting for the UI, of kEventQueue.
    unsigned eventPeak() const
    {
        return _event_peak;
    }
    /// Neither connected nor connecting.
    bool idle() const
    {
        return !_busy && _wanted_session == 0;
    }
    /// Handshakes started since start(), for diagnostics and tests.
    unsigned handshakes() const
    {
        return _handshakes;
    }
    void join();

    void connect(uint32_t session) override;
    void disconnect() override
    {
        _wanted_session = 0;
    }
    void beginSpeech(uint32_t ring_epoch) override;
    void endSpeech() override;
    void sendText(const char* text) override;
    void sendToolResult(const ToolCall& call, const ToolResult& result) override;
    void releaseTool(const char* id) override;
    void playTo(uint32_t ring_epoch) override
    {
        _play_epoch = ring_epoch;
    }
    bool nextEvent(LiveEvent& event) override
    {
        return _events.receive(&event, 0);
    }
    bool nextTool(ToolRequest& request) override
    {
        return _tools.receive(&request, 0);
    }

private:
    struct Command {
        enum Type : uint8_t { Wake, BeginSpeech, EndSpeech, Text, ToolResponse, ReleaseTool };
        Type type        = Wake;
        uint32_t session = 0;
        uint32_t epoch   = 0;
        ToolResult result;
        char id[sizeof(ToolCall::id)] = {};
        char text[kMaxTextBytes + 1]  = {};  // message, or the tool's name
    };
    static constexpr unsigned kCommandQueue = 4;

    Network& _network;
    SessionIo& _io;
    SampleRing& _ring;
    LiveParser _parser;
    ws::FrameReader _frames;
    Memory _memory{};
    uint8_t* _send = nullptr;  // _memory.send_buffer + ws::kMaxHeader
    const char* _keys[3] = {};
    RouteCache& _cache;
    RoutingOptions _routing;
    std::atomic<const char*> _active_model{"gemini-4-live"};
    std::atomic<unsigned> _route_revision{0};
    std::atomic<unsigned> _handshakes{0};
    unsigned _key_index         = 0;
    const char* _model          = nullptr;
    const char* _selected_model = nullptr;
    LimitKind _limit            = LimitKind::Unknown;

    os::Task _task;
    os::Queue _commands;
    os::Queue _events;
    os::Queue _tools;
    std::atomic<uint32_t> _wanted_session{0};
    std::atomic<uint32_t> _play_epoch{kDropAudio};
    std::atomic<bool> _quitting{false};
    std::atomic<bool> _finished{false};
    std::atomic<bool> _busy{false};
    std::atomic<unsigned> _event_peak{0};

    // Link task only
    Command _command;  // too large for the stack
    uint32_t _session     = 0;
    bool _open            = false;
    bool _ready           = false;
    bool _speaking        = false;
    bool _speech_ending   = false;
    bool _heard_audio     = false;
    // Unanswered tool calls form a barrier: pre-result audio must be dropped,
    // never held on the network task that still has to send their results.
    // An id leaves with its sent result, a server cancellation, releaseTool()
    // or the end of the session.
    char _pending_tool_ids[kCommandQueue][sizeof(ToolCall::id)] = {};
    uint32_t _speech_epoch = 0;
    Failure _closed_by    = Failure::None;  // set by a close frame
    bool _stream_failed   = false;          // set by the parser or a send from a callback

    static void entry(void* self)
    {
        static_cast<LiveLink*>(self)->run();
    }
    void run();
    bool aborted() const
    {
        return _wanted_session != _session || _quitting;
    }
    Failure runSession();
    Failure openLink();
    Failure upgrade();
    void closeLink(bool say_goodbye);
    Failure exchange();
    Failure receive(const uint8_t* data, std::size_t length);
    bool execute(const Command& command);
    bool pumpSpeech();
    bool sendSetup();
    bool sendFrame(uint8_t opcode, bool fin, std::size_t length);
    bool sendMessage(std::size_t length);
    bool sendMessage(const char* text);
    void post(const Command& command);
    void emit(LiveEvent event);
    void emit(LiveEvent::Type type);
    void emitStage(Stage stage);
    void emitTool(const ToolRequest& request);
    void emitText(LiveEvent::Type type, const char* text, std::size_t length);
    bool rememberPendingTool(const char* id);
    void forgetPendingTool(const char* id);
    bool hasPendingTools() const;

    // LiveListener
    void onSetupComplete() override;
    void onAudio(const int16_t* samples, std::size_t count) override;
    void onInputText(const char* text, std::size_t length) override;
    void onOutputText(const char* text, std::size_t length) override;
    void onToolCall(const ToolCall& call) override;
    void onToolCancel(const char* id) override;
    void onTurnComplete(bool more_expected) override;

    // ws::FrameListener
    bool onMessageData(const uint8_t* data, std::size_t length) override;
    bool onMessageEnd() override;
    bool onPing(const uint8_t* data, std::size_t length) override;
    void onClose(int code, const char* reason) override;
};

/// Cuts anything that looks like an API key out of a server's close reason
/// before it may be logged: "AIza" followed by key characters.
void redactKeys(char* text);

}  // namespace gemini
