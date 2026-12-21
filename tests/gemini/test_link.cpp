// Host tests for the parts of lib/gemini_core written for this board: the
// WebSocket codec, the Live link against a scripted fake server (large and
// fragmented messages, pings, closes, refused upgrades, the two-attempt
// budget, no replay after Ready), the resampler, the configuration store, the
// chat draft and the hashes. No network and no real key is involved; the keys
// below are made up.
#include "gemini/chat_draft.h"
#include "gemini/gemini_config.h"
#include "gemini/live_link.h"
#include "gemini/live_setup.h"
#include "gemini/provisioning.h"
#include "gemini/resampler.h"
#include "gemini/sha256.h"
#include "gemini/ws_codec.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace gemini;

extern std::mutex g_log_mutex;
extern std::string g_log;

static int g_checks = 0;
#define CHECK(condition)                                                       \
    do {                                                                       \
        ++g_checks;                                                            \
        if (!(condition)) {                                                    \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition); \
            std::exit(1);                                                      \
        }                                                                      \
    } while (0)

static const char* const kKey1 = "FAKEtestKEY-one-0000000000000000001";
static const char* const kKey2 = "FAKEtestKEY-two-0000000000000000002";
static const char* const kKey3 = "FAKEtestKEY-three-00000000000000003";

static std::string hex(const uint8_t* data, std::size_t length)
{
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    for (std::size_t i = 0; i < length; ++i) {
        out += kHex[data[i] >> 4];
        out += kHex[data[i] & 15];
    }
    return out;
}

/* --------------------------------- Hashes --------------------------------- */

static void testHashes()
{
    uint8_t digest[32];
    ws::sha1(reinterpret_cast<const uint8_t*>("abc"), 3, digest);
    CHECK(hex(digest, 20) == "a9993e364706816aba3e25717850c26c9cd0d89d");
    ws::sha1(nullptr, 0, digest);
    CHECK(hex(digest, 20) == "da39a3ee5e6b4b0d3255bfef95601890afd80709");
    const std::string two = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    ws::sha1(reinterpret_cast<const uint8_t*>(two.data()), two.size(), digest);
    CHECK(hex(digest, 20) == "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    const std::string million(1000000, 'a');
    ws::sha1(reinterpret_cast<const uint8_t*>(million.data()), million.size(), digest);
    CHECK(hex(digest, 20) == "34aa973cd4c4daa4f61eeb2bdbad27316534016f");

    sha256(reinterpret_cast<const uint8_t*>("abc"), 3, digest);
    CHECK(hex(digest, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha256(nullptr, 0, digest);
    CHECK(hex(digest, 32) == "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sha256(reinterpret_cast<const uint8_t*>(two.data()), two.size(), digest);
    CHECK(hex(digest, 32) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    sha256(reinterpret_cast<const uint8_t*>(million.data()), million.size(), digest);
    CHECK(hex(digest, 32) == "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    for (std::size_t length = 50; length < 70; ++length) {  // around the padding boundary
        const std::string text(length, 'x');
        char a[65], b[65];
        sha256Hex(text.c_str(), a);
        sha256(reinterpret_cast<const uint8_t*>(text.data()), text.size(), digest);
        std::snprintf(b, sizeof(b), "%s", hex(digest, 32).c_str());
        CHECK(std::strcmp(a, b) == 0);
    }

    char out[16];
    CHECK(ws::base64(reinterpret_cast<const uint8_t*>("foob"), 4, out, sizeof(out)) == 8 &&
          std::string(out) == "Zm9vYg==");
    CHECK(ws::base64(reinterpret_cast<const uint8_t*>("foobar"), 6, out, 8) == 0);  // no room for '\0'
}

/* ------------------------------- Handshake -------------------------------- */

static void testHandshake()
{
    // RFC 6455, section 1.3.
    const uint8_t nonce[16] = {'t', 'h', 'e', ' ', 's', 'a', 'm', 'p', 'l', 'e', ' ', 'n', 'o', 'n', 'c', 'e'};
    ws::HandshakeKey key;
    ws::makeHandshakeKey(nonce, key);
    CHECK(std::string(key.key) == "dGhlIHNhbXBsZSBub25jZQ==");
    CHECK(std::string(key.accept) == "s3pPLMBiTxaQ9kYGzzhZRbK+xOo=");

    char request[600];
    const std::size_t length =
        ws::buildUpgradeRequest(request, sizeof(request), "h.example", "/p", key.key, "ua", "x-goog-api-key: K");
    CHECK(length > 0 && std::strstr(request, "GET /p HTTP/1.1\r\nHost: h.example\r\n"));
    CHECK(std::strstr(request, "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"));
    CHECK(std::strstr(request, "\r\nx-goog-api-key: K\r\n\r\n") && request[length - 1] == '\n');
    char small[40] = "untouched";
    CHECK(ws::buildUpgradeRequest(small, sizeof(small), "h", "/p", key.key, "ua", "secret") == 0);
    CHECK(std::all_of(small, small + sizeof(small), [](char c) { return c == 0; }));  // nothing half-written stays

    auto answer = [&](const std::string& text, std::size_t piece, std::size_t* rest = nullptr) {
        ws::UpgradeReader reader(key.accept);
        std::size_t at = 0;
        while (at < text.size() && reader.state() == ws::UpgradeReader::State::Incomplete) {
            std::size_t used = 0;
            const std::size_t n = std::min(piece, text.size() - at);
            reader.feed(reinterpret_cast<const uint8_t*>(text.data() + at), n, used);
            at += used;
        }
        if (rest) *rest = text.size() - at;
        return std::make_pair(reader.state(), reader.status());
    };
    const std::string good = "HTTP/1.1 101 Switching Protocols\r\nupgrade: WebSocket\r\nConnection: keep-alive, Upgrade\r\n"
                             "Sec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n";
    for (std::size_t piece : {1u, 3u, 17u, 1000u}) {
        std::size_t rest = 99;
        CHECK(answer(good + "\x81\x02{}", piece, &rest).first == ws::UpgradeReader::State::Accepted && rest == 4);
    }
    using State = ws::UpgradeReader::State;
    CHECK(answer("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n", 5) == std::make_pair(State::Refused, 404));
    CHECK(answer("HTTP/1.1 429 Too Many Requests\r\n\r\n", 5).second == 429);
    CHECK(answer("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                 "Sec-WebSocket-Accept: AAAAAAAAAAAAAAAAAAAAAAAAAAA=\r\n\r\n",
                 7)
              .first == State::Invalid);
    CHECK(answer("HTTP/1.1 101 OK\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n",
                 7)
              .first == State::Invalid);  // no Upgrade header
    CHECK(answer("SSH-2.0-OpenSSH\r\n\r\n", 4).first == State::Invalid);
    CHECK(answer("HTTP/1.1 1O1 x\r\n\r\n", 4).first == State::Invalid);
    CHECK(answer("HTTP/1.1 101 x\r\n" + std::string(9000, 'a'), 512).first == State::Invalid);  // never ends
}

/* --------------------------------- Frames --------------------------------- */

static std::string serverFrame(uint8_t opcode, bool fin, const std::string& payload, bool masked = false,
                               uint8_t extra = 0)
{
    std::string out;
    out += static_cast<char>((fin ? 0x80 : 0) | extra | opcode);
    const uint8_t mask_bit = masked ? 0x80 : 0;
    if (payload.size() < 126) {
        out += static_cast<char>(mask_bit | payload.size());
    } else if (payload.size() <= 0xFFFF) {
        out += static_cast<char>(mask_bit | 126);
        out += static_cast<char>(payload.size() >> 8);
        out += static_cast<char>(payload.size() & 0xFF);
    } else {
        out += static_cast<char>(mask_bit | 127);
        for (int i = 7; i >= 0; --i) out += static_cast<char>(static_cast<uint64_t>(payload.size()) >> (8 * i));
    }
    if (masked) out += std::string("\x01\x02\x03\x04", 4);
    out += payload;  // (a masked test frame need not be decodable)
    return out;
}

struct FrameLog : ws::FrameListener {
    std::string data, events;
    std::vector<std::string> messages;
    bool stop_data = false;
    bool onMessageData(const uint8_t* bytes, std::size_t length) override
    {
        data.append(reinterpret_cast<const char*>(bytes), length);
        return !stop_data;
    }
    bool onMessageEnd() override
    {
        messages.push_back(data);
        data.clear();
        events += "end;";
        return true;
    }
    bool onPing(const uint8_t* bytes, std::size_t length) override
    {
        events += "ping:" + std::string(reinterpret_cast<const char*>(bytes), length) + ";";
        return true;
    }
    void onClose(int code, const char* reason) override
    {
        events += "close:" + std::to_string(code) + ":" + reason + ";";
    }
};

static ws::FrameReader::Error readFrames(const std::string& stream, FrameLog& log, std::size_t piece)
{
    ws::FrameReader reader(log);
    for (std::size_t at = 0; at < stream.size(); at += piece) {
        if (!reader.feed(reinterpret_cast<const uint8_t*>(stream.data() + at), std::min(piece, stream.size() - at))) {
            return reader.error();
        }
    }
    return reader.error();
}

static void testFrames()
{
    using Error = ws::FrameReader::Error;
    // Client headers: masked, with the three length forms.
    uint8_t header[ws::kMaxHeader];
    const uint8_t mask[4] = {1, 2, 3, 4};
    CHECK(ws::encodeHeader(header, ws::kText, true, 5, mask) == 6 && header[0] == 0x81 && header[1] == 0x85);
    CHECK(ws::encodeHeader(header, ws::kContinuation, false, 300, mask) == 8 && header[0] == 0x00 &&
          header[1] == (0x80 | 126) && header[2] == 1 && header[3] == 44);
    CHECK(ws::encodeHeader(header, ws::kBinary, true, 70000, mask) == 14 && header[1] == (0x80 | 127) &&
          header[7] == 1 && header[8] == 0x11 && header[9] == 0x70);
    uint8_t data[6] = {'H', 'e', 'l', 'l', 'o', '!'};
    ws::applyMask(data, 3, mask);
    ws::applyMask(data + 3, 3, mask, 3);  // in two parts, as it may be sent
    ws::applyMask(data, 6, mask);
    CHECK(std::memcmp(data, "Hello!", 6) == 0);

    // Fragmented text with a ping and a pong in between, any chunking.
    const std::string big(200000, 'x');
    const std::string stream = serverFrame(ws::kText, false, "{\"a\":") + serverFrame(ws::kPing, true, "p1") +
                               serverFrame(ws::kContinuation, false, big) + serverFrame(ws::kPong, true, "") +
                               serverFrame(ws::kContinuation, true, "1}") + serverFrame(ws::kText, true, "") +
                               serverFrame(ws::kClose, true, std::string("\x03\xF3", 2) + "quota");
    for (std::size_t piece : {1u, 2u, 7u, 125u, 4096u, 1u << 20}) {
        FrameLog log;
        CHECK(readFrames(stream, log, piece) == Error::None);
        CHECK(log.messages.size() == 2 && log.messages[0] == "{\"a\":" + big + "1}" && log.messages[1].empty());
        CHECK(log.events == "ping:p1;end;end;close:1011:quota;");
    }

    auto error = [](const std::string& stream) {
        FrameLog log;
        return readFrames(stream, log, 3);
    };
    CHECK(error(serverFrame(ws::kText, true, "{}", true)) == Error::Masked);
    CHECK(error(serverFrame(ws::kText, true, "{}", false, 0x40)) == Error::Reserved);
    CHECK(error(serverFrame(0x3, true, "")) == Error::UnknownOpcode);
    CHECK(error(serverFrame(0xB, true, "")) == Error::UnknownOpcode);
    CHECK(error(serverFrame(ws::kPing, false, "")) == Error::BadControl);
    CHECK(error(serverFrame(ws::kPing, true, std::string(126, 'p'))) == Error::BadControl);
    CHECK(error(serverFrame(ws::kContinuation, true, "x")) == Error::BadContinuation);
    CHECK(error(serverFrame(ws::kText, false, "x") + serverFrame(ws::kText, true, "y")) == Error::BadContinuation);
    CHECK(error(serverFrame(ws::kClose, true, "\x03")) == Error::BadClose);
    CHECK(error(serverFrame(ws::kClose, true, std::string("\x03\xED", 2))) == Error::BadClose);  // 1005 is never sent
    CHECK(error(serverFrame(ws::kClose, true, "") + serverFrame(ws::kText, true, "")) == Error::Closed);
    // Too large: as one frame, and as fragments that only add up to too much.
    CHECK(error(serverFrame(ws::kText, true, std::string(ws::FrameReader::kMaxMessage + 1, ' '))) == Error::TooLarge);
    const std::string half(ws::FrameReader::kMaxMessage / 2 + 1, ' ');
    CHECK(error(serverFrame(ws::kText, false, half) + serverFrame(ws::kContinuation, true, half)) == Error::TooLarge);
    std::string huge = serverFrame(ws::kText, true, "");
    huge[1]          = 127;
    huge += std::string("\x80\0\0\0\0\0\0\0", 8);
    CHECK(error(huge) == Error::TooLarge);
    FrameLog stopping;
    stopping.stop_data = true;
    CHECK(readFrames(serverFrame(ws::kText, true, "{}"), stopping, 1) == Error::Stopped);
}

/* ------------------------------- Fake server ------------------------------ */

struct FakeNetwork : Network {
    Failure failure = Failure::None;
    bool time_ok    = true;
    Failure up(const std::function<bool()>& stop) override
    {
        return failure;
    }
    bool linkUp() override
    {
        return true;
    }
    bool timeReady() override
    {
        return time_ok;
    }
    uint64_t unixTime() override
    {
        return 1798000000;  // 2026-12
    }
};

/// Speaks just enough WebSocket to stand in for the Live API. Configured by
/// the test before connect(); every hook runs on the link's task, under lock.
struct FakeServer : SessionIo {
    std::mutex mutex;
    // What it does
    Failure open_failure = Failure::None;
    int status           = 101;
    bool bad_accept      = false;
    bool ready           = true;  // answer the setup with setupComplete
    std::size_t chunk    = 1500;
    std::function<void(FakeServer&)> after_setup;
    std::function<void(FakeServer&, const std::string&)> on_message;
    // What it saw
    int opens = 0, closes = 0;
    std::vector<std::string> keys, models, messages, pongs, close_frames;
    std::vector<std::pair<uint8_t, bool>> frames;  // opcode and FIN of every data frame
    std::string request;
    bool unmasked_frame = false;
    // Per connection
    bool upgraded = false, dropped = false;
    std::string out, in, assembling;

    void send(const std::string& bytes)
    {
        out += bytes;
    }
    void sendText(const std::string& json)
    {
        out += serverFrame(ws::kText, true, json);
    }

    Failure open(const char* host, int port, int timeout_ms) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        ++opens;
        upgraded = dropped = false;
        out.clear();
        in.clear();
        assembling.clear();
        request.clear();
        if (std::strcmp(host, kLiveHost) != 0 || port != 443) return Failure::NoInternet;
        return open_failure;
    }
    bool write(const uint8_t* data, std::size_t length, int timeout_ms) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (!upgraded) {
            request.append(reinterpret_cast<const char*>(data), length);
            if (request.find("\r\n\r\n") == std::string::npos) return true;
            upgraded = true;
            answerUpgrade();
            return true;
        }
        in.append(reinterpret_cast<const char*>(data), length);
        parseClientFrames();
        return true;
    }
    int read(uint8_t* data, std::size_t capacity, int timeout_ms) override
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            if (!out.empty()) {
                const std::size_t n = std::min({capacity, chunk, out.size()});
                std::memcpy(data, out.data(), n);
                out.erase(0, n);
                return static_cast<int>(n);
            }
            if (dropped) return -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(timeout_ms, 2)));
        return 0;
    }
    void close() override
    {
        std::lock_guard<std::mutex> lock(mutex);
        ++closes;
    }

    static std::string header(const std::string& request, const char* name)
    {
        const std::size_t at = request.find(std::string("\r\n") + name + ": ");
        if (at == std::string::npos) return "";
        const std::size_t start = at + 4 + std::strlen(name);
        return request.substr(start, request.find("\r\n", start) - start);
    }
    void answerUpgrade()
    {
        keys.push_back(header(request, "x-goog-api-key"));
        if (status != 101) {
            out += "HTTP/1.1 " + std::to_string(status) + " Nope\r\nContent-Length: 0\r\n\r\n";
            return;
        }
        // The real accept value, computed independently of makeHandshakeKey.
        const std::string text = header(request, "Sec-WebSocket-Key") + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
        uint8_t digest[20];
        ws::sha1(reinterpret_cast<const uint8_t*>(text.data()), text.size(), digest);
        char accept[32];
        ws::base64(digest, sizeof(digest), accept, sizeof(accept));
        if (bad_accept) accept[0] = accept[0] == 'A' ? 'B' : 'A';
        out += std::string("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n") +
               "Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
    }
    void parseClientFrames()
    {
        while (in.size() >= 2) {
            const auto b0 = static_cast<uint8_t>(in[0]), b1 = static_cast<uint8_t>(in[1]);
            std::size_t at     = 2;
            uint64_t length    = b1 & 0x7F;
            if (length == 126) {
                if (in.size() < 4) return;
                length = static_cast<uint8_t>(in[2]) << 8 | static_cast<uint8_t>(in[3]);
                at     = 4;
            } else if (length == 127) {
                if (in.size() < 10) return;
                length = 0;
                for (int i = 0; i < 8; ++i) length = length << 8 | static_cast<uint8_t>(in[2 + i]);
                at = 10;
            }
            if (!(b1 & 0x80)) unmasked_frame = true;
            if (in.size() < at + 4 + length) return;
            const std::string mask = in.substr(at, 4);
            std::string payload    = in.substr(at + 4, length);
            for (std::size_t i = 0; i < payload.size(); ++i) payload[i] ^= mask[i & 3];
            in.erase(0, at + 4 + length);
            const uint8_t opcode = b0 & 0x0F;
            const bool fin       = b0 & 0x80;
            if (opcode == ws::kPong) {
                pongs.push_back(payload);
            } else if (opcode == ws::kClose) {
                close_frames.push_back(payload);
            } else {
                frames.emplace_back(opcode, fin);
                assembling += payload;
                if (fin) {
                    messages.push_back(assembling);
                    handleMessage(assembling);
                    assembling.clear();
                }
            }
        }
    }
    void handleMessage(const std::string& message)
    {
        if (message.compare(0, 9, "{\"setup\":") == 0) {
            const std::size_t at = message.find("\"models/");
            models.push_back(message.substr(at + 8, message.find('"', at + 8) - at - 8));
            if (ready) sendText("{\"setupComplete\":{}}");
            if (after_setup) after_setup(*this);
        } else if (on_message) {
            on_message(*this, message);
        }
    }
};

static std::string closePayload(int code, const std::string& reason)
{
    return std::string(1, static_cast<char>(code >> 8)) + std::string(1, static_cast<char>(code & 0xFF)) + reason;
}

static std::string base64Audio(const std::vector<int16_t>& samples)
{
    std::vector<char> text(samples.size() * 3 + 16);
    const std::size_t length = ws::base64(reinterpret_cast<const uint8_t*>(samples.data()), samples.size() * 2,
                                          text.data(), text.size());
    return std::string(text.data(), length);
}

/// One LiveLink with everything it needs, talking to a FakeServer.
struct Rig {
    FakeNetwork network;
    FakeServer server;
    std::vector<int16_t> storage = std::vector<int16_t>(48000);
    SampleRing ring;
    RouteCache cache;
    std::vector<uint8_t> send = std::vector<uint8_t>(ws::kMaxHeader + kMessageBufferSize);
    std::vector<uint8_t> receive = std::vector<uint8_t>(LiveLink::kReceiveBufferSize);
    std::vector<int16_t> speech = std::vector<int16_t>(kSpeechChunkSamples);
    LiveLink link{network, server, ring, cache};
    std::vector<LiveEvent> events;
    uint32_t session = 0;

    Rig(const char* model = kDefaultModel, RoutingOptions options = RoutingOptions(), const char* key2 = kKey2,
        const char* key3 = kKey3)
    {
        ring.attach(storage.data(), storage.size());
        LiveLink::Memory memory{send.data(), receive.data(), speech.data(), 12288, 2};
        CHECK(link.start(memory, kKey1, model, key2, key3, &options));
    }
    ~Rig()
    {
        link.shutdown();
        link.join();
    }
    /// Connects and collects events until Ready or Closed.
    LiveEvent connect(int timeout_ms = 5000)
    {
        link.connect(++session);
        return until({LiveEvent::Ready, LiveEvent::Closed}, timeout_ms);
    }
    LiveEvent until(std::vector<LiveEvent::Type> types, int timeout_ms = 5000)
    {
        const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (std::chrono::steady_clock::now() < end) {
            LiveEvent event;
            while (link.nextEvent(event)) {
                events.push_back(event);
                if (std::find(types.begin(), types.end(), event.type) != types.end()) return event;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        CHECK(!"timed out waiting for an event");
        return LiveEvent();
    }
    int count(LiveEvent::Type type) const
    {
        return static_cast<int>(std::count_if(events.begin(), events.end(), [type](const LiveEvent& e) {
            return e.type == type;
        }));
    }
    template <typename T>
    T locked(const std::function<T(FakeServer&)>& read)
    {
        std::lock_guard<std::mutex> lock(server.mutex);
        return read(server);
    }
};

/* ------------------------------- Live link -------------------------------- */

static void testLinkSetup()
{
    Rig rig;
    const LiveEvent ready = rig.connect();
    CHECK(ready.type == LiveEvent::Ready && ready.session == rig.session);
    std::vector<Stage> stages;
    for (const auto& e : rig.events)
        if (e.type == LiveEvent::StageChanged) stages.push_back(e.stage);
    CHECK((stages == std::vector<Stage>{Stage::Network, Stage::Clock, Stage::Tls, Stage::Setup}));

    std::lock_guard<std::mutex> lock(rig.server.mutex);
    const FakeServer& s = rig.server;
    CHECK(s.opens == 1 && rig.link.handshakes() == 1 && s.keys == std::vector<std::string>{kKey1});
    CHECK(s.request.compare(0, std::strlen(kLivePath) + 4, std::string("GET ") + kLivePath) == 0);
    CHECK(s.request.find(std::string("\r\nHost: ") + kLiveHost + "\r\n") != std::string::npos);
    CHECK(s.request.find("?key=") == std::string::npos);  // never in the URL
    CHECK(!s.unmasked_frame);
    // The setup message arrives whole, in fragments: TEXT, then CONTINUATION, FIN on the last.
    std::string expected;
    std::vector<char> part(kMessageBufferSize);
    while (const std::size_t n = copySetup(part.data(), part.size(), kDefaultModel, expected.size())) {
        expected.append(part.data(), n);
    }
    CHECK(s.messages.size() == 1 && s.messages[0] == expected && s.models == std::vector<std::string>{kDefaultModel});
    CHECK(s.frames.size() == (expected.size() + kMessageBufferSize - 1) / kMessageBufferSize && s.frames.size() >= 2);
    for (std::size_t i = 0; i < s.frames.size(); ++i) {
        CHECK(s.frames[i].first == (i == 0 ? ws::kText : ws::kContinuation));
        CHECK(s.frames[i].second == (i + 1 == s.frames.size()));
    }
}

static void testLinkLargeAudio()
{
    // About 4 s of reply audio in one message, far more than the old 15 KB
    // frame limit: fragmented, with a ping in the middle, read in odd chunks.
    std::vector<int16_t> sent(96000);
    for (std::size_t i = 0; i < sent.size(); ++i) sent[i] = static_cast<int16_t>((i * 2654435761u) >> 16);
    const std::string data = base64Audio(sent);
    const std::string json = R"({"serverContent":{"modelTurn":{"parts":[{"inlineData":{"mimeType":"audio/pcm;rate=24000","data":")" +
                             data + R"("}}]}}})";
    CHECK(json.size() > 250000);

    Rig rig;
    rig.server.chunk       = 1777;
    rig.server.on_message = [json](FakeServer& s, const std::string&) {
        const std::size_t third = json.size() / 3;
        s.send(serverFrame(ws::kText, false, json.substr(0, third)));
        s.send(serverFrame(ws::kPing, true, "keepalive"));
        s.send(serverFrame(ws::kContinuation, false, json.substr(third, third)));
        s.send(serverFrame(ws::kContinuation, true, json.substr(2 * third)));
        s.sendText(R"({"serverContent":{"turnComplete":true}})");
    };
    CHECK(rig.connect().type == LiveEvent::Ready);
    const uint32_t epoch = rig.ring.restart();
    rig.link.playTo(epoch);  // connect() drops audio until the conversation says where it goes
    rig.link.sendText("说点什么");

    // Play it back as the speaker would: the ring is much smaller than the
    // message, so the link has to wait for room instead of dropping audio.
    std::vector<int16_t> heard;
    std::vector<int16_t> chunk(512);
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (heard.size() < sent.size() && std::chrono::steady_clock::now() < end) {
        const int n = rig.ring.read(epoch, chunk.data(), chunk.size());
        CHECK(n >= 0);
        heard.insert(heard.end(), chunk.begin(), chunk.begin() + n);
        if (n == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    if (heard != sent) std::printf("  heard %u of %u samples\n", (unsigned)heard.size(), (unsigned)sent.size());
    CHECK(heard == sent);
    CHECK(rig.until({LiveEvent::TurnComplete}).type == LiveEvent::TurnComplete);
    CHECK(rig.count(LiveEvent::FirstAudio) == 1 && rig.count(LiveEvent::Closed) == 0);
    CHECK(rig.locked<std::vector<std::string>>([](FakeServer& s) { return s.pongs; }) ==
          std::vector<std::string>{"keepalive"});
}

static void testLinkRejects()
{
    struct Case {
        const char* name;
        std::function<void(FakeServer&)> setup;
        Failure expected;
    };
    const std::vector<Case> cases = {
        {"certificate", [](FakeServer& s) { s.open_failure = Failure::Certificate; }, Failure::Certificate},
        {"no internet", [](FakeServer& s) { s.open_failure = Failure::NoInternet; }, Failure::NoInternet},
        {"http 404", [](FakeServer& s) { s.status = 404; }, Failure::Model},
        {"http 403", [](FakeServer& s) { s.status = 403; }, Failure::AccessDenied},
        {"http 500", [](FakeServer& s) { s.status = 500; }, Failure::Server},
        {"bad accept", [](FakeServer& s) { s.bad_accept = true; }, Failure::Protocol},
        {"masked frame",
         [](FakeServer& s) { s.after_setup = [](FakeServer& f) { f.send(serverFrame(ws::kText, true, "{}", true)); }; },
         Failure::Protocol},
        {"wrong audio rate",
         [](FakeServer& s) {
             s.after_setup = [](FakeServer& f) {
                 f.sendText(R"({"serverContent":{"modelTurn":{"parts":[{"inlineData":{"mimeType":"audio/pcm;rate=16000","data":"AAAA"}}]}}})");
             };
         },
         Failure::Protocol},
        {"message ends inside JSON",
         [](FakeServer& s) { s.after_setup = [](FakeServer& f) { f.sendText(R"({"serverContent":{)"); }; },
         Failure::Protocol},
        {"not JSON", [](FakeServer& s) { s.after_setup = [](FakeServer& f) { f.sendText("hello"); }; },
         Failure::Protocol},
        {"too large",
         [](FakeServer& s) {
             s.after_setup = [](FakeServer& f) {
                 f.send(serverFrame(ws::kText, true, std::string(ws::FrameReader::kMaxMessage + 10, ' ')));
             };
         },
         Failure::Protocol},
        {"dropped", [](FakeServer& s) { s.after_setup = [](FakeServer& f) { f.dropped = true; }; },
         Failure::ConnectionLost},
        {"closed 1011",
         [](FakeServer& s) {
             s.after_setup = [](FakeServer& f) { f.send(serverFrame(ws::kClose, true, closePayload(1011, "Internal error"))); };
         },
         Failure::Server},
        {"closed 1007",
         [](FakeServer& s) {
             s.after_setup = [](FakeServer& f) {
                 f.send(serverFrame(ws::kClose, true, closePayload(1007, "Invalid JSON payload received.")));
             };
         },
         Failure::Protocol},
        {"session ended",
         [](FakeServer& s) {
             s.after_setup = [](FakeServer& f) { f.send(serverFrame(ws::kClose, true, closePayload(1000, ""))); };
         },
         Failure::SessionEnded},
    };
    for (const Case& c : cases) {
        Rig rig;
        c.setup(rig.server);
        LiveEvent event = rig.connect();
        if (event.type == LiveEvent::Ready) event = rig.until({LiveEvent::Closed});
        if (event.failure != c.expected) std::printf("  case %s: failure %d\n", c.name, (int)event.failure);
        CHECK(event.type == LiveEvent::Closed && event.failure == c.expected);
        // None of these may lead to a second connection.
        CHECK(rig.link.handshakes() == 1);
        CHECK(rig.locked<int>([](FakeServer& s) { return s.opens; }) == 1);
    }

    Rig no_time;
    no_time.network.time_ok = false;
    const auto started = std::chrono::steady_clock::now();
    CHECK(no_time.connect(15000).failure == Failure::NoTime);
    CHECK(std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(LiveLink::kClockTimeoutMs));
    CHECK(no_time.link.handshakes() == 0);
}

static void testLinkBudget()
{
    // A rejected key: the next key, once. Never a third handshake.
    {
        Rig rig;
        rig.server.after_setup = [](FakeServer& f) {
            f.send(serverFrame(ws::kClose, true, closePayload(1007, "API key not valid. Please pass a valid API key.")));
        };
        rig.server.ready = false;
        const LiveEvent closed = rig.connect();
        CHECK(closed.type == LiveEvent::Closed && closed.failure == Failure::KeyRejected);
        CHECK(rig.link.handshakes() == 2);
        CHECK((rig.locked<std::vector<std::string>>([](FakeServer& s) { return s.keys; }) ==
               std::vector<std::string>{kKey1, kKey2}));
        // Both keys are now known to be bad: the next connection uses the third.
        rig.server.after_setup = nullptr;
        rig.server.ready       = true;
        CHECK(rig.connect().type == LiveEvent::Ready);
        CHECK(rig.locked<std::string>([](FakeServer& s) { return s.keys.back(); }) == kKey3);
    }
    // Quota in automatic mode: the other model, once, with the same key.
    {
        RoutingOptions options;
        options.automatic         = true;
        options.allow_three_eight = true;
        Rig rig(kDefaultModel, options);
        rig.server.ready       = false;
        rig.server.after_setup = [](FakeServer& f) {
            f.send(serverFrame(ws::kClose, true, closePayload(1011, "You exceeded your current quota, requests per minute")));
        };
        const LiveEvent closed = rig.connect();
        CHECK(closed.failure == Failure::Quota && rig.link.handshakes() == 2);
        CHECK((rig.locked<std::vector<std::string>>([](FakeServer& s) { return s.models; }) ==
               std::vector<std::string>{"gemini-4-live", "gemini-3.8-live"}));
        CHECK((rig.locked<std::vector<std::string>>([](FakeServer& s) { return s.keys; }) ==
               std::vector<std::string>{kKey1, kKey1}));
        // Both are cooling down now (per project group and model): no handshake at all.
        rig.events.clear();
        CHECK(rig.connect().failure == Failure::Quota && rig.link.handshakes() == 2);
    }
    // Quota with a manually chosen model: no other model is tried.
    {
        Rig rig("gemini-live-1");
        rig.server.ready       = false;
        rig.server.after_setup = [](FakeServer& f) {
            f.send(serverFrame(ws::kClose, true, closePayload(1011, "RESOURCE_EXHAUSTED")));
        };
        CHECK(rig.connect().failure == Failure::Quota && rig.link.handshakes() == 1);
    }
    // After Ready: no retry, no other key or model, nothing sent again.
    {
        RoutingOptions options;
        options.automatic         = true;
        options.allow_three_eight = true;
        Rig rig(kDefaultModel, options);
        rig.server.on_message = [](FakeServer& f, const std::string& message) {
            if (message.find("clientContent") != std::string::npos) {
                f.send(serverFrame(ws::kClose, true, closePayload(1011, "You exceeded your current quota")));
            }
        };
        CHECK(rig.connect().type == LiveEvent::Ready);
        rig.link.sendText("你好");
        const LiveEvent closed = rig.until({LiveEvent::Closed});
        CHECK(closed.failure == Failure::Quota && rig.link.handshakes() == 1);
        // A new connection (the user's next action) does not repeat the question.
        rig.server.on_message = nullptr;
        rig.events.clear();
        rig.connect();
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const auto messages = rig.locked<std::vector<std::string>>([](FakeServer& s) { return s.messages; });
        CHECK(std::count_if(messages.begin(), messages.end(), [](const std::string& m) {
                  return m.find("clientContent") != std::string::npos;
              }) == 1);
    }
    // One key only: a rejected key is not tried again within the connection.
    {
        Rig rig(kDefaultModel, RoutingOptions(), nullptr, nullptr);
        rig.server.ready       = false;
        rig.server.after_setup = [](FakeServer& f) {
            f.send(serverFrame(ws::kClose, true, closePayload(1007, "API key not valid.")));
        };
        CHECK(rig.connect().failure == Failure::KeyRejected && rig.link.handshakes() == 1);
        rig.events.clear();
        CHECK(rig.connect().failure == Failure::KeyRejected && rig.link.handshakes() == 1);
    }
}

static void testLinkSpeech()
{
    Rig rig;
    CHECK(rig.connect().type == LiveEvent::Ready);
    const uint32_t epoch = rig.ring.restart();
    rig.link.beginSpeech(epoch);
    std::vector<int16_t> samples(kSpeechChunkSamples * 2 + 100, 1000);
    CHECK(rig.ring.write(epoch, samples.data(), samples.size()) == static_cast<int>(samples.size()));
    rig.link.endSpeech();
    CHECK(rig.until({LiveEvent::InputSent}).type == LiveEvent::InputSent);
    const auto messages = rig.locked<std::vector<std::string>>([](FakeServer& s) { return s.messages; });
    CHECK(messages.size() == 1 + 1 + 3 + 1);  // setup, activityStart, three chunks, activityEnd
    CHECK(messages[1] == kActivityStart && messages.back() == kActivityEnd);
    CHECK(messages[2].find("audio/pcm;rate=16000") != std::string::npos);

    // A tool result goes out as one message, and the reply's ping is answered.
    ToolCall call;
    std::strcpy(call.id, "c1");
    std::strcpy(call.name, "get_status");
    ToolResult result;
    result.set("brightness", 60);
    rig.server.on_message = [](FakeServer& f, const std::string&) { f.send(serverFrame(ws::kPing, true, "")); };
    rig.link.sendToolResult(call, result);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(rig.locked<std::size_t>([](FakeServer& s) { return s.pongs.size(); }) == 1);
    const std::string last = rig.locked<std::string>([](FakeServer& s) { return s.messages.back(); });
    CHECK(last.find("\"toolResponse\"") != std::string::npos && last.find("\"brightness\":60") != std::string::npos);

    // Leaving says goodbye with a normal close.
    rig.link.disconnect();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    CHECK(rig.locked<std::vector<std::string>>([](FakeServer& s) { return s.close_frames; }) ==
          std::vector<std::string>{std::string("\x03\xE8", 2)});
    CHECK(rig.link.idle());
}

static void testLinkToolAudioBarrier()
{
    // A recommendation may speak before open_app, then already have more
    // audio in flight when the UI pauses playback for the tool. That audio
    // must not block the network thread from sending the queued tool result.
    const std::vector<int16_t> prelude(24, 111);
    const std::vector<int16_t> stale(24, 222);
    const std::vector<int16_t> confirmed(24, 333);
    auto audio = [](const std::vector<int16_t>& samples) {
        return R"({"serverContent":{"modelTurn":{"parts":[{"inlineData":{"mimeType":"audio/pcm;rate=24000","data":")" +
               base64Audio(samples) + R"("}}]}}})";
    };
    Rig rig;
    rig.server.on_message = [&](FakeServer& s, const std::string& message) {
        if (message.find("\"toolResponse\"") != std::string::npos) {
            s.sendText(audio(confirmed));
            s.sendText(R"({"serverContent":{"turnComplete":true}})");
        } else {
            s.sendText(audio(prelude));
            s.sendText(R"({"toolCall":{"functionCalls":[{"id":"music-1","name":"open_app","args":{"app":"Music","query":"Yellow Coldplay"}}]}})");
        }
    };
    CHECK(rig.connect().type == LiveEvent::Ready);
    rig.link.playTo(rig.ring.restart());
    rig.link.sendText("recommend and play a song");
    CHECK(rig.until({LiveEvent::FirstAudio}).type == LiveEvent::FirstAudio);
    CHECK(rig.until({LiveEvent::ToolPending}).type == LiveEvent::ToolPending);
    ToolRequest request;
    CHECK(rig.link.nextTool(request) && std::string(request.call.id) == "music-1");

    // Same pause/clear sequence as Conversation::handleTool().
    rig.link.playTo(LinkPort::kHoldAudio);
    const uint32_t after_tool = rig.ring.restart();
    {
        std::lock_guard<std::mutex> lock(rig.server.mutex);
        rig.server.sendText(audio(stale));
        rig.server.sendText(R"({"serverContent":{"outputTranscription":{"text":"unconfirmed"}}})");
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!rig.locked<bool>([](FakeServer& s) { return s.out.empty(); }) &&
           std::chrono::steady_clock::now() < end) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    ToolResult result;
    rig.link.sendToolResult(request.call, result);
    CHECK(rig.until({LiveEvent::FirstAudio}, 1000).type == LiveEvent::FirstAudio);
    rig.link.playTo(after_tool);
    CHECK(rig.until({LiveEvent::TurnComplete}, 1000).type == LiveEvent::TurnComplete);
    std::vector<int16_t> heard(confirmed.size() + stale.size());
    const int count = rig.ring.read(after_tool, heard.data(), heard.size());
    CHECK(count == static_cast<int>(confirmed.size()));
    heard.resize(static_cast<std::size_t>(count));
    CHECK(heard == confirmed);
    CHECK(rig.count(LiveEvent::FirstAudio) == 2 && rig.count(LiveEvent::OutputText) == 0);
    CHECK(rig.count(LiveEvent::Closed) == 0 && rig.link.handshakes() == 1);
}

static void testLinkToolRelease()
{
    // Calls the app will never answer: once released, the barrier no longer
    // drops reply audio, and no response is sent for them.
    const std::vector<int16_t> reply(24, 444);
    Rig rig;
    rig.server.on_message = [&](FakeServer& s, const std::string& message) {
        if (message.find("call-one") != std::string::npos) {
            s.sendText(R"({"toolCall":{"functionCalls":[{"id":"late-1","name":"get_status","args":{}}]}})");
        } else if (message.find("call-two") != std::string::npos) {
            s.sendText(R"({"toolCall":{"functionCalls":[{"id":"late-2","name":"get_status","args":{}},)"
                       R"({"id":"late-3","name":"get_status","args":{}}]}})");
        } else if (message.find("speak") != std::string::npos) {
            s.sendText(R"({"serverContent":{"modelTurn":{"parts":[{"inlineData":{"mimeType":"audio/pcm;rate=24000","data":")" +
                       base64Audio(reply) + R"("}}]}}})");
            s.sendText(R"({"serverContent":{"turnComplete":true}})");
        }
    };
    CHECK(rig.connect().type == LiveEvent::Ready);
    auto heardReply = [&](const char* call, const char* release, int calls) {
        const uint32_t epoch = rig.ring.restart();
        rig.link.playTo(epoch);
        rig.link.sendText(call);
        for (int i = 0; i < calls; ++i) {
            CHECK(rig.until({LiveEvent::ToolPending}).type == LiveEvent::ToolPending);
            ToolRequest request;
            CHECK(rig.link.nextTool(request) && std::string(request.call.id).rfind("late-", 0) == 0);
        }
        rig.link.releaseTool(release);
        rig.link.sendText("speak");  // queued after the release, so its reply is too
        CHECK(rig.until({LiveEvent::FirstAudio}, 1000).type == LiveEvent::FirstAudio);
        CHECK(rig.until({LiveEvent::TurnComplete}, 1000).type == LiveEvent::TurnComplete);
        std::vector<int16_t> heard(reply.size() * 2);
        const int count = rig.ring.read(epoch, heard.data(), heard.size());
        heard.resize(count > 0 ? static_cast<std::size_t>(count) : 0);
        return heard == reply;
    };
    CHECK(heardReply("call-one", "late-1", 1));
    CHECK(heardReply("call-two", nullptr, 2));  // every call still open at once
    CHECK(rig.locked<bool>([](FakeServer& s) {
        return std::none_of(s.messages.begin(), s.messages.end(),
                            [](const std::string& m) { return m.find("\"toolResponse\"") != std::string::npos; });
    }));
    CHECK(rig.count(LiveEvent::Closed) == 0 && rig.link.handshakes() == 1);
}

static void testLinkLog()
{
    // A close reason that echoes a key must not reach the log.
    {
        Rig rig;
        rig.server.after_setup = [](FakeServer& f) {
            f.send(serverFrame(ws::kClose, true, closePayload(1011, "internal error for AIzaSyFAKE0123456789_abcdefghijk")));
        };
        CHECK(rig.connect().type == LiveEvent::Ready);
        CHECK(rig.until({LiveEvent::Closed}).failure == Failure::Server);
    }
    char text[] = "a AIzaSyFAKE_1-2 b AIza";
    redactKeys(text);
    CHECK(std::string(text) == "a *** b ***");

    std::lock_guard<std::mutex> lock(g_log_mutex);
    CHECK(!g_log.empty() && g_log.find("server closed: code=1011 internal error for ***") != std::string::npos);
    for (const char* secret : {kKey1, kKey2, kKey3, "AIzaSyFAKE0123456789", "x-goog-api-key"}) {
        CHECK(g_log.find(secret) == std::string::npos);
    }
}

/* ------------------------------- Resampler -------------------------------- */

static void testResampler()
{
    Resampler24To16 resampler;
    auto run = [&](const std::vector<int16_t>& in, std::size_t piece) {
        resampler.reset();
        std::vector<int16_t> out;
        std::vector<int16_t> buffer(piece * 2 / 3 + 2);
        for (std::size_t at = 0; at < in.size(); at += piece) {
            const std::size_t n    = std::min(piece, in.size() - at);
            const std::size_t made = resampler.process(in.data() + at, n, buffer.data(), buffer.size());
            out.insert(out.end(), buffer.begin(), buffer.begin() + made);
        }
        return out;
    };
    auto tone = [](double hz, std::size_t count, double amplitude) {
        std::vector<int16_t> out(count);
        for (std::size_t i = 0; i < count; ++i) out[i] = static_cast<int16_t>(amplitude * std::sin(2 * 3.14159265358979 * hz * i / 24000));
        return out;
    };
    auto rms = [](const std::vector<int16_t>& s, std::size_t from) {
        double sum = 0;
        for (std::size_t i = from; i < s.size(); ++i) sum += double(s[i]) * s[i];
        return std::sqrt(sum / double(s.size() - from));
    };

    // Two out for three in, the same whatever the chunk size.
    const std::vector<int16_t> speech = tone(440, 24000, 12000);
    const std::vector<int16_t> whole  = run(speech, speech.size());
    CHECK(whole.size() == 16000);
    for (std::size_t piece : {1u, 2u, 3u, 7u, 480u, 1000u}) CHECK(run(speech, piece) == whole);

    // Passes speech, removes what would alias, keeps silence silent.
    const double in_rms = rms(speech, 0);
    CHECK(std::fabs(rms(whole, 100) / in_rms - 1.0) < 0.03);
    CHECK(rms(run(tone(3000, 24000, 12000), 4096), 100) / in_rms > 0.95);
    CHECK(rms(run(tone(11000, 24000, 12000), 4096), 100) / in_rms < 0.02);
    CHECK(rms(run(tone(9500, 24000, 12000), 4096), 100) / in_rms < 0.1);
    CHECK(rms(run(std::vector<int16_t>(3000, 0), 3000), 0) == 0);
    // A 440 Hz input is still 440 Hz: count zero crossings over one second.
    int crossings = 0;
    for (std::size_t i = 101; i < whole.size(); ++i) crossings += (whole[i - 1] < 0) != (whole[i] < 0);
    CHECK(std::abs(crossings - 2 * 440 * (16000 - 101) / 16000) <= 3);
    // A full-scale step overshoots; the result saturates instead of wrapping around.
    std::vector<int16_t> step(3000, -32768);
    std::fill(step.begin() + 1500, step.end(), 32767);
    const std::vector<int16_t> clipped = run(step, 500);
    CHECK(*std::max_element(clipped.begin(), clipped.end()) == 32767);
    CHECK(*std::min_element(clipped.begin() + 100, clipped.end()) == -32768);
    for (std::size_t i = 1000 + 40; i < clipped.size(); ++i) CHECK(clipped[i] > 0);   // after the step: never negative
    for (std::size_t i = 100; i + 40 < 1000; ++i) CHECK(clipped[i] < 0);              // before it: never positive
}

/* ------------------------------- Config store ----------------------------- */

struct MemoryStore : ConfigStore {
    std::map<std::string, std::string> strings;
    std::map<std::string, std::vector<uint8_t>> blobs;
    bool fail_writes = false, corrupt_reads = false;
    int erases = 0;
    bool getString(const char* entry, char* out, std::size_t size) override
    {
        auto it = strings.find(entry);
        if (it == strings.end() || it->second.size() + 1 > size) return false;
        std::strcpy(out, it->second.c_str());
        if (corrupt_reads && out[0]) out[0] ^= 1;
        return true;
    }
    bool setString(const char* entry, const char* value) override
    {
        if (fail_writes) return false;
        strings[entry] = value;
        return true;
    }
    bool getBlob(const char* entry, uint8_t* out, std::size_t& size) override
    {
        auto it = blobs.find(entry);
        if (it == blobs.end() || it->second.size() > size) return false;
        std::memcpy(out, it->second.data(), it->second.size());
        size = it->second.size();
        return true;
    }
    bool setBlob(const char* entry, const uint8_t* data, std::size_t size) override
    {
        if (fail_writes) return false;
        blobs[entry].assign(data, data + size);
        return true;
    }
    bool eraseAll() override
    {
        ++erases;
        strings.clear();
        blobs.clear();
        return true;
    }
};

static void testConfig()
{
    MemoryStore store;
    {
        Config config(store);
        config.load();
        CHECK(!config.hasKey() && std::string(config.model) == kDefaultModel && config.keyCount() == 0);
        CHECK(config.saveKey(kKey1) && config.saveBackupKey(kKey2, 1) && config.saveBackupKey(kKey1, 2));
        CHECK(config.keyCount() == 2);  // the same key twice counts once
        CHECK(!config.saveKey("short") && !config.saveBackupKey(kKey3, 3));
        RoutingOptions options;
        options.automatic         = true;
        options.allow_three_eight = true;
        options.groups[1]         = 2;
        CHECK(config.saveRouting("gemini-4-live", options) && config.routing.automatic);
        options.groups[2] = 4;
        CHECK(!config.saveRouting("gemini-4-live", options));
        CHECK(config.saveModel("gemini-live-1") && !config.routing.automatic);  // Live 1 is always manual
    }
    {
        Config config(store);
        config.load();
        CHECK(std::string(config.key) == kKey1 && std::string(config.backup_key) == kKey2);
        CHECK(std::string(config.model) == "gemini-live-1" && !config.routing.automatic &&
              config.routing.allow_three_eight && config.routing.groups[1] == 2);

        char digest[65];
        sha256Hex(kKey1, digest);
        CHECK(config.check(1, digest) == Config::Check::Match && config.check(2, digest) == Config::Check::Mismatch);
        CHECK(config.check(3, digest) == Config::Check::Match);
        digest[10] = digest[10] == 'a' ? 'b' : 'a';
        CHECK(config.check(1, digest) == Config::Check::Mismatch);

        // Saved only if it reads back the same.
        store.corrupt_reads = true;
        CHECK(!config.saveKey(kKey3) && std::string(config.key) == kKey1);
        store.corrupt_reads = false;
        store.fail_writes   = true;
        CHECK(!config.saveBackupKey(kKey3, 2) && !config.saveModel("gemini-4-live"));
        store.fail_writes = false;

        CHECK(config.clear() && !config.hasKey() && config.keyCount() == 0 && store.erases == 1);
        CHECK(std::string(config.model) == kDefaultModel && config.check(1, digest) == Config::Check::Empty);
    }
    // Damaged entries are ignored, not trusted.
    uint8_t profile[kRouteProfileSize];
    RoutingOptions options;
    encodeRouteProfile("gemini-3.8-live", options, profile);
    char model[64];
    CHECK(decodeRouteProfile(profile, sizeof(profile), model, options) && std::string(model) == "gemini-3.8-live");
    CHECK(!decodeRouteProfile(profile, sizeof(profile) - 1, model, options));
    profile[0] = 2;
    CHECK(!decodeRouteProfile(profile, sizeof(profile), model, options));
    profile[0]  = 1;
    profile[67] = 9;
    CHECK(!decodeRouteProfile(profile, sizeof(profile), model, options));
    std::memset(profile + 1, 'a', 64);
    profile[67] = 0;
    CHECK(!decodeRouteProfile(profile, sizeof(profile), model, options));
    store.strings["api_key"] = "bad key with spaces 0123456789";
    store.blobs["route_v1"]  = std::vector<uint8_t>(profile, profile + sizeof(profile));
    Config damaged(store);
    damaged.load();
    CHECK(!damaged.hasKey() && std::string(damaged.model) == kDefaultModel);
}

/* ------------------------------ Provisioning ------------------------------ */

static void testProvisioningCheck()
{
    using Result = ProvisionParser::Result;
    ProvisionParser parser;
    auto send = [&](const std::string& line) {
        Result last = Result::None;
        for (char c : line) last = parser.feed(c);
        return last;
    };
    const std::string digest(64, 'a');
    CHECK(send("GCHK:1:" + digest + "\n") == Result::Check && parser.slot() == 1 && parser.value() == digest);
    CHECK(send("GCHK:3:" + digest + "\r\n") == Result::Check && parser.slot() == 3);
    CHECK(send("GCHK:4:" + digest + "\n") == Result::Invalid && parser.slot() == 0);
    CHECK(send("GCHK:1:" + digest.substr(1) + "\n") == Result::Invalid);
    CHECK(send("GCHK:1:" + std::string(63, 'a') + "G\n") == Result::Invalid);
    CHECK(send("GCHK:1:" + std::string(64, 'A') + "\n") == Result::Invalid);  // lower case only
    CHECK(send("GCHK:1:" + digest + "0\n") == Result::Invalid);
}

/* ------------------------------- Chat draft ------------------------------- */

static void testChatDraft()
{
    ChatDraft draft;
    CHECK(draft.empty() && draft.blank());
    CHECK(draft.append("你好") && draft.append(" a\n") && std::string(draft.text()) == "你好 a ");
    draft.backspace();
    draft.backspace();
    CHECK(std::string(draft.text()) == "你好 ");
    draft.backspace();
    draft.backspace();
    CHECK(std::string(draft.text()) == "你");
    CHECK(!draft.append("\xE4\xBD") && std::string(draft.text()) == "你");  // cut-off character
    CHECK(!draft.append("\xFFx") && std::string(draft.text()) == "你x");
    CHECK(draft.assign("   ") && draft.blank() && !draft.empty());

    // Never more than kMaxTextBytes, and never half a character.
    std::string many;
    while (many.size() < 2 * ChatDraft::kMax) many += "好";
    CHECK(!draft.assign(many.c_str()) && draft.size() <= ChatDraft::kMax && draft.size() % 3 == 0);
    CHECK(!draft.append("a") || draft.size() <= ChatDraft::kMax);
    draft.clear();
    for (int i = 0; i < 200; ++i) draft.append("x");
    CHECK(draft.size() == ChatDraft::kMax);
    for (int i = 0; i < 300; ++i) draft.backspace();
    CHECK(draft.empty() && draft.text()[0] == '\0');
}

int main()
{
    struct {
        const char* name;
        void (*run)();
    } tests[] = {{"hashes", testHashes},
                 {"handshake", testHandshake},
                 {"frames", testFrames},
                 {"link setup", testLinkSetup},
                 {"link large audio", testLinkLargeAudio},
                 {"link rejects", testLinkRejects},
                 {"link budget", testLinkBudget},
                 {"link speech", testLinkSpeech},
                 {"link tool audio barrier", testLinkToolAudioBarrier},
                 {"link tool release", testLinkToolRelease},
                 {"link log", testLinkLog},
                 {"resampler", testResampler},
                 {"config", testConfig},
                 {"provisioning check", testProvisioningCheck},
                 {"chat draft", testChatDraft}};
    for (auto& test : tests) {
        std::printf("%s\n", test.name);
        std::fflush(stdout);
        test.run();
    }
    std::printf("OK, %d checks\n", g_checks);
}
