#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tefdeck::audio {

enum class NetAudioMode {
    None = 0,
    HttpPull = 1,
    RtpPush = 2,
    WsPull = 3, // ESP32 /ws/audio WebSocket (IMA-ADPCM or PCM)
};

const char* netAudioModeName(NetAudioMode mode);
bool parseNetAudioMode(const std::string& value, NetAudioMode* out);

struct ParsedAudioUrl {
    std::string host;
    uint16_t port = 80;
    std::string path = "/audio";
};

// Strictly validate an http:// audio URL (rejects non-HTTP schemes, control chars,
// whitespace, and CRLF header injection).
bool parseSafeHttpAudioUrl(const std::string& url, ParsedAudioUrl* out,
                           std::string* err = nullptr);
// Strictly validate a ws:// audio URL (same safety rules as HTTP audio URL).
bool parseSafeWsAudioUrl(const std::string& url, ParsedAudioUrl* out,
                         std::string* err = nullptr);

// Build the default companion HTTP audio URL for an XDR TCP server host.
std::string defaultHttpAudioUrlForHost(const std::string& host);
// Build the default WebSocket audio URL for an XDR TCP server host (firmware defaults to ADPCM; add ?fmt=pcm if needed).
std::string defaultWsAudioUrlForHost(const std::string& host);

// Lightweight RFC6455 frame header parser and masked client frame builder.
struct WsFrameHeader {
    bool fin = true;
    uint8_t opcode = 0;
    bool masked = false;
    uint8_t mask[4] = {0, 0, 0, 0};
    uint64_t payload_len = 0;
    size_t header_len = 0;
};
enum class WsFrameParseResult { NeedMore, Ok, Error };
WsFrameParseResult parseWsFrameHeader(const uint8_t* data, size_t len,
                                      WsFrameHeader* out, size_t max_payload = 1U << 20);
std::vector<uint8_t> buildWsClientFrame(uint8_t opcode, const uint8_t* payload,
                                        size_t len, uint32_t mask);
// Parse 16-bit status code from a CLOSE payload; empty payload returns false with code=1005.
bool parseWsCloseCode(const uint8_t* payload, size_t len, uint16_t* code);

// ESP32 /ws/audio 8-byte packet header (magic 0x54) parser and audio decoder.
struct WsAudioPacketView {
    uint8_t flags = 0;       // bit0: 0=PCM, 1=IMA-ADPCM
    uint16_t seq = 0;        // u16 LE
    uint8_t raw_iq = 0;      // 1 = RAW IQ passthrough (apply safe attenuation)
    uint16_t payload_len = 0; // u16 LE
    const uint8_t* payload = nullptr;
};
bool parseWsAudioPacket(const uint8_t* msg, size_t len, WsAudioPacketView* out);

// Decode 16-byte IADP header + IMA-ADPCM nibbles to interleaved stereo int16 (low nibble left).
bool decodeImaAdpcmBlock(const uint8_t* block, size_t len,
                         std::vector<int16_t>* out_interleaved,
                         uint16_t* out_frames = nullptr);

struct WsAudioDecodeStats {
    bool has_seq = false;
    uint16_t last_seq = 0;
    uint64_t packets = 0;
    uint64_t dropped_packets = 0;
    uint64_t invalid_packets = 0;
    uint64_t frames = 0;
    bool last_packet_adpcm = false;
    uint16_t last_payload_len = 0;
};

// Decode WS audio messages to interleaved stereo float32 with seq loss tracking and raw_iq gain.
class WsAudioPacketDecoder {
public:
    void reset();
    // Returns true when the message is a valid audio packet (out_stereo may be empty).
    bool feed(const uint8_t* msg, size_t len, std::vector<float>* out_stereo);
    const WsAudioDecodeStats& stats() const { return stats_; }

private:
    static constexpr float kRawIqGain = 0.25f;
    WsAudioDecodeStats stats_;
};

struct RtpPacketView {
    uint8_t payload_type = 0;
    uint16_t seq = 0;
    uint32_t timestamp = 0;
    uint32_t ssrc = 0;
    const uint8_t* payload = nullptr;
    size_t payload_bytes = 0;
};

// Parse an RFC 3550 RTP packet carrying L16 audio (firmware PT=96 48kHz stereo L16,
// or RFC 3551 PT=10 stereo / PT=11 mono).
bool parseRtpL16Packet(const uint8_t* data, size_t len, RtpPacketView* out);

// Convert big-endian 16-bit signed PCM (RTP L16) to interleaved stereo float32 [-1, 1].
void decodeL16BigEndianToStereoFloat(const uint8_t* payload, size_t bytes, bool mono,
                                     std::vector<float>* out);

struct NetAudioConfig {
    NetAudioMode mode = NetAudioMode::None;
    // http:// URL for HttpPull or ws:// URL for WsPull.
    std::string http_url;
    // Device password used by WsPull auto-login via /api/auth/login (empty disables login).
    std::string password;
    uint16_t rtp_port = 5004;
    uint32_t target_sample_rate = 48000;
    int connect_timeout_ms = 4000;
    int reconnect_initial_ms = 500;
    int reconnect_max_ms = 8000;
};

struct NetAudioStatus {
    NetAudioMode mode = NetAudioMode::None;
    bool running = false;
    bool connected = false;
    uint32_t sample_rate = 48000;
    uint32_t channels = 2;
    uint16_t bound_rtp_port = 0;
    uint64_t packets_received = 0;
    uint64_t packets_lost = 0;
    uint64_t dropped_packets = 0;
    uint64_t bad_packets = 0;
    uint64_t packets_reordered = 0;
    uint64_t frames_received = 0;
    uint64_t buffer_overruns = 0;
    size_t buffered_frames = 0;
    uint32_t bitrate_kbps = 0;
    std::string codec; // "adpcm" / "pcm" (WsPull)
    bool taken_over = false; // Replaced by a newer client; auto-reconnect stopped
    std::string endpoint;
    std::string last_error;
};

// Companion network audio receiver supporting:
//   1. WebSocket Pull (ESP32 /ws/audio: IMA-ADPCM ~397 kbps or PCM 1536 kbps)
//   2. HTTP Pull (legacy WAV or raw 16-bit PCM stream, including chunked)
//   3. RTP/UDP Push (48 kHz L16 stereo/mono matching tef-headless-tuner net_audio)
// Uses POSIX poll() (never FD_SET) with SIGPIPE protection and non-blocking stop wakeup.
class NetAudioReceiver {
public:
    NetAudioReceiver();
    ~NetAudioReceiver();

    NetAudioReceiver(const NetAudioReceiver&) = delete;
    NetAudioReceiver& operator=(const NetAudioReceiver&) = delete;

    bool start(const NetAudioConfig& config);
    // Non-blocking wakeup signal for UI/onDestroy teardown (never blocks on join or DNS).
    void requestStop();
    void stop();
    bool isRunning() const;

    // Drain queued interleaved stereo float32 frames (L,R,L,R...) for downstream audio pipeline.
    std::vector<float> takeFrames();
    NetAudioStatus status() const;

private:
    void stopLocked();
    void runHttpPullLoop(NetAudioConfig cfg, ParsedAudioUrl url);
    void runRtpPushLoop(NetAudioConfig cfg);
    void runWsPullLoop(NetAudioConfig cfg, ParsedAudioUrl url);
    intptr_t openTcpConnection(const std::string& host, uint16_t port, int timeout_ms,
                               std::string* err);
    bool sendAllSocket(intptr_t sock, const void* data, size_t len, int timeout_ms);
    bool fetchAuthToken(const std::string& host, uint16_t port,
                        const std::string& password, std::string* token,
                        std::string* err);
    void pushStereoFrames(const float* interleaved, size_t frames);
    void setActiveSocket(intptr_t sock);
    void wakeupActiveSocket();
    void waitInterruptibleMs(int total_ms);

    mutable std::mutex lifecycle_mutex_;
    std::thread worker_;
    std::atomic<bool> running_ {false};
    std::atomic<bool> stop_requested_ {false};

    mutable std::mutex sock_mutex_;
    intptr_t active_sock_ = -1;

    mutable std::mutex data_mutex_;
    std::vector<float> jitter_pcm_;
    NetAudioStatus status_;
};

} // namespace tefdeck::audio
