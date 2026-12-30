#include "tefconsole/audio/net_audio_receiver.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <memory>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace tefconsole::audio {
namespace {

#ifdef _WIN32
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidSock = INVALID_SOCKET;

void ensureWinsock()
{
    static bool ok = []() {
        WSADATA wsa {};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    (void)ok;
}

bool setNonBlocking(NativeSocket s)
{
    u_long mode = 1UL;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
}

bool isWouldBlock()
{
    const int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEALREADY;
}

void shutdownSock(NativeSocket s) { shutdown(s, SD_BOTH); }
void closeSock(NativeSocket s) { closesocket(s); }

int pollSock(NativeSocket s, bool want_read, bool want_write, int timeout_ms)
{
    WSAPOLLFD pfd {};
    pfd.fd = s;
    if (want_read) pfd.events |= POLLRDNORM;
    if (want_write) pfd.events |= POLLWRNORM;
    return WSAPoll(&pfd, 1, timeout_ms);
}

constexpr int kSendFlags = 0;
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidSock = -1;

void ensureWinsock() {}

bool setNonBlocking(NativeSocket s)
{
    const int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}

bool isWouldBlock()
{
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS || errno == EALREADY;
}

void shutdownSock(NativeSocket s) { ::shutdown(s, SHUT_RDWR); }
void closeSock(NativeSocket s) { ::close(s); }

int pollSock(NativeSocket s, bool want_read, bool want_write, int timeout_ms)
{
    struct pollfd pfd {};
    pfd.fd = s;
    pfd.events = static_cast<short>((want_read ? POLLIN : 0) | (want_write ? POLLOUT : 0));
    int rc = 0;
    do {
        rc = ::poll(&pfd, 1, timeout_ms);
    } while (rc < 0 && errno == EINTR);
    return rc;
}

#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif
#endif

void configureNoSigpipe(NativeSocket s)
{
#if defined(SO_NOSIGPIPE) && !defined(_WIN32)
    int one = 1;
    (void)::setsockopt(s, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#else
    (void)s;
#endif
}

std::string toLowerAscii(std::string s)
{
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trimAscii(const std::string& s)
{
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

uint16_t readBe16(const uint8_t* p)
{
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

uint32_t readBe32(const uint8_t* p)
{
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           static_cast<uint32_t>(p[3]);
}

uint16_t readLe16(const uint8_t* p)
{
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

uint32_t readLe32(const uint8_t* p)
{
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

// Parse HTTP/1.0 or HTTP/1.1 status line and verify exact 3-digit status code == 200.
bool isHttp200StatusLine(const std::string& status_line)
{
    if (status_line.size() < 12) return false;
    if (status_line.compare(0, 9, "HTTP/1.1 ") != 0 &&
        status_line.compare(0, 9, "HTTP/1.0 ") != 0) {
        return false;
    }
    if (status_line[9] != '2' || status_line[10] != '0' || status_line[11] != '0') {
        return false;
    }
    return status_line.size() == 12 || status_line[12] == ' ' || status_line[12] == '\t';
}

// Inspect HTTP response headers line-by-line for Transfer-Encoding: chunked and Content-Type: audio/L16.
void parseHttpResponseHeaders(const std::string& hdrs, bool* out_chunked, bool* out_be_l16)
{
    *out_chunked = false;
    *out_be_l16 = false;
    size_t pos = 0;
    bool first_line = true;
    while (pos < hdrs.size()) {
        size_t eol = hdrs.find("\r\n", pos);
        if (eol == std::string::npos) eol = hdrs.size();
        const std::string line = hdrs.substr(pos, eol - pos);
        pos = (eol + 2 <= hdrs.size()) ? (eol + 2) : hdrs.size();
        if (first_line) {
            first_line = false;
            continue;
        }
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string name = toLowerAscii(trimAscii(line.substr(0, colon)));
        const std::string val = toLowerAscii(trimAscii(line.substr(colon + 1)));
        if (name == "transfer-encoding" && val.find("chunked") != std::string::npos) {
            *out_chunked = true;
        } else if (name == "content-type" && val.find("audio/l16") != std::string::npos) {
            *out_be_l16 = true;
        }
    }
}

// Interruptible DNS resolution: numeric IPv4/IPv6 resolve synchronously via AI_NUMERICHOST;
// hostnames run on a detached helper thread owning a ref-counted result block (0 UAF, 0 leak).
bool resolveAddressInterruptible(const std::string& host, const std::string& port_str,
                                 int timeout_ms, const std::atomic<bool>& stop_flag,
                                 struct addrinfo** out_res)
{
    *out_res = nullptr;

    // Fast path: numeric IP literals never hit DNS and never block.
    struct addrinfo num_hints {};
    num_hints.ai_family = AF_UNSPEC;
    num_hints.ai_socktype = SOCK_STREAM;
    num_hints.ai_flags = AI_NUMERICHOST;
    if (::getaddrinfo(host.c_str(), port_str.c_str(), &num_hints, out_res) == 0 &&
        *out_res != nullptr) {
        return true;
    }
    *out_res = nullptr;

    struct DnsState {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
        bool abandoned = false;
        int rc = EAI_FAIL;
        struct addrinfo* res = nullptr;
    };
    auto st = std::make_shared<DnsState>();
    std::thread([st, host, port_str]() {
        struct addrinfo hints {};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        struct addrinfo* local_res = nullptr;
        const int rc = ::getaddrinfo(host.c_str(), port_str.c_str(), &hints, &local_res);
        std::unique_lock<std::mutex> lock(st->mutex);
        if (st->abandoned) {
            lock.unlock();
            if (local_res != nullptr) {
                ::freeaddrinfo(local_res);
            }
            return;
        }
        st->rc = rc;
        st->res = local_res;
        st->done = true;
        st->cv.notify_one();
    }).detach();

    const int budget = std::max(500, timeout_ms);
    int waited = 0;
    std::unique_lock<std::mutex> lock(st->mutex);
    while (!st->done && !stop_flag.load() && waited < budget) {
        const int step = std::min(50, budget - waited);
        st->cv.wait_for(lock, std::chrono::milliseconds(step), [&]() { return st->done; });
        waited += step;
    }
    if (!st->done) {
        st->abandoned = true;
        return false;
    }
    if (st->rc != 0 || st->res == nullptr) {
        if (st->res != nullptr) {
            ::freeaddrinfo(st->res);
            st->res = nullptr;
        }
        return false;
    }
    *out_res = st->res;
    st->res = nullptr;
    return true;
}

// Incremental HTTP/1.1 Transfer-Encoding: chunked decoder.
class ChunkedDecoder {
public:
    enum class Result { NeedMore, Eof, Error };

    Result feed(const uint8_t* data, size_t len, std::vector<uint8_t>* out)
    {
        if (done_) return Result::Eof;
        buf_.insert(buf_.end(), data, data + len);
        while (true) {
            if (state_ == State::SizeLine) {
                const auto pos = findCrlf();
                if (pos == std::string::npos) {
                    if (buf_.size() > 256) return Result::Error;
                    return Result::NeedMore;
                }
                std::string line(reinterpret_cast<const char*>(buf_.data()), pos);
                buf_.erase(buf_.begin(), buf_.begin() + static_cast<long>(pos + 2));
                const size_t semi = line.find(';');
                if (semi != std::string::npos) line.resize(semi);
                line = trimAscii(line);
                if (line.empty()) return Result::Error;
                size_t chunk_sz = 0;
                for (char ch : line) {
                    int digit = -1;
                    if (ch >= '0' && ch <= '9') digit = ch - '0';
                    else if (ch >= 'a' && ch <= 'f') digit = 10 + (ch - 'a');
                    else if (ch >= 'A' && ch <= 'F') digit = 10 + (ch - 'A');
                    else return Result::Error;
                    if (chunk_sz > (1U << 24)) return Result::Error;
                    chunk_sz = (chunk_sz << 4) | static_cast<size_t>(digit);
                }
                if (chunk_sz == 0) {
                    done_ = true;
                    return Result::Eof;
                }
                remaining_ = chunk_sz;
                state_ = State::Payload;
            } else if (state_ == State::Payload) {
                if (buf_.empty()) return Result::NeedMore;
                const size_t take = std::min(buf_.size(), remaining_);
                out->insert(out->end(), buf_.begin(), buf_.begin() + static_cast<long>(take));
                buf_.erase(buf_.begin(), buf_.begin() + static_cast<long>(take));
                remaining_ -= take;
                if (remaining_ == 0) {
                    state_ = State::PayloadCrlf;
                }
            } else {
                if (buf_.size() < 2) return Result::NeedMore;
                if (buf_[0] != '\r' || buf_[1] != '\n') return Result::Error;
                buf_.erase(buf_.begin(), buf_.begin() + 2);
                state_ = State::SizeLine;
            }
        }
    }

private:
    size_t findCrlf() const
    {
        for (size_t i = 0; i + 1 < buf_.size(); ++i) {
            if (buf_[i] == '\r' && buf_[i + 1] == '\n') return i;
        }
        return std::string::npos;
    }

    enum class State { SizeLine, Payload, PayloadCrlf };
    State state_ = State::SizeLine;
    size_t remaining_ = 0;
    bool done_ = false;
    std::vector<uint8_t> buf_;
};

// Streaming WAV header sniffer (bounded at 64 KiB total header bytes to prevent OOM)
// + raw PCM16 frame converter.
class PcmStreamParser {
public:
    static constexpr size_t kMaxWavHeaderBytes = 65536U;

    explicit PcmStreamParser(bool default_big_endian)
        : big_endian_(default_big_endian)
    {
    }

    uint32_t sampleRate() const { return sample_rate_; }
    uint32_t channels() const { return channels_; }

    // Returns false if a malformed/oversized WAV header exceeds kMaxWavHeaderBytes.
    bool feed(const uint8_t* data, size_t len, std::vector<float>* out_stereo)
    {
        if (len == 0) return true;
        raw_.insert(raw_.end(), data, data + len);

        if (!header_resolved_) {
            if (raw_.size() < 12) return true;
            if (std::memcmp(raw_.data(), "RIFF", 4) == 0 &&
                std::memcmp(raw_.data() + 8, "WAVE", 4) == 0) {
                // Parse WAV chunks until "data", strictly bounding total header bytes.
                size_t pos = 12;
                while (pos + 8 <= raw_.size()) {
                    const uint8_t* ch_id = raw_.data() + pos;
                    const uint32_t ch_sz = readLe32(raw_.data() + pos + 4);
                    if (std::memcmp(ch_id, "data", 4) == 0) {
                        raw_.erase(raw_.begin(), raw_.begin() + static_cast<long>(pos + 8));
                        big_endian_ = false;
                        header_resolved_ = true;
                        break;
                    }
                    if (ch_sz > kMaxWavHeaderBytes ||
                        pos + 8 + static_cast<size_t>(ch_sz) + (ch_sz & 1U) > kMaxWavHeaderBytes) {
                        raw_.clear();
                        return false;
                    }
                    const size_t next_pos = pos + 8 + static_cast<size_t>(ch_sz) + (ch_sz & 1U);
                    if (next_pos > raw_.size()) {
                        return raw_.size() <= kMaxWavHeaderBytes;
                    }
                    if (std::memcmp(ch_id, "fmt ", 4) == 0 && ch_sz >= 16) {
                        const uint16_t audio_fmt = readLe16(raw_.data() + pos + 8);
                        const uint16_t ch = readLe16(raw_.data() + pos + 10);
                        const uint32_t sr = readLe32(raw_.data() + pos + 12);
                        const uint16_t bits = readLe16(raw_.data() + pos + 22);
                        if (audio_fmt == 1 && (ch == 1 || ch == 2) &&
                            sr >= 8000 && sr <= 192000 && bits == 16) {
                            channels_ = ch;
                            sample_rate_ = sr;
                        }
                    }
                    pos = next_pos;
                }
                if (!header_resolved_) {
                    if (raw_.size() > kMaxWavHeaderBytes) {
                        raw_.clear();
                        return false;
                    }
                    return true;
                }
            } else {
                header_resolved_ = true;
            }
        }

        const size_t frame_bytes = static_cast<size_t>(channels_) * 2U;
        const size_t frames = raw_.size() / frame_bytes;
        if (frames == 0) return true;

        out_stereo->reserve(out_stereo->size() + frames * 2U);
        const uint8_t* p = raw_.data();
        for (size_t i = 0; i < frames; ++i) {
            auto readSample = [&](const uint8_t* s) -> float {
                const uint16_t u = big_endian_ ? readBe16(s) : readLe16(s);
                const int16_t v = static_cast<int16_t>(u);
                return static_cast<float>(v) / 32768.0f;
            };
            if (channels_ == 1) {
                const float m = readSample(p);
                out_stereo->push_back(m);
                out_stereo->push_back(m);
            } else {
                out_stereo->push_back(readSample(p));
                out_stereo->push_back(readSample(p + 2));
            }
            p += frame_bytes;
        }
        raw_.erase(raw_.begin(), raw_.begin() + static_cast<long>(frames * frame_bytes));
        return true;
    }

private:
    bool big_endian_ = false;
    bool header_resolved_ = false;
    uint32_t sample_rate_ = 48000;
    uint32_t channels_ = 2;
    std::vector<uint8_t> raw_;
};

} // namespace

const char* netAudioModeName(NetAudioMode mode)
{
    switch (mode) {
    case NetAudioMode::HttpPull: return "http_pull";
    case NetAudioMode::RtpPush: return "rtp_push";
    case NetAudioMode::None:
    default: return "none";
    }
}

bool parseNetAudioMode(const std::string& value, NetAudioMode* out)
{
    if (out == nullptr) return false;
    const std::string low = toLowerAscii(trimAscii(value));
    if (low.empty() || low == "none" || low == "off") {
        *out = NetAudioMode::None;
        return true;
    }
    if (low == "http" || low == "http_pull" || low == "pull") {
        *out = NetAudioMode::HttpPull;
        return true;
    }
    if (low == "rtp" || low == "rtp_push" || low == "push" || low == "udp") {
        *out = NetAudioMode::RtpPush;
        return true;
    }
    return false;
}

bool parseSafeHttpAudioUrl(const std::string& url, ParsedAudioUrl* out, std::string* err)
{
    if (out == nullptr) return false;
    const std::string trimmed = trimAscii(url);
    if (trimmed.empty() || trimmed.size() > 1024) {
        if (err) *err = "Audio URL is empty or too long";
        return false;
    }
    // Reject all ASCII control chars and whitespace to prevent CRLF / header injection.
    for (unsigned char c : trimmed) {
        if (c <= 0x20 || c == 0x7F) {
            if (err) *err = "Audio URL contains invalid whitespace or control characters";
            return false;
        }
    }
    constexpr const char* kScheme = "http://";
    if (trimmed.size() <= 7 || toLowerAscii(trimmed.substr(0, 7)) != kScheme) {
        if (err) *err = "Audio URL must begin with http://";
        return false;
    }

    const std::string rest = trimmed.substr(7);
    const size_t slash = rest.find('/');
    const std::string authority = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    std::string path = (slash == std::string::npos) ? "/audio" : rest.substr(slash);
    if (authority.empty() || authority.find('@') != std::string::npos) {
        if (err) *err = "Invalid audio URL host authority";
        return false;
    }

    std::string host;
    uint16_t port = 80;
    if (authority.front() == '[') {
        const size_t close_b = authority.find(']');
        if (close_b == std::string::npos || close_b <= 1) {
            if (err) *err = "Invalid IPv6 host in audio URL";
            return false;
        }
        host = authority.substr(1, close_b - 1);
        if (close_b + 1 < authority.size()) {
            if (authority[close_b + 1] != ':') {
                if (err) *err = "Malformed port after IPv6 literal";
                return false;
            }
            const std::string port_str = authority.substr(close_b + 2);
            if (port_str.empty()) {
                if (err) *err = "Empty port in audio URL";
                return false;
            }
            int pval = 0;
            for (char c : port_str) {
                if (!std::isdigit(static_cast<unsigned char>(c))) {
                    if (err) *err = "Non-numeric port in audio URL";
                    return false;
                }
                pval = pval * 10 + (c - '0');
                if (pval > 65535) {
                    if (err) *err = "Port out of range in audio URL";
                    return false;
                }
            }
            if (pval < 1) {
                if (err) *err = "Port out of range in audio URL";
                return false;
            }
            port = static_cast<uint16_t>(pval);
        }
    } else {
        const size_t colon = authority.rfind(':');
        if (colon != std::string::npos) {
            host = authority.substr(0, colon);
            const std::string port_str = authority.substr(colon + 1);
            if (port_str.empty()) {
                if (err) *err = "Empty port in audio URL";
                return false;
            }
            int pval = 0;
            for (char c : port_str) {
                if (!std::isdigit(static_cast<unsigned char>(c))) {
                    if (err) *err = "Non-numeric port in audio URL";
                    return false;
                }
                pval = pval * 10 + (c - '0');
                if (pval > 65535) {
                    if (err) *err = "Port out of range in audio URL";
                    return false;
                }
            }
            if (pval < 1) {
                if (err) *err = "Port out of range in audio URL";
                return false;
            }
            port = static_cast<uint16_t>(pval);
        } else {
            host = authority;
        }
    }
    if (host.empty()) {
        if (err) *err = "Missing host in audio URL";
        return false;
    }

    out->host = host;
    out->port = port;
    out->path = path.empty() ? "/audio" : path;
    return true;
}

std::string defaultHttpAudioUrlForHost(const std::string& host)
{
    const std::string h = trimAscii(host);
    if (h.empty()) return "";
    if (h.find(':') != std::string::npos && h.front() != '[') {
        return "http://[" + h + "]/audio";
    }
    return "http://" + h + "/audio";
}

bool parseRtpL16Packet(const uint8_t* data, size_t len, RtpPacketView* out)
{
    if (data == nullptr || out == nullptr || len < 12) {
        return false;
    }
    const uint8_t b0 = data[0];
    const uint8_t version = (b0 >> 6) & 0x03U;
    if (version != 2) {
        return false;
    }
    const bool padding = ((b0 >> 5) & 0x01U) != 0;
    const bool extension = ((b0 >> 4) & 0x01U) != 0;
    const uint8_t cc = b0 & 0x0FU;

    size_t offset = 12U + static_cast<size_t>(cc) * 4U;
    if (offset > len) {
        return false;
    }
    if (extension) {
        if (offset + 4U > len) return false;
        const uint16_t ext_words = readBe16(data + offset + 2U);
        offset += 4U + static_cast<size_t>(ext_words) * 4U;
        if (offset > len) return false;
    }

    size_t end = len;
    if (padding) {
        if (end <= offset) return false;
        const uint8_t pad_len = data[end - 1U];
        if (pad_len == 0 || static_cast<size_t>(pad_len) > end - offset) {
            return false;
        }
        end -= static_cast<size_t>(pad_len);
    }
    if (end <= offset) {
        return false;
    }
    // Accept only standard L16 payload types (PT=10 stereo, PT=11 mono) and dynamic
    // RTP payload types (96..127, matching firmware net_audio PT=96 48 kHz stereo L16).
    const uint8_t pt = data[1] & 0x7FU;
    if (pt != 10 && pt != 11 && pt < 96) {
        return false;
    }
    const size_t payload_bytes = end - offset;
    const size_t sample_align = (pt == 11) ? 2U : 4U;
    if (payload_bytes < sample_align) {
        return false;
    }

    out->payload_type = pt;
    out->seq = readBe16(data + 2);
    out->timestamp = readBe32(data + 4);
    out->ssrc = readBe32(data + 8);
    out->payload = data + offset;
    out->payload_bytes = (payload_bytes / sample_align) * sample_align;
    return true;
}

void decodeL16BigEndianToStereoFloat(const uint8_t* payload, size_t bytes, bool mono,
                                     std::vector<float>* out)
{
    if (payload == nullptr || out == nullptr || bytes < 2) {
        return;
    }
    if (mono) {
        const size_t frames = bytes / 2U;
        out->reserve(out->size() + frames * 2U);
        for (size_t i = 0; i < frames; ++i) {
            const int16_t s = static_cast<int16_t>(readBe16(payload + i * 2U));
            const float f = static_cast<float>(s) / 32768.0f;
            out->push_back(f);
            out->push_back(f);
        }
    } else {
        const size_t frames = bytes / 4U;
        out->reserve(out->size() + frames * 2U);
        for (size_t i = 0; i < frames; ++i) {
            const int16_t l = static_cast<int16_t>(readBe16(payload + i * 4U));
            const int16_t r = static_cast<int16_t>(readBe16(payload + i * 4U + 2U));
            out->push_back(static_cast<float>(l) / 32768.0f);
            out->push_back(static_cast<float>(r) / 32768.0f);
        }
    }
}

NetAudioReceiver::NetAudioReceiver()
{
    ensureWinsock();
}

NetAudioReceiver::~NetAudioReceiver()
{
    stop();
}

void NetAudioReceiver::setActiveSocket(intptr_t sock)
{
    std::lock_guard<std::mutex> lock(sock_mutex_);
    active_sock_ = sock;
}

void NetAudioReceiver::wakeupActiveSocket()
{
    std::lock_guard<std::mutex> lock(sock_mutex_);
    if (active_sock_ != static_cast<intptr_t>(kInvalidSock)) {
        shutdownSock(static_cast<NativeSocket>(active_sock_));
    }
}

void NetAudioReceiver::waitInterruptibleMs(int total_ms)
{
    int elapsed = 0;
    while (elapsed < total_ms && !stop_requested_.load()) {
        const int step = std::min(50, total_ms - elapsed);
        std::this_thread::sleep_for(std::chrono::milliseconds(step));
        elapsed += step;
    }
}

void NetAudioReceiver::pushStereoFrames(const float* interleaved, size_t frames)
{
    if (interleaved == nullptr || frames == 0) return;
    constexpr size_t kMaxBufferedFrames = 48000U * 2U; // 2 s cap
    const size_t max_samples = kMaxBufferedFrames * 2U;
    std::lock_guard<std::mutex> lock(data_mutex_);
    jitter_pcm_.insert(jitter_pcm_.end(), interleaved, interleaved + frames * 2U);
    if (jitter_pcm_.size() > max_samples) {
        const size_t drop = jitter_pcm_.size() - max_samples;
        jitter_pcm_.erase(jitter_pcm_.begin(), jitter_pcm_.begin() + static_cast<long>(drop));
        status_.buffer_overruns++;
    }
    status_.frames_received += frames;
    status_.buffered_frames = jitter_pcm_.size() / 2U;
}

void NetAudioReceiver::requestStop()
{
    stop_requested_.store(true);
    wakeupActiveSocket();
}

void NetAudioReceiver::stopLocked()
{
    stop_requested_.store(true);
    wakeupActiveSocket();
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false);
    setActiveSocket(static_cast<intptr_t>(kInvalidSock));
    std::lock_guard<std::mutex> dlock(data_mutex_);
    status_.running = false;
    status_.connected = false;
    status_.bound_rtp_port = 0;
    jitter_pcm_.clear();
    status_.buffered_frames = 0;
}

bool NetAudioReceiver::start(const NetAudioConfig& config)
{
    ParsedAudioUrl parsed_url;
    std::string url_err;
    if (config.mode == NetAudioMode::HttpPull &&
        !parseSafeHttpAudioUrl(config.http_url, &parsed_url, &url_err)) {
        std::lock_guard<std::mutex> lock(lifecycle_mutex_);
        stopLocked();
        std::lock_guard<std::mutex> dlock(data_mutex_);
        status_ = NetAudioStatus {};
        status_.mode = config.mode;
        status_.last_error = url_err;
        return false;
    }

    // Hold lifecycle_mutex_ continuously across stopLocked() -> thread launch so
    // concurrent start() calls can never overwrite a joinable worker_.
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    stopLocked();
    if (config.mode == NetAudioMode::None) {
        return true;
    }

    {
        std::lock_guard<std::mutex> dlock(data_mutex_);
        jitter_pcm_.clear();
        status_ = NetAudioStatus {};
        status_.mode = config.mode;
        status_.running = true;
        status_.sample_rate = config.target_sample_rate > 0 ? config.target_sample_rate : 48000;
        status_.channels = 2;
        if (config.mode == NetAudioMode::HttpPull) {
            status_.endpoint = "http://" + parsed_url.host + ":" +
                               std::to_string(parsed_url.port) + parsed_url.path;
        } else {
            status_.endpoint = "udp://0.0.0.0:" + std::to_string(config.rtp_port);
        }
    }

    stop_requested_.store(false);
    running_.store(true);
    if (config.mode == NetAudioMode::HttpPull) {
        worker_ = std::thread(&NetAudioReceiver::runHttpPullLoop, this, config, parsed_url);
    } else {
        worker_ = std::thread(&NetAudioReceiver::runRtpPushLoop, this, config);
    }
    return true;
}

void NetAudioReceiver::stop()
{
    std::lock_guard<std::mutex> lock(lifecycle_mutex_);
    stopLocked();
}

bool NetAudioReceiver::isRunning() const
{
    return running_.load();
}

std::vector<float> NetAudioReceiver::takeFrames()
{
    std::vector<float> out;
    std::lock_guard<std::mutex> lock(data_mutex_);
    out.swap(jitter_pcm_);
    status_.buffered_frames = 0;
    return out;
}

NetAudioStatus NetAudioReceiver::status() const
{
    std::lock_guard<std::mutex> lock(data_mutex_);
    return status_;
}

void NetAudioReceiver::runHttpPullLoop(NetAudioConfig cfg, ParsedAudioUrl url)
{
    int backoff_ms = std::max(100, cfg.reconnect_initial_ms);
    const int max_backoff_ms = std::max(backoff_ms, cfg.reconnect_max_ms);

    while (!stop_requested_.load()) {
        NativeSocket sock = kInvalidSock;
        std::string connect_err;

        struct addrinfo* res = nullptr;
        const std::string port_str = std::to_string(url.port);
        if (!resolveAddressInterruptible(url.host, port_str, cfg.connect_timeout_ms,
                                         stop_requested_, &res)) {
            connect_err = "DNS lookup failed or timed out for " + url.host;
        } else {
            for (struct addrinfo* ai = res; ai != nullptr && !stop_requested_.load(); ai = ai->ai_next) {
                NativeSocket cand = ::socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
                if (cand == kInvalidSock) continue;
                configureNoSigpipe(cand);
                if (!setNonBlocking(cand)) {
                    closeSock(cand);
                    continue;
                }
                setActiveSocket(static_cast<intptr_t>(cand));
                const int rc = ::connect(cand, ai->ai_addr, static_cast<int>(ai->ai_addrlen));
                bool ok = (rc == 0);
                if (!ok && isWouldBlock()) {
                    int waited = 0;
                    const int timeout_ms = std::max(500, cfg.connect_timeout_ms);
                    while (waited < timeout_ms && !stop_requested_.load()) {
                        const int pr = pollSock(cand, false, true, 100);
                        if (pr > 0) {
                            int so_err = 0;
                            socklen_t slen = sizeof(so_err);
                            if (::getsockopt(cand, SOL_SOCKET, SO_ERROR,
                                             reinterpret_cast<char*>(&so_err), &slen) == 0 &&
                                so_err == 0) {
                                ok = true;
                            }
                            break;
                        }
                        if (pr < 0) break;
                        waited += 100;
                    }
                }
                if (ok) {
                    sock = cand;
                    break;
                }
                setActiveSocket(static_cast<intptr_t>(kInvalidSock));
                closeSock(cand);
            }
            ::freeaddrinfo(res);
            if (sock == kInvalidSock && !stop_requested_.load()) {
                connect_err = "Unable to connect to " + url.host + ":" + port_str;
            }
        }

        if (sock == kInvalidSock) {
            if (!stop_requested_.load()) {
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    status_.connected = false;
                    status_.last_error = connect_err;
                }
                waitInterruptibleMs(backoff_ms);
                backoff_ms = std::min(max_backoff_ms, backoff_ms * 2);
            }
            continue;
        }

        // Send HTTP/1.1 GET request with bounded timeout.
        std::string host_hdr = (url.host.find(':') != std::string::npos)
                                   ? ("[" + url.host + "]")
                                   : url.host;
        if (url.port != 80) {
            host_hdr += ":" + port_str;
        }
        const std::string req = "GET " + url.path + " HTTP/1.1\r\n"
                                "Host: " + host_hdr + "\r\n"
                                "User-Agent: TEFDeck/1.0\r\n"
                                "Accept: */*\r\n"
                                "Connection: close\r\n\r\n";

        size_t sent = 0;
        bool write_ok = true;
        const int send_budget_ms = std::max(500, cfg.connect_timeout_ms);
        const auto send_start = std::chrono::steady_clock::now();
        while (sent < req.size() && !stop_requested_.load()) {
            const auto elapsed_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now() - send_start)
                                        .count();
            if (elapsed_ms >= send_budget_ms) {
                write_ok = false;
                std::lock_guard<std::mutex> lock(data_mutex_);
                status_.last_error = "HTTP audio request send timed out";
                break;
            }
            const int pr = pollSock(sock, false, true, 150);
            if (pr < 0) {
                write_ok = false;
                break;
            }
            if (pr == 0) continue;
            const auto n = ::send(sock, req.data() + sent,
                                  static_cast<int>(req.size() - sent), kSendFlags);
            if (n > 0) {
                sent += static_cast<size_t>(n);
            } else if (n == 0 || !isWouldBlock()) {
                write_ok = false;
                break;
            }
        }

        if (write_ok && !stop_requested_.load()) {
            std::string header_buf;
            header_buf.reserve(1024);
            bool headers_done = false;
            bool is_chunked = false;
            bool big_endian_pcm = false;
            std::unique_ptr<ChunkedDecoder> chunked;
            std::unique_ptr<PcmStreamParser> pcm_parser;
            std::vector<uint8_t> decoded_bytes;
            std::vector<float> stereo_out;
            uint8_t recv_buf[4096];

            auto feedPcmChecked = [&](const uint8_t* ptr, size_t len) -> bool {
                stereo_out.clear();
                if (!pcm_parser->feed(ptr, len, &stereo_out)) {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    status_.last_error = "Malformed or oversized WAV header (>64 KiB)";
                    return false;
                }
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    status_.sample_rate = pcm_parser->sampleRate();
                    status_.channels = pcm_parser->channels();
                }
                if (!stereo_out.empty()) {
                    pushStereoFrames(stereo_out.data(), stereo_out.size() / 2U);
                }
                return true;
            };

            while (!stop_requested_.load()) {
                const int pr = pollSock(sock, true, false, 150);
                if (pr < 0) break;
                if (pr == 0) continue;

                const auto n = ::recv(sock, reinterpret_cast<char*>(recv_buf),
                                      static_cast<int>(sizeof(recv_buf)), 0);
                if (n <= 0) {
                    if (n < 0 && isWouldBlock()) continue;
                    break;
                }

                const uint8_t* payload = recv_buf;
                size_t payload_len = static_cast<size_t>(n);

                if (!headers_done) {
                    header_buf.append(reinterpret_cast<const char*>(recv_buf), payload_len);
                    const size_t sep = header_buf.find("\r\n\r\n");
                    if (sep == std::string::npos) {
                        if (header_buf.size() > 8192) {
                            std::lock_guard<std::mutex> lock(data_mutex_);
                            status_.last_error = "HTTP audio response header too large";
                            break;
                        }
                        continue;
                    }
                    const std::string hdrs = header_buf.substr(0, sep);
                    const size_t first_eol = hdrs.find("\r\n");
                    const std::string status_line =
                        (first_eol == std::string::npos) ? hdrs : hdrs.substr(0, first_eol);
                    if (!isHttp200StatusLine(status_line)) {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        status_.last_error = "HTTP audio rejected: " + status_line;
                        break;
                    }
                    parseHttpResponseHeaders(hdrs, &is_chunked, &big_endian_pcm);
                    if (is_chunked) {
                        chunked = std::make_unique<ChunkedDecoder>();
                    }
                    pcm_parser = std::make_unique<PcmStreamParser>(big_endian_pcm);
                    headers_done = true;
                    backoff_ms = std::max(100, cfg.reconnect_initial_ms);
                    {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        status_.connected = true;
                        status_.last_error.clear();
                    }

                    const size_t body_off = sep + 4;
                    if (body_off < header_buf.size()) {
                        const std::string rem = header_buf.substr(body_off);
                        decoded_bytes.clear();
                        if (is_chunked) {
                            const auto r = chunked->feed(
                                reinterpret_cast<const uint8_t*>(rem.data()), rem.size(),
                                &decoded_bytes);
                            if (r == ChunkedDecoder::Result::Error) break;
                            if (!feedPcmChecked(decoded_bytes.data(), decoded_bytes.size())) break;
                            if (r == ChunkedDecoder::Result::Eof) break;
                        } else {
                            if (!feedPcmChecked(reinterpret_cast<const uint8_t*>(rem.data()),
                                                rem.size())) {
                                break;
                            }
                        }
                    }
                    header_buf.clear();
                    continue;
                }

                // Streaming body bytes.
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    status_.packets_received++;
                }
                if (is_chunked) {
                    decoded_bytes.clear();
                    const auto r = chunked->feed(payload, payload_len, &decoded_bytes);
                    if (r == ChunkedDecoder::Result::Error) break;
                    if (!decoded_bytes.empty() &&
                        !feedPcmChecked(decoded_bytes.data(), decoded_bytes.size())) {
                        break;
                    }
                    if (r == ChunkedDecoder::Result::Eof) break;
                } else {
                    if (!feedPcmChecked(payload, payload_len)) break;
                }
            }
        }

        setActiveSocket(static_cast<intptr_t>(kInvalidSock));
        closeSock(sock);
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            status_.connected = false;
        }
        if (!stop_requested_.load()) {
            waitInterruptibleMs(backoff_ms);
            backoff_ms = std::min(max_backoff_ms, backoff_ms * 2);
        }
    }
    running_.store(false);
}

void NetAudioReceiver::runRtpPushLoop(NetAudioConfig cfg)
{
    NativeSocket sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock == kInvalidSock) {
        std::lock_guard<std::mutex> lock(data_mutex_);
        status_.running = false;
        status_.last_error = "Failed to create UDP socket for RTP";
        running_.store(false);
        return;
    }

    int reuse = 1;
    (void)::setsockopt(sock, SOL_SOCKET, SO_REUSEADDR,
                       reinterpret_cast<const char*>(&reuse), sizeof(reuse));
    setNonBlocking(sock);

    struct sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(cfg.rtp_port);
    if (::bind(sock, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        closeSock(sock);
        std::lock_guard<std::mutex> lock(data_mutex_);
        status_.running = false;
        status_.last_error = "Failed to bind UDP port " + std::to_string(cfg.rtp_port);
        running_.store(false);
        return;
    }

    struct sockaddr_in bound {};
    socklen_t blen = sizeof(bound);
    uint16_t actual_port = cfg.rtp_port;
    if (::getsockname(sock, reinterpret_cast<struct sockaddr*>(&bound), &blen) == 0) {
        actual_port = ntohs(bound.sin_port);
    }
    setActiveSocket(static_cast<intptr_t>(sock));
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        status_.bound_rtp_port = actual_port;
        status_.endpoint = "udp://0.0.0.0:" + std::to_string(actual_port);
        status_.last_error.clear();
    }

    // Small reorder window for out-of-order UDP packets (up to 6 packets = 30 ms).
    bool have_seq = false;
    uint16_t expected_seq = 0;
    uint32_t active_ssrc = 0;
    size_t last_pkt_frames = 240;
    std::map<uint16_t, std::vector<float>> reorder_buf;

    auto emitStereo = [&](const std::vector<float>& pcm) {
        if (!pcm.empty()) {
            last_pkt_frames = pcm.size() / 2U;
            pushStereoFrames(pcm.data(), last_pkt_frames);
        }
    };

    uint8_t pkt_buf[4096];
    std::vector<float> decoded;
    while (!stop_requested_.load()) {
        const int pr = pollSock(sock, true, false, 100);
        if (pr < 0) break;
        if (pr == 0) continue;

        const auto n = ::recvfrom(sock, reinterpret_cast<char*>(pkt_buf),
                                  static_cast<int>(sizeof(pkt_buf)), 0, nullptr, nullptr);
        if (n <= 0) {
            if (n < 0 && isWouldBlock()) continue;
            break;
        }

        RtpPacketView rtp;
        if (!parseRtpL16Packet(pkt_buf, static_cast<size_t>(n), &rtp)) {
            continue;
        }

        decoded.clear();
        const bool mono = (rtp.payload_type == 11);
        decodeL16BigEndianToStereoFloat(rtp.payload, rtp.payload_bytes, mono, &decoded);
        if (decoded.empty()) continue;

        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            status_.connected = true;
            status_.packets_received++;
        }

        // Reset sequence tracking on first packet or SSRC stream restart.
        if (!have_seq || rtp.ssrc != active_ssrc) {
            have_seq = true;
            active_ssrc = rtp.ssrc;
            expected_seq = static_cast<uint16_t>(rtp.seq + 1U);
            reorder_buf.clear();
            emitStereo(decoded);
            continue;
        }

        const int16_t diff = static_cast<int16_t>(rtp.seq - expected_seq);
        if (diff == 0) {
            emitStereo(decoded);
            expected_seq = static_cast<uint16_t>(expected_seq + 1U);
            // Drain any consecutive buffered packets now ready.
            while (!reorder_buf.empty()) {
                auto it = reorder_buf.find(expected_seq);
                if (it == reorder_buf.end()) break;
                emitStereo(it->second);
                reorder_buf.erase(it);
                expected_seq = static_cast<uint16_t>(expected_seq + 1U);
            }
        } else if (diff < 0) {
            // Late/duplicate packet already passed.
            std::lock_guard<std::mutex> lock(data_mutex_);
            status_.packets_reordered++;
        } else if (diff <= 6) {
            // Slightly ahead (reordered or lost packet): hold in small reorder window.
            reorder_buf[rtp.seq] = decoded;
            // If window grew past 3 buffered packets, advance across the missing gap.
            if (reorder_buf.size() >= 3) {
                while (reorder_buf.find(expected_seq) == reorder_buf.end()) {
                    {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        status_.packets_lost++;
                    }
                    // Smooth silence fill for missing 5 ms frame.
                    const std::vector<float> gap(last_pkt_frames * 2U, 0.0f);
                    pushStereoFrames(gap.data(), last_pkt_frames);
                    expected_seq = static_cast<uint16_t>(expected_seq + 1U);
                }
                while (!reorder_buf.empty()) {
                    auto it = reorder_buf.find(expected_seq);
                    if (it == reorder_buf.end()) break;
                    emitStereo(it->second);
                    reorder_buf.erase(it);
                    expected_seq = static_cast<uint16_t>(expected_seq + 1U);
                }
            }
        } else {
            // Large gap (> 6 packets): count losses, conceal up to 20 ms, and resync.
            const uint32_t lost = static_cast<uint32_t>(diff);
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                status_.packets_lost += lost;
            }
            const size_t fill_pkts = std::min<size_t>(lost, 4U);
            const std::vector<float> gap(last_pkt_frames * fill_pkts * 2U, 0.0f);
            pushStereoFrames(gap.data(), last_pkt_frames * fill_pkts);
            reorder_buf.clear();
            emitStereo(decoded);
            expected_seq = static_cast<uint16_t>(rtp.seq + 1U);
        }
    }

    setActiveSocket(static_cast<intptr_t>(kInvalidSock));
    closeSock(sock);
    running_.store(false);
}

} // namespace tefconsole::audio
