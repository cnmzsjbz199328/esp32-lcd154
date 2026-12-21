/*
 * SPDX-FileCopyrightText: 2025 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 *
 * Adapted from cardputer-adv feat/gemini-agent@4cbdf7c live_client.cpp: same
 * session, routing and event rules; the WebSocket protocol is ws_codec, the
 * socket is SessionIo, the OS is os_port.
 */
#include "live_link.h"
#include "live_setup.h"
#include "provisioning.h"
#include <algorithm>
#include <cstdio>
#include <cstring>

namespace gemini {

namespace {

constexpr const char* kUserAgent = "esp32-lcd154-gemini";

bool keyChar(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
}

const char* frameError(ws::FrameReader::Error error)
{
    switch (error) {
        case ws::FrameReader::Error::Masked:
            return "masked";
        case ws::FrameReader::Error::Reserved:
            return "reserved bits";
        case ws::FrameReader::Error::UnknownOpcode:
            return "opcode";
        case ws::FrameReader::Error::BadControl:
            return "control frame";
        case ws::FrameReader::Error::BadContinuation:
            return "continuation";
        case ws::FrameReader::Error::TooLarge:
            return "message too large";
        case ws::FrameReader::Error::BadClose:
            return "close frame";
        case ws::FrameReader::Error::Closed:
            return "data after close";
        default:
            return "stopped";
    }
}

}  // namespace

void redactKeys(char* text)
{
    for (char* p = text; *p; ++p) {
        if (std::strncmp(p, "AIza", 4) != 0) continue;
        char* end = p + 4;
        while (*end && keyChar(*end)) ++end;
        const std::size_t tail = std::strlen(end);
        std::memmove(p + 3, end, tail + 1);
        std::memcpy(p, "***", 3);
        p += 2;
    }
}

/* -------------------------------- UI side --------------------------------- */

LiveLink::LiveLink(Network& network, SessionIo& io, SampleRing& ring, RouteCache& cache)
    : _network(network),
      _io(io),
      _ring(ring),
      _parser(*this),
      _frames(*this),
      _cache(cache),
      _commands(kCommandQueue, sizeof(Command)),
      _events(kEventQueue, sizeof(LiveEvent)),
      _tools(3, sizeof(ToolRequest))
{
}

LiveLink::~LiveLink()
{
    join();
}

bool LiveLink::start(const Memory& memory, const char* key, const char* model, const char* backup_key,
                     const char* backup_key2, const RoutingOptions* options)
{
    if (_task.started()) return false;
    _memory         = memory;
    _send           = memory.send_buffer + ws::kMaxHeader;
    _keys[0]        = key;
    _keys[1]        = backup_key;
    _keys[2]        = backup_key2;
    _model          = model;
    _selected_model = model;
    _active_model   = model;
    if (options) _routing = *options;
    _finished = false;
    _quitting = false;
    if (!_commands.ok() || !_events.ok() || !_tools.ok()) return false;
    return _task.start("gemini_net", memory.stack_bytes, memory.priority, &LiveLink::entry, this);
}

void LiveLink::post(const Command& command)
{
    // The UI never has more than a few commands outstanding in one session.
    if (!_commands.send(&command, 0)) os::logLine("[gemini] command queue full");
}

void LiveLink::connect(uint32_t session)
{
    _commands.reset();
    _play_epoch     = kDropAudio;
    _wanted_session = session;
    post(Command());
}

void LiveLink::shutdown()
{
    if (!_task.started()) {
        _finished = true;
        return;
    }
    _wanted_session = 0;
    _quitting       = true;
    _commands.reset();
    post(Command());
}

void LiveLink::join()
{
    if (!_task.started()) return;
    if (!_finished) shutdown();
    _task.join();
}

void LiveLink::beginSpeech(uint32_t ring_epoch)
{
    Command command;
    command.type    = Command::BeginSpeech;
    command.session = _wanted_session;
    command.epoch   = ring_epoch;
    post(command);
}

void LiveLink::endSpeech()
{
    Command command;
    command.type    = Command::EndSpeech;
    command.session = _wanted_session;
    post(command);
}

void LiveLink::sendText(const char* text)
{
    Command command;
    command.type    = Command::Text;
    command.session = _wanted_session;
    std::strncpy(command.text, text, sizeof(command.text) - 1);
    post(command);
}

void LiveLink::sendToolResult(const ToolCall& call, const ToolResult& result)
{
    Command command;
    command.type    = Command::ToolResponse;
    command.session = _wanted_session;
    command.result  = result;
    std::strncpy(command.id, call.id, sizeof(command.id) - 1);
    std::strncpy(command.text, call.name, sizeof(command.text) - 1);
    post(command);
}

void LiveLink::releaseTool(const char* id)
{
    if (id && !id[0]) return;  // names no call; an empty id would mean all of them
    // Queued, not applied here: in order with the commands around it, so the
    // release at the end of one turn cannot clear a call of the next.
    Command command;
    command.type    = Command::ReleaseTool;
    command.session = _wanted_session;
    if (id) std::strncpy(command.id, id, sizeof(command.id) - 1);
    post(command);
}

/* -------------------------------- Link task ------------------------------- */

void LiveLink::run()
{
    // What to do is decided by _wanted_session and _quitting alone. The queue
    // only wakes this task: a session that is just ending may take a command
    // meant for its successor, and nothing must depend on that one arriving.
    while (!_quitting) {
        _busy                 = true;  // set before _wanted_session is read, see idle()
        const uint32_t wanted = _wanted_session;
        if (wanted == 0 || wanted == _session) {
            _busy = false;
            _commands.receive(&_command, 1000);
            continue;
        }
        _session = wanted;
        LiveEvent closed;
        closed.type = LiveEvent::Closed;
        RoutePlan plan(_cache, _selected_model, _keys, _routing);
        bool available = plan.first(os::nowMs(), _network.unixTime());
        closed.failure = plan.unavailable();
        while (available) {
            _model        = plan.route().model;
            _key_index    = plan.route().key;
            _active_model = _model;
            ++_route_revision;
            _limit               = LimitKind::Unknown;
            closed.failure       = runSession();
            const bool was_ready = _ready;
            closeLink(closed.failure == Failure::None);
            if (aborted()) break;
            available = plan.failed(closed.failure, _limit, was_ready, os::nowMs(), _network.unixTime());
        }
        _busy = false;
        if (!aborted()) emit(closed);
    }
    _finished = true;
}

Failure LiveLink::runSession()
{
    _ready = _speaking = _speech_ending = _heard_audio = false;
    std::memset(_pending_tool_ids, 0, sizeof(_pending_tool_ids));
    _closed_by     = Failure::None;
    _stream_failed = false;
    _parser.reset();
    _frames.reset();

    emitStage(Stage::Network);
    Failure failure = _network.up([this] { return aborted(); });
    if (failure != Failure::None || aborted()) return failure;

    emitStage(Stage::Clock);
    for (int waited = 0; !_network.timeReady(); waited += 100) {
        if (aborted()) return Failure::None;
        if (waited >= kClockTimeoutMs) return Failure::NoTime;
        os::sleepMs(100);
    }

    emitStage(Stage::Tls);
    failure = openLink();
    if (failure != Failure::None || aborted()) return failure;

    emitStage(Stage::Setup);
    if (setupLength(_model) == 0) return Failure::Model;
    if (!sendSetup()) return Failure::ConnectionLost;
    return exchange();
}

Failure LiveLink::openLink()
{
    ++_handshakes;
    const uint32_t started = os::nowMs();
    const Failure failure  = _io.open(kLiveHost, kPort, kConnectTimeoutMs);
    if (failure != Failure::None) {
        os::logLine("[gemini] tls failed: %d", static_cast<int>(failure));
        return failure;
    }
    _open = true;
    if (aborted()) return Failure::None;
    const Failure upgraded = upgrade();
    if (upgraded == Failure::None) os::logLine("[gemini] connected in %u ms", (unsigned)(os::nowMs() - started));
    return upgraded;
}

Failure LiveLink::upgrade()
{
    uint8_t nonce[16];
    os::randomBytes(nonce, sizeof(nonce));
    ws::HandshakeKey handshake;
    ws::makeHandshakeKey(nonce, handshake);

    // The key goes into a header, so it never becomes part of a URL, and the
    // request is wiped as soon as it is written: it is never logged.
    char header[24 + 128 + 1];
    std::snprintf(header, sizeof(header), "x-goog-api-key: %s", _keys[_key_index] ? _keys[_key_index] : "");
    auto* request            = reinterpret_cast<char*>(_send);
    const std::size_t length = ws::buildUpgradeRequest(request, kMessageBufferSize, kLiveHost, kLivePath,
                                                       handshake.key, kUserAgent, header);
    wipeMemory(header, sizeof(header));
    const bool written = length > 0 && _io.write(_send, length, kIoTimeoutMs);
    wipeMemory(request, kMessageBufferSize);
    if (!written) return length ? Failure::NoInternet : Failure::NoMemory;

    ws::UpgradeReader reader(handshake.accept);
    const uint32_t started = os::nowMs();
    while (reader.state() == ws::UpgradeReader::State::Incomplete) {
        if (aborted()) return Failure::None;
        if (os::nowMs() - started > static_cast<uint32_t>(kUpgradeTimeoutMs)) return Failure::Server;
        const int count = _io.read(_memory.receive_buffer, kReceiveBufferSize, 100);
        if (count < 0) return Failure::NoInternet;
        if (count == 0) continue;
        std::size_t used = 0;
        reader.feed(_memory.receive_buffer, static_cast<std::size_t>(count), used);
        if (reader.state() == ws::UpgradeReader::State::Accepted && used < static_cast<std::size_t>(count)) {
            const Failure early = receive(_memory.receive_buffer + used, static_cast<std::size_t>(count) - used);
            if (early != Failure::None) return early;
        }
    }
    switch (reader.state()) {
        case ws::UpgradeReader::State::Accepted:
            return Failure::None;
        case ws::UpgradeReader::State::Refused:
            os::logLine("[gemini] upgrade refused: http %d", reader.status());
            return classifyHttpStatus(reader.status());
        default:
            os::logLine("[gemini] upgrade answer invalid");
            return Failure::Protocol;
    }
}

bool LiveLink::sendSetup()
{
    // One message in several fragments: each passes through the send buffer, so
    // more tools cost flash but no RAM.
    const std::size_t total = setupLength(_model);
    std::size_t sent        = 0;
    while (sent < total) {
        const std::size_t length =
            copySetup(reinterpret_cast<char*>(_send), kMessageBufferSize, _model, sent);
        const uint8_t opcode = sent == 0 ? ws::kText : ws::kContinuation;
        sent += length;
        if (length == 0 || !sendFrame(opcode, sent == total, length)) return false;
    }
    return true;
}

bool LiveLink::sendFrame(uint8_t opcode, bool fin, std::size_t length)
{
    // The payload is at _send; the header goes right in front of it, so the
    // frame leaves in one write (one TLS record) and is masked in place.
    uint8_t mask[4];
    os::randomBytes(mask, sizeof(mask));
    uint8_t header[ws::kMaxHeader];
    const std::size_t header_length = ws::encodeHeader(header, opcode, fin, length, mask);
    uint8_t* frame                  = _send - header_length;
    std::memcpy(frame, header, header_length);
    ws::applyMask(_send, length, mask);
    return _io.write(frame, header_length + length, kIoTimeoutMs);
}

void LiveLink::closeLink(bool say_goodbye)
{
    if (_open) {
        if (say_goodbye && _ready) {
            _send[0] = 0x03;  // 1000, normal closure
            _send[1] = 0xE8;
            sendFrame(ws::kClose, true, 2);
        }
        _io.close();
    }
    _open  = false;
    _ready = false;
}

Failure LiveLink::exchange()
{
    const uint32_t started = os::nowMs();
    uint32_t link_checked  = started;
    while (!aborted()) {
        while (_commands.receive(&_command, 0)) {
            if (_command.session == _session && !execute(_command)) return Failure::ConnectionLost;
        }
        if (_speaking && !pumpSpeech()) return Failure::ConnectionLost;

        const int count = _io.read(_memory.receive_buffer, kReceiveBufferSize, _speaking ? 5 : 20);
        if (count < 0) return Failure::ConnectionLost;
        if (count > 0) {
            const Failure failure = receive(_memory.receive_buffer, static_cast<std::size_t>(count));
            if (failure != Failure::None) return failure;
        }

        const uint32_t now = os::nowMs();
        if (!_ready && now - started > static_cast<uint32_t>(kSetupTimeoutMs)) return Failure::Server;
        if (now - link_checked > static_cast<uint32_t>(kLinkCheckMs)) {
            link_checked = now;
            if (!_network.linkUp()) return Failure::ConnectionLost;
        }
    }
    return Failure::None;
}

Failure LiveLink::receive(const uint8_t* data, std::size_t length)
{
    const bool ok = _frames.feed(data, length);
    if (_closed_by != Failure::None) return _closed_by;
    if (_stream_failed) return Failure::ConnectionLost;  // a pong could not be sent
    if (aborted()) return Failure::None;
    if (!ok) {
        if (_frames.error() == ws::FrameReader::Error::Stopped) {
            os::logLine("[gemini] reply rejected: %s", _parser.formatRejected() ? "audio format" : "json");
        } else {
            os::logLine("[gemini] websocket error: %s", frameError(_frames.error()));
        }
        return Failure::Protocol;
    }
    return Failure::None;
}

bool LiveLink::execute(const Command& command)
{
    switch (command.type) {
        case Command::BeginSpeech:
            _speech_epoch  = command.epoch;
            _speaking      = true;
            _speech_ending = false;
            _heard_audio   = false;
            return sendMessage(kActivityStart);
        case Command::EndSpeech:
            _speech_ending = true;
            return true;
        case Command::Text:
            _heard_audio = false;
            return sendMessage(buildText(reinterpret_cast<char*>(_send), kMessageBufferSize, command.text));
        case Command::ToolResponse:
            _heard_audio = false;
            if (!sendMessage(buildToolResponse(reinterpret_cast<char*>(_send), kMessageBufferSize, command.id,
                                               command.text, command.result))) return false;
            forgetPendingTool(command.id);
            return true;
        case Command::ReleaseTool:
            if (command.id[0]) {
                forgetPendingTool(command.id);
            } else {
                std::memset(_pending_tool_ids, 0, sizeof(_pending_tool_ids));
            }
            return true;
        default:
            return true;
    }
}

bool LiveLink::pumpSpeech()
{
    int16_t* samples = _memory.speech_buffer;
    while (_ring.size() >= kSpeechChunkSamples || _speech_ending) {
        if (aborted()) return true;
        const int count = _ring.read(_speech_epoch, samples, kSpeechChunkSamples);
        if (count == SampleRing::kStale) {  // cancelled; the session is about to be closed
            _speaking = false;
            return true;
        }
        if (count == 0) break;
        if (!sendMessage(buildSpeech(reinterpret_cast<char*>(_send), kMessageBufferSize, samples,
                                     static_cast<std::size_t>(count)))) {
            return false;
        }
    }
    if (!_speech_ending) return true;

    _speaking = _speech_ending = false;
    if (!sendMessage(kActivityEnd)) return false;
    emit(LiveEvent::InputSent);
    return true;
}

bool LiveLink::sendMessage(const char* text)
{
    const std::size_t length = std::strlen(text);
    if (length >= kMessageBufferSize) return false;
    std::memcpy(_send, text, length);
    return sendMessage(length);
}

bool LiveLink::sendMessage(std::size_t length)
{
    return length > 0 && sendFrame(ws::kText, true, length);
}

/* ----------------------------- WebSocket frames --------------------------- */

bool LiveLink::onMessageData(const uint8_t* data, std::size_t length)
{
    return _parser.feed(reinterpret_cast<const char*>(data), length);
}

bool LiveLink::onMessageEnd()
{
    // Every message of the Live API is one complete JSON object.
    return _parser.idle();
}

bool LiveLink::onPing(const uint8_t* data, std::size_t length)
{
    // The pong goes out of the send buffer; nothing else is using it while a
    // frame is being read on this task.
    std::memcpy(_send, data, length);
    if (!sendFrame(ws::kPong, true, length)) {
        _stream_failed = true;
        return false;
    }
    return true;
}

void LiveLink::onClose(int code, const char* reason)
{
    char text[124];
    std::snprintf(text, sizeof(text), "%s", reason);
    const Failure failure = classifyClose(code, text);
    if (failure == Failure::Quota) _limit = limitKind(text);
    // The text is only logged when it is needed to understand the code and
    // cannot be about the key; any key-like text is cut out even then.
    redactKeys(text);
    os::logLine("[gemini] server closed: code=%d %s", code,
                failure == Failure::Server || failure == Failure::Protocol ? text : "");
    wipeMemory(text, sizeof(text));
    _closed_by = failure;
}

/* ------------------------------ Server events ----------------------------- */

void LiveLink::emit(LiveEvent event)
{
    event.session = _session;
    while (!_events.send(&event, 50)) {
        if (aborted()) return;
    }
    _event_peak = std::max<unsigned>(_event_peak, _events.waiting());
}

void LiveLink::emit(LiveEvent::Type type)
{
    LiveEvent event;
    event.type = type;
    emit(event);
}

void LiveLink::emitTool(const ToolRequest& request)
{
    if (aborted()) return;
    while (!_tools.send(&request, 50)) {
        if (aborted()) return;
    }
    emit(LiveEvent::ToolPending);  // keeps its place among the other events
}

void LiveLink::emitStage(Stage stage)
{
    LiveEvent event;
    event.type  = LiveEvent::StageChanged;
    event.stage = stage;
    emit(event);
}

void LiveLink::emitText(LiveEvent::Type type, const char* text, std::size_t length)
{
    while (length) {
        LiveEvent event;
        event.type   = type;
        event.length = static_cast<uint8_t>(std::min(length, sizeof(event.text)));
        std::memcpy(event.text, text, event.length);
        emit(event);
        text += event.length;
        length -= event.length;
    }
}

void LiveLink::onSetupComplete()
{
    _ready = true;
    emit(LiveEvent::Ready);
}

void LiveLink::onAudio(const int16_t* samples, std::size_t count)
{
    // The UI stops pre-tool audio and switches to kHoldAudio. Waiting here
    // would deadlock: exchange() cannot execute its queued ToolResponse until
    // this parser callback returns. Anything arriving before the result was
    // sent cannot confirm the tool's outcome, so discard it instead.
    if (hasPendingTools()) return;
    if (!_heard_audio) {
        _heard_audio = true;
        emit(LiveEvent::FirstAudio);
    }
    while (count && !aborted()) {
        const uint32_t epoch = _play_epoch;
        if (epoch == kDropAudio) return;
        const int written = epoch == kHoldAudio ? 0 : _ring.write(epoch, samples, count);
        if (written == SampleRing::kStale) {
            if (epoch == _play_epoch) return;
            continue;
        }
        samples += written;
        count -= static_cast<std::size_t>(written);
        if (count) os::sleepMs(5);
    }
}

void LiveLink::onInputText(const char* text, std::size_t length)
{
    emitText(LiveEvent::InputText, text, length);
}

void LiveLink::onOutputText(const char* text, std::size_t length)
{
    if (hasPendingTools()) return;
    emitText(LiveEvent::OutputText, text, length);
}

bool LiveLink::rememberPendingTool(const char* id)
{
    if (!id[0]) return false;  // there is no valid response without an id
    for (const auto& pending : _pending_tool_ids) {
        if (std::strcmp(pending, id) == 0) return true;
    }
    for (auto& pending : _pending_tool_ids) {
        if (!pending[0]) {
            std::strncpy(pending, id, sizeof(pending) - 1);
            return true;
        }
    }
    return false;
}

void LiveLink::forgetPendingTool(const char* id)
{
    for (auto& pending : _pending_tool_ids) {
        if (std::strcmp(pending, id) == 0) pending[0] = '\0';
    }
}

bool LiveLink::hasPendingTools() const
{
    for (const auto& pending : _pending_tool_ids) {
        if (pending[0]) return true;
    }
    return false;
}

void LiveLink::onToolCall(const ToolCall& call)
{
    if (!rememberPendingTool(call.id)) {
        os::logLine("[gemini] tool barrier rejected");
        _closed_by = Failure::Protocol;
        return;
    }
    _heard_audio = false;
    ToolRequest request;
    request.session = _session;
    request.call    = call;
    emitTool(request);
}

void LiveLink::onToolCancel(const char* id)
{
    forgetPendingTool(id);
    ToolRequest request;
    request.session = _session;
    request.cancel  = true;
    std::strncpy(request.call.id, id, sizeof(request.call.id) - 1);
    emitTool(request);
}

void LiveLink::onTurnComplete(bool more_expected)
{
    LiveEvent event;
    event.type = LiveEvent::TurnComplete;
    event.more = more_expected;
    emit(event);
}

}  // namespace gemini
