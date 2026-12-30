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

namespace tefconsole::audio {

enum class NetAudioMode {
    None = 0,
    HttpPull = 1,
    RtpPush = 2,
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

// Build the default companion HTTP audio URL for an XDR TCP server host.
std::string defaultHttpAudioUrlForHost(const std::string& host);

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
    std::string http_url;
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
    uint64_t packets_reordered = 0;
    uint64_t frames_received = 0;
    uint64_t buffer_overruns = 0;
    size_t buffered_frames = 0;
    std::string endpoint;
    std::string last_error;
};

// Companion network audio receiver supporting:
//   1. HTTP Pull (WAV or raw 16-bit PCM stream, including Transfer-Encoding: chunked)
//   2. RTP/UDP Push (48 kHz L16 stereo/mono matching tef-headless-tuner net_audio)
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

} // namespace tefconsole::audio
