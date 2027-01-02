#include "tefdeck/audio/net_audio_receiver.h"

#include "tefdeck/protocol/protocol.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>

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

namespace tefdeck::audio {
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


uint64_t readBe64(const uint8_t* p)
{
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v = (v << 8) | static_cast<uint64_t>(p[i]);
    }
    return v;
}

uint32_t randomU32()
{
    static thread_local std::mt19937 rng(std::random_device{}());
    return rng();
}

std::string base64Encode(const uint8_t* data, size_t len)
{
    static const char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2U) / 3U) * 4U);
    size_t i = 0;
    while (i + 3U <= len) {
        const uint32_t v = (static_cast<uint32_t>(data[i]) << 16) |
                           (static_cast<uint32_t>(data[i + 1]) << 8) |
                           static_cast<uint32_t>(data[i + 2]);
        out.push_back(kTable[(v >> 18) & 63U]);
        out.push_back(kTable[(v >> 12) & 63U]);
        out.push_back(kTable[(v >> 6) & 63U]);
        out.push_back(kTable[v & 63U]);
        i += 3U;
    }
    if (i < len) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1U < len) ? data[i + 1] : 0U;
        const uint32_t v = (b0 << 16) | (b1 << 8);
        out.push_back(kTable[(v >> 18) & 63U]);
        out.push_back(kTable[(v >> 12) & 63U]);
        out.push_back((i + 1U < len) ? kTable[(v >> 6) & 63U] : '=');
        out.push_back('=');
    }
    return out;
}

std::string jsonEscape(const std::string& s)
{
    std::string out;
    out.reserve(s.size() + 8U);
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

std::string extractQueryParam(const std::string& path, const std::string& key)
{
    const size_t q = path.find('?');
    if (q == std::string::npos) return {};
    const std::string query = path.substr(q + 1U);
    size_t pos = 0;
    while (pos <= query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string part = query.substr(pos, amp == std::string::npos ? std::string::npos
                                                                             : amp - pos);
        if (part.size() > key.size() && part.compare(0, key.size(), key) == 0 &&
            part[key.size()] == '=') {
            return part.substr(key.size() + 1U);
        }
        if (amp == std::string::npos) break;
        pos = amp + 1U;
    }
    return {};
}

std::string withQueryParam(const std::string& path, const std::string& key,
                           const std::string& value)
{
    std::string base = path;
    std::string query;
    const size_t q = base.find('?');
    if (q != std::string::npos) {
        query = base.substr(q + 1U);
        base.resize(q);
    }
    std::string out_query;
    size_t pos = 0;
    bool replaced = false;
    while (pos <= query.size()) {
        const size_t amp = query.find('&', pos);
        const std::string part = query.substr(pos, amp == std::string::npos ? std::string::npos
                                                                             : amp - pos);
        if (!part.empty()) {
            if (part.size() > key.size() && part.compare(0, key.size(), key) == 0 &&
                part[key.size()] == '=') {
                out_query += key + "=" + value;
                replaced = true;
            } else {
                out_query += part;
            }
            if (amp != std::string::npos) out_query.push_back('&');
        }
        if (amp == std::string::npos) break;
        pos = amp + 1U;
    }
    if (!replaced) {
        if (!out_query.empty()) out_query.push_back('&');
        out_query += key + "=" + value;
    }
    return out_query.empty() ? base : (base + "?" + out_query);
}

bool parseSafeAudioUrlWithScheme(const std::string& url, const char* scheme,
                                 const char* default_path, ParsedAudioUrl* out,
                                 std::string* err)
{
    if (out == nullptr) return false;
    const std::string trimmed = trimAscii(url);
    if (trimmed.empty() || trimmed.size() > 1024) {
        if (err) *err = "Audio URL is empty or too long";
        return false;
    }
    for (unsigned char c : trimmed) {
        if (c <= 0x20 || c == 0x7F) {
            if (err) *err = "Audio URL contains invalid whitespace or control characters";
            return false;
        }
    }
    const std::string scheme_str = scheme;
    const std::string low_prefix = toLowerAscii(trimmed.substr(0, scheme_str.size()));
    if (trimmed.size() <= scheme_str.size() || low_prefix != scheme_str) {
        if (err) *err = std::string("Audio URL must begin with ") + scheme_str;
        return false;
    }

    const std::string rest = trimmed.substr(scheme_str.size());
    const size_t slash = rest.find('/');
    const std::string authority = (slash == std::string::npos) ? rest : rest.substr(0, slash);
    std::string path = (slash == std::string::npos) ? default_path : rest.substr(slash);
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
    if (path.empty()) path = default_path;
    out->host = host;
    out->port = port;
    out->path = path;
    return true;
}

bool verifyWebSocketAccept(const std::string& key, const std::string& headers)
{
    const std::string hex = tefdeck::protocol::sha1Hex(
        key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
    if (hex.size() != 40U) return false;
    std::vector<uint8_t> digest(20U);
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < digest.size(); ++i) {
        const int hi = hexVal(hex[i * 2U]);
        const int lo = hexVal(hex[i * 2U + 1U]);
        if (hi < 0 || lo < 0) return false;
        digest[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    const std::string expected = base64Encode(digest.data(), digest.size());
    size_t pos = 0;
    bool first_line = true;
    while (pos < headers.size()) {
        size_t eol = headers.find("\r\n", pos);
        if (eol == std::string::npos) eol = headers.size();
        const std::string line = headers.substr(pos, eol - pos);
        pos = (eol + 2U <= headers.size()) ? (eol + 2U) : headers.size();
        if (first_line) {
            first_line = false;
            continue;
        }
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string name = toLowerAscii(trimAscii(line.substr(0, colon)));
        if (name == "sec-websocket-accept") {
            return trimAscii(line.substr(colon + 1U)) == expected;
        }
    }
    return false;
}

const int16_t kImaStepTable[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,
    16,    17,    19,    21,    23,    25,    28,    31,
    34,    37,    41,    45,    50,    55,    60,    66,
    73,    80,    88,    97,    107,   118,   130,   143,
    157,   173,   190,   209,   230,   253,   279,   307,
    337,   371,   408,   449,   494,   544,   598,   658,
    724,   796,   876,   963,   1060,  1166,  1282,  1411,
    1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,
    3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,
    7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767,
};

const int8_t kImaIndexTable[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8,
};

int32_t clampImaPred(int32_t v)
{
    if (v > 32767) return 32767;
    if (v < -32768) return -32768;
    return v;
}

int clampImaIndex(int v)
{
    if (v < 0) return 0;
    if (v > 88) return 88;
    return v;
}

int16_t decodeImaNibble(uint8_t nibble, int32_t* pred, int* index)
{
    const int32_t step = kImaStepTable[*index];
    int32_t delta = step >> 3;
    if (nibble & 4U) delta += step;
    if (nibble & 2U) delta += step >> 1;
    if (nibble & 1U) delta += step >> 2;
    if (nibble & 8U) {
        *pred = clampImaPred(*pred - delta);
    } else {
        *pred = clampImaPred(*pred + delta);
    }
    *index = clampImaIndex(*index + kImaIndexTable[nibble & 0x0FU]);
    return static_cast<int16_t>(*pred);
}

} // namespace

const char* netAudioModeName(NetAudioMode mode)
{
    switch (mode) {
    case NetAudioMode::HttpPull: return "http_pull";
    case NetAudioMode::RtpPush: return "rtp_push";
    case NetAudioMode::WsPull: return "ws_pull";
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
    if (low == "ws" || low == "ws_pull" || low == "websocket" || low == "wss_pull") {
        *out = NetAudioMode::WsPull;
        return true;
    }
    return false;
}

bool parseSafeHttpAudioUrl(const std::string& url, ParsedAudioUrl* out, std::string* err)
{
    return parseSafeAudioUrlWithScheme(url, "http://", "/audio", out, err);
}

bool parseSafeWsAudioUrl(const std::string& url, ParsedAudioUrl* out, std::string* err)
{
    return parseSafeAudioUrlWithScheme(url, "ws://", "/ws/audio", out, err);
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

std::string defaultWsAudioUrlForHost(const std::string& host)
{
    const std::string h = trimAscii(host);
    if (h.empty()) return "";
    if (h.find(':') != std::string::npos && h.front() != '[') {
        return "ws://[" + h + "]/ws/audio";
    }
    return "ws://" + h + "/ws/audio";
}

WsFrameParseResult parseWsFrameHeader(const uint8_t* data, size_t len,
                                      WsFrameHeader* out, size_t max_payload)
{
    if (data == nullptr || out == nullptr) return WsFrameParseResult::Error;
    if (len < 2U) return WsFrameParseResult::NeedMore;
    const uint8_t b0 = data[0];
    const uint8_t b1 = data[1];
    if ((b0 & 0x70U) != 0U) return WsFrameParseResult::Error; // RSV bits must be zero
    const uint8_t opcode = b0 & 0x0FU;
    const bool masked = (b1 & 0x80U) != 0U;
    const uint8_t len7 = b1 & 0x7FU;
    size_t off = 2U;
    uint64_t plen = len7;
    if (len7 == 126U) {
        if (len < 4U) return WsFrameParseResult::NeedMore;
        plen = readBe16(data + 2U);
        off = 4U;
    } else if (len7 == 127U) {
        if (len < 10U) return WsFrameParseResult::NeedMore;
        plen = readBe64(data + 2U);
        if ((plen & (1ULL << 63)) != 0ULL) return WsFrameParseResult::Error;
        off = 10U;
    }
    if (opcode >= 0x8U) {
        if (!((b0 & 0x80U) != 0U) || plen > 125ULL) return WsFrameParseResult::Error;
    }
    if (plen > static_cast<uint64_t>(max_payload)) return WsFrameParseResult::Error;
    uint8_t mask[4] = {0, 0, 0, 0};
    if (masked) {
        if (len < off + 4U) return WsFrameParseResult::NeedMore;
        std::memcpy(mask, data + off, 4U);
        off += 4U;
    }
    if (len < off + static_cast<size_t>(plen)) return WsFrameParseResult::NeedMore;
    out->fin = (b0 & 0x80U) != 0U;
    out->opcode = opcode;
    out->masked = masked;
    std::memcpy(out->mask, mask, 4U);
    out->payload_len = plen;
    out->header_len = off;
    return WsFrameParseResult::Ok;
}

std::vector<uint8_t> buildWsClientFrame(uint8_t opcode, const uint8_t* payload,
                                        size_t len, uint32_t mask)
{
    std::vector<uint8_t> out;
    out.push_back(static_cast<uint8_t>(0x80U | (opcode & 0x0FU)));
    if (len < 126U) {
        out.push_back(static_cast<uint8_t>(0x80U | static_cast<uint8_t>(len)));
    } else if (len <= 0xFFFFU) {
        out.push_back(0x80U | 126U);
        out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFU));
        out.push_back(static_cast<uint8_t>(len & 0xFFU));
    } else {
        out.push_back(0x80U | 127U);
        for (int i = 7; i >= 0; --i) {
            out.push_back(static_cast<uint8_t>((static_cast<uint64_t>(len) >> (i * 8)) & 0xFFU));
        }
    }
    const uint8_t mask_bytes[4] = {
        static_cast<uint8_t>(mask & 0xFFU),
        static_cast<uint8_t>((mask >> 8) & 0xFFU),
        static_cast<uint8_t>((mask >> 16) & 0xFFU),
        static_cast<uint8_t>((mask >> 24) & 0xFFU),
    };
    out.insert(out.end(), mask_bytes, mask_bytes + 4);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(static_cast<uint8_t>((payload ? payload[i] : 0U) ^
                                           mask_bytes[i & 3U]));
    }
    return out;
}

bool parseWsCloseCode(const uint8_t* payload, size_t len, uint16_t* code)
{
    if (code != nullptr) *code = 1005;
    if (payload == nullptr || len < 2U) return false;
    if (code != nullptr) *code = readBe16(payload);
    return true;
}

bool parseWsAudioPacket(const uint8_t* msg, size_t len, WsAudioPacketView* out)
{
    if (msg == nullptr || out == nullptr || len < 8U) return false;
    if (msg[0] != 0x54U) return false;
    const uint16_t payload_len = readLe16(msg + 6U);
    if (payload_len > 1920U) return false;
    if (len < 8U + static_cast<size_t>(payload_len)) return false;
    out->flags = msg[1];
    out->seq = readLe16(msg + 2U);
    out->raw_iq = msg[4];
    out->payload_len = payload_len;
    out->payload = msg + 8U;
    return true;
}

bool decodeImaAdpcmBlock(const uint8_t* block, size_t len,
                         std::vector<int16_t>* out_interleaved,
                         uint16_t* out_frames)
{
    if (out_frames != nullptr) *out_frames = 0;
    if (block == nullptr || out_interleaved == nullptr || len < 16U) return false;
    if (block[0] != 'I' || block[1] != 'A' || block[2] != 'D' || block[3] != 'P') {
        return false;
    }
    if (block[4] != 1U) return false;
    const uint16_t frames = readLe16(block + 6U);
    if (frames == 0U || frames > 480U) return false;
    if (len < 16U + static_cast<size_t>(frames)) return false;
    int idx_l = block[10];
    int idx_r = block[14];
    if (idx_l > 88 || idx_r > 88) return false;
    int32_t pred_l = static_cast<int16_t>(readLe16(block + 8U));
    int32_t pred_r = static_cast<int16_t>(readLe16(block + 12U));

    out_interleaved->resize(static_cast<size_t>(frames) * 2U);
    const uint8_t* payload = block + 16U;
    for (size_t i = 0; i < frames; ++i) {
        const uint8_t byte = payload[i];
        const int16_t l = decodeImaNibble(byte & 0x0FU, &pred_l, &idx_l);
        const int16_t r = decodeImaNibble((byte >> 4) & 0x0FU, &pred_r, &idx_r);
        (*out_interleaved)[i * 2U] = l;
        (*out_interleaved)[i * 2U + 1U] = r;
    }
    if (out_frames != nullptr) *out_frames = frames;
    return true;
}

void WsAudioPacketDecoder::reset()
{
    stats_ = WsAudioDecodeStats {};
}

bool WsAudioPacketDecoder::feed(const uint8_t* msg, size_t len, std::vector<float>* out_stereo)
{
    if (out_stereo != nullptr) out_stereo->clear();
    WsAudioPacketView pkt;
    if (!parseWsAudioPacket(msg, len, &pkt)) {
        stats_.invalid_packets++;
        return false;
    }
    if (stats_.has_seq) {
        const uint16_t expected = static_cast<uint16_t>(stats_.last_seq + 1U);
        const int16_t gap = static_cast<int16_t>(pkt.seq - expected);
        if (gap > 0) {
            stats_.dropped_packets += static_cast<uint64_t>(gap);
        }
    }
    stats_.has_seq = true;
    stats_.last_seq = pkt.seq;
    stats_.packets++;
    stats_.last_packet_adpcm = (pkt.flags & 1U) != 0U;
    stats_.last_payload_len = pkt.payload_len;

    const float gain = pkt.raw_iq == 1U ? kRawIqGain : 1.0f;
    size_t frames = 0;
    if (stats_.last_packet_adpcm) {
        std::vector<int16_t> pcm16;
        uint16_t got_frames = 0;
        if (!decodeImaAdpcmBlock(pkt.payload, pkt.payload_len, &pcm16, &got_frames)) {
            stats_.invalid_packets++;
            stats_.packets--; // Malformed packets do not count as valid audio packets
            return false;
        }
        frames = got_frames;
        if (out_stereo != nullptr) {
            out_stereo->resize(frames * 2U);
            for (size_t i = 0; i < out_stereo->size(); ++i) {
                float v = static_cast<float>(pcm16[i]) / 32768.0f * gain;
                v = std::clamp(v, -1.0f, 1.0f);
                (*out_stereo)[i] = v;
            }
        }
    } else {
        frames = pkt.payload_len / 4U;
        if (out_stereo != nullptr) {
            out_stereo->resize(frames * 2U);
            for (size_t i = 0; i < frames; ++i) {
                const int16_t l = static_cast<int16_t>(readLe16(pkt.payload + i * 4U));
                const int16_t r = static_cast<int16_t>(readLe16(pkt.payload + i * 4U + 2U));
                float fl = static_cast<float>(l) / 32768.0f * gain;
                float fr = static_cast<float>(r) / 32768.0f * gain;
                (*out_stereo)[i * 2U] = std::clamp(fl, -1.0f, 1.0f);
                (*out_stereo)[i * 2U + 1U] = std::clamp(fr, -1.0f, 1.0f);
            }
        }
    }
    stats_.frames += frames;
    return true;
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
    const bool http_mode = config.mode == NetAudioMode::HttpPull;
    const bool ws_mode = config.mode == NetAudioMode::WsPull;
    if ((http_mode && !parseSafeHttpAudioUrl(config.http_url, &parsed_url, &url_err)) ||
        (ws_mode && !parseSafeWsAudioUrl(config.http_url, &parsed_url, &url_err))) {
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
        } else if (config.mode == NetAudioMode::WsPull) {
            // Keep only host/port/path in status; never store tokens in status or logs.
            status_.endpoint = "ws://" + parsed_url.host + ":" +
                               std::to_string(parsed_url.port) + parsed_url.path;
        } else {
            status_.endpoint = "udp://0.0.0.0:" + std::to_string(config.rtp_port);
        }
    }

    stop_requested_.store(false);
    running_.store(true);
    if (config.mode == NetAudioMode::HttpPull) {
        worker_ = std::thread(&NetAudioReceiver::runHttpPullLoop, this, config, parsed_url);
    } else if (config.mode == NetAudioMode::WsPull) {
        worker_ = std::thread(&NetAudioReceiver::runWsPullLoop, this, config, parsed_url);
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

intptr_t NetAudioReceiver::openTcpConnection(const std::string& host, uint16_t port,
                                            int timeout_ms, std::string* err)
{
    struct addrinfo* res = nullptr;
    const std::string port_str = std::to_string(port);
    if (!resolveAddressInterruptible(host, port_str, timeout_ms, stop_requested_, &res)) {
        if (err) *err = "DNS lookup failed or timed out for " + host;
        return -1;
    }
    NativeSocket result = kInvalidSock;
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
            const int budget = std::max(500, timeout_ms);
            while (waited < budget && !stop_requested_.load()) {
                const int pr = pollSock(cand, false, true, 50);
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
                waited += 50;
            }
        }
        if (ok) {
            result = cand;
            break;
        }
        setActiveSocket(static_cast<intptr_t>(kInvalidSock));
        closeSock(cand);
    }
    ::freeaddrinfo(res);
    if (result == kInvalidSock) {
        if (err) *err = "Unable to connect to " + host + ":" + port_str;
        return -1;
    }
    return static_cast<intptr_t>(result);
}

bool NetAudioReceiver::sendAllSocket(intptr_t sock, const void* data, size_t len, int timeout_ms)
{
    if (sock < 0 || data == nullptr) return false;
    const NativeSocket s = static_cast<NativeSocket>(sock);
    const uint8_t* ptr = static_cast<const uint8_t*>(data);
    size_t sent = 0;
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(100, timeout_ms));
    while (sent < len && !stop_requested_.load()) {
        if (std::chrono::steady_clock::now() > deadline) return false;
        const int pr = pollSock(s, false, true, 50);
        if (pr < 0) return false;
        if (pr == 0) continue;
        const auto n = ::send(s, reinterpret_cast<const char*>(ptr + sent),
                              static_cast<int>(std::min<size_t>(len - sent, 1U << 20)), kSendFlags);
        if (n > 0) {
            sent += static_cast<size_t>(n);
        } else if (n == 0 || !isWouldBlock()) {
            return false;
        }
    }
    return sent == len;
}

bool NetAudioReceiver::fetchAuthToken(const std::string& host, uint16_t port,
                                      const std::string& password, std::string* token,
                                      std::string* err)
{
    if (token != nullptr) token->clear();
    std::string conn_err;
    intptr_t sock = openTcpConnection(host, port, 4000, &conn_err);
    if (sock < 0) {
        if (err) *err = "Auth login failed: " + conn_err;
        return false;
    }
    const std::string host_hdr = (host.find(':') != std::string::npos && host.front() != '[')
                                     ? ("[" + host + (port != 80 ? ":" + std::to_string(port) : "") + "]")
                                     : (host + (port != 80 ? ":" + std::to_string(port) : ""));
    const std::string body = "{\"password\":\"" + jsonEscape(password) + "\"}";
    const std::string req = "POST /api/auth/login HTTP/1.1\r\n"
                            "Host: " + host_hdr + "\r\n"
                            "Content-Type: application/json\r\n"
                            "Accept: application/json\r\n"
                            "Content-Length: " + std::to_string(body.size()) + "\r\n"
                            "Connection: close\r\n\r\n" + body;
    bool ok = sendAllSocket(sock, req.data(), req.size(), 4000);
    std::string response;
    if (ok) {
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4000);
        uint8_t buf[2048];
        while (!stop_requested_.load() && std::chrono::steady_clock::now() < deadline &&
               response.size() < 16384U) {
            const int pr = pollSock(static_cast<NativeSocket>(sock), true, false, 100);
            if (pr < 0) break;
            if (pr == 0) continue;
            const auto n = ::recv(static_cast<NativeSocket>(sock), reinterpret_cast<char*>(buf),
                                  static_cast<int>(sizeof(buf)), 0);
            if (n > 0) {
                response.append(reinterpret_cast<const char*>(buf), static_cast<size_t>(n));
                const size_t hdr_end = response.find("\r\n\r\n");
                const size_t tok_pos = response.find("\"token\"");
                if (hdr_end != std::string::npos && tok_pos != std::string::npos &&
                    response.find('}', tok_pos) != std::string::npos) {
                    break;
                }
            } else if (n == 0) {
                break;
            } else if (!isWouldBlock()) {
                break;
            }
        }
    }
    setActiveSocket(static_cast<intptr_t>(kInvalidSock));
    closeSock(static_cast<NativeSocket>(sock));
    if (!ok) {
        if (err) *err = "Auth login request send failed";
        return false;
    }
    const size_t eol = response.find("\r\n");
    const std::string status_line = eol == std::string::npos ? response : response.substr(0, eol);
    size_t sp = status_line.find(' ');
    int status_code = 0;
    if (sp != std::string::npos) {
        status_code = std::atoi(status_line.c_str() + sp + 1);
    }
    if (status_code != 200) {
        if (err) *err = "Auth login rejected: " + status_line;
        return false;
    }
    const std::string body_part = response;
    const size_t key_pos = body_part.find("\"token\"");
    if (key_pos == std::string::npos) {
        if (err) *err = "Auth login response missing token";
        return false;
    }
    const size_t colon = body_part.find(':', key_pos + 7U);
    if (colon == std::string::npos) {
        if (err) *err = "Auth login response missing token";
        return false;
    }
    const size_t quote = body_part.find('"', colon + 1U);
    if (quote == std::string::npos) {
        if (err) *err = "Auth login response missing token";
        return false;
    }
    const size_t endq = body_part.find('"', quote + 1U);
    if (endq == std::string::npos || endq <= quote + 1U) {
        if (err) *err = "Auth login response missing token";
        return false;
    }
    const std::string tok = body_part.substr(quote + 1U, endq - quote - 1U);
    bool hex_ok = tok.size() == 32U;
    for (char c : tok) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) {
            hex_ok = false;
            break;
        }
    }
    if (!hex_ok) {
        if (err) *err = "Auth login returned invalid token";
        return false;
    }
    if (token != nullptr) *token = tok;
    return true;
}

void NetAudioReceiver::runWsPullLoop(NetAudioConfig cfg, ParsedAudioUrl url)
{
    int backoff_ms = std::max(100, cfg.reconnect_initial_ms);
    const int max_backoff_ms = std::max(backoff_ms, cfg.reconnect_max_ms);
    std::string token = extractQueryParam(url.path, "token");
    bool need_login = token.empty() && !cfg.password.empty();
    bool exit_loop = false;
    WsAudioPacketDecoder decoder;
    uint64_t prev_packets = 0;
    uint64_t prev_dropped = 0;
    uint64_t prev_invalid = 0;
    int short_session_streak = 0;

    auto sleepBackoff = [&]() {
        if (stop_requested_.load()) return;
        waitInterruptibleMs(backoff_ms);
        backoff_ms = std::min(max_backoff_ms, backoff_ms * 2);
    };

    while (!stop_requested_.load() && !exit_loop) {
        if (need_login) {
            std::string err;
            std::string fresh;
            if (!fetchAuthToken(url.host, url.port, cfg.password, &fresh, &err)) {
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    status_.connected = false;
                    status_.last_error = err;
                }
                sleepBackoff();
                continue;
            }
            token = fresh;
            need_login = false;
        }

        std::string connect_err;
        intptr_t sock = openTcpConnection(url.host, url.port, cfg.connect_timeout_ms, &connect_err);
        if (sock < 0) {
            if (!stop_requested_.load()) {
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    status_.connected = false;
                    status_.last_error = connect_err;
                }
                sleepBackoff();
            }
            continue;
        }

        std::string path = url.path.empty() ? std::string("/ws/audio") : url.path;
        if (!token.empty()) {
            path = withQueryParam(path, "token", token);
        }
        const std::string host_hdr = (url.host.find(':') != std::string::npos &&
                                      url.host.front() != '[')
                                         ? ("[" + url.host + "]" +
                                            (url.port != 80 ? ":" + std::to_string(url.port) : ""))
                                         : (url.host +
                                            (url.port != 80 ? ":" + std::to_string(url.port) : ""));
        uint8_t key_bytes[16];
        for (size_t i = 0; i < sizeof(key_bytes); i += 4U) {
            const uint32_t r = randomU32();
            for (size_t j = 0; j < 4U && i + j < sizeof(key_bytes); ++j) {
                key_bytes[i + j] = static_cast<uint8_t>((r >> (j * 8U)) & 0xFFU);
            }
        }
        const std::string ws_key = base64Encode(key_bytes, sizeof(key_bytes));
        const std::string req = "GET " + path + " HTTP/1.1\r\n"
                                "Host: " + host_hdr + "\r\n"
                                "Upgrade: websocket\r\n"
                                "Connection: Upgrade\r\n"
                                "Sec-WebSocket-Key: " + ws_key + "\r\n"
                                "Sec-WebSocket-Version: 13\r\n"
                                "User-Agent: TEFDeck/1.0\r\n\r\n";

        bool handshake_sent = sendAllSocket(sock, req.data(), req.size(),
                                            std::max(1000, cfg.connect_timeout_ms));
        std::string hdr_buf;
        std::vector<uint8_t> ws_buf;
        bool got_headers = false;
        bool accept_ok = false;
        int status_code = 0;
        if (handshake_sent) {
            const auto deadline = std::chrono::steady_clock::now() +
                                  std::chrono::milliseconds(std::max(1500, cfg.connect_timeout_ms));
            uint8_t buf[4096];
            while (!stop_requested_.load() && std::chrono::steady_clock::now() < deadline &&
                   hdr_buf.size() < 8192U) {
                const int pr = pollSock(static_cast<NativeSocket>(sock), true, false, 100);
                if (pr < 0) break;
                if (pr == 0) continue;
                const auto n = ::recv(static_cast<NativeSocket>(sock), reinterpret_cast<char*>(buf),
                                      static_cast<int>(sizeof(buf)), 0);
                if (n <= 0) {
                    if (n < 0 && isWouldBlock()) continue;
                    break;
                }
                hdr_buf.append(reinterpret_cast<const char*>(buf), static_cast<size_t>(n));
                const size_t sep = hdr_buf.find("\r\n\r\n");
                if (sep != std::string::npos) {
                    const std::string headers_part = hdr_buf.substr(0, sep);
                    const std::string status_line = headers_part.substr(0, headers_part.find("\r\n"));
                    const size_t sp = status_line.find(' ');
                    status_code = sp == std::string::npos ? 0
                                                          : std::atoi(status_line.c_str() + sp + 1);
                    accept_ok = verifyWebSocketAccept(ws_key, headers_part);
                    const size_t body_off = sep + 4U;
                    if (body_off < hdr_buf.size()) {
                        ws_buf.assign(hdr_buf.begin() + static_cast<long>(body_off), hdr_buf.end());
                    }
                    got_headers = true;
                    break;
                }
            }
        }

        if (!got_headers || status_code != 101 || !accept_ok) {
            setActiveSocket(static_cast<intptr_t>(kInvalidSock));
            closeSock(static_cast<NativeSocket>(sock));
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                status_.connected = false;
            }
            if (!stop_requested_.load()) {
                if (status_code == 401 && !cfg.password.empty()) {
                    {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        status_.last_error = "WebSocket handshake rejected: HTTP 401 Unauthorized";
                    }
                    token.clear();
                    need_login = true;
                    sleepBackoff();
                    continue;
                }
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    status_.last_error =
                        got_headers && status_code == 101
                            ? "WebSocket handshake accept mismatch"
                            : (status_code > 0
                                   ? ("WebSocket handshake rejected: HTTP " +
                                      std::to_string(status_code))
                                   : "WebSocket handshake failed");
                }
                sleepBackoff();
            }
            continue;
        }

        backoff_ms = std::max(100, cfg.reconnect_initial_ms);
        decoder.reset();
        prev_packets = 0;
        prev_dropped = 0;
        prev_invalid = 0;
        const auto conn_started_at = std::chrono::steady_clock::now();
        auto conn_first_packet_at = conn_started_at;
        bool conn_got_packet = false;
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            status_.connected = true;
            status_.taken_over = false;
            status_.last_error.clear();
        }

        bool clean_close = false;
        bool need_reauth = false;
        bool close_seen = false;
        uint16_t close_code = 1005;
        bool abrupt_eof = false;
        bool recv_break = false;
        std::string ws_err;
        std::vector<uint8_t> frag_payload;
        uint8_t frag_opcode = 0;

        auto processBinary = [&](const std::vector<uint8_t>& msg) {
            std::vector<float> stereo;
            (void)decoder.feed(msg.empty() ? nullptr : msg.data(), msg.size(), &stereo);
            const auto& st = decoder.stats();
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                status_.packets_received += st.packets - prev_packets;
                status_.dropped_packets += st.dropped_packets - prev_dropped;
                status_.packets_lost = status_.dropped_packets;
                status_.bad_packets += st.invalid_packets - prev_invalid;
                if (st.packets > 0 && st.last_payload_len > 0) {
                    status_.codec = st.last_packet_adpcm ? "adpcm" : "pcm";
                    status_.bitrate_kbps = st.last_packet_adpcm ? 397U : 1536U;
                }
            }
            prev_packets = st.packets;
            prev_dropped = st.dropped_packets;
            prev_invalid = st.invalid_packets;
            if (st.packets > 0 && !conn_got_packet) {
                conn_got_packet = true;
                conn_first_packet_at = std::chrono::steady_clock::now();
            }
            if (!stereo.empty()) {
                pushStereoFrames(stereo.data(), stereo.size() / 2U);
            }
        };

        while (!stop_requested_.load() && !recv_break) {
            // Consume buffered frames first (including frames coalesced with the 101 response).
            while (!recv_break && !ws_buf.empty()) {
                WsFrameHeader hdr;
                const WsFrameParseResult prf = parseWsFrameHeader(
                    ws_buf.empty() ? nullptr : ws_buf.data(), ws_buf.size(), &hdr, 1U << 20);
                if (prf == WsFrameParseResult::NeedMore) break;
                if (prf == WsFrameParseResult::Error) {
                    ws_err = "Malformed WebSocket frame";
                    recv_break = true;
                    break;
                }
                const size_t payload_len = static_cast<size_t>(hdr.payload_len);
                std::vector<uint8_t> payload(payload_len);
                if (payload_len > 0) {
                    std::memcpy(payload.data(), ws_buf.data() + hdr.header_len, payload_len);
                    if (hdr.masked) {
                        for (size_t i = 0; i < payload_len; ++i) {
                            payload[i] ^= hdr.mask[i & 3U];
                        }
                    }
                }
                ws_buf.erase(ws_buf.begin(),
                             ws_buf.begin() + static_cast<long>(hdr.header_len + payload_len));

                if (hdr.opcode == 0x9U) {
                    const auto pong = buildWsClientFrame(0xAU, payload.empty() ? nullptr : payload.data(),
                                                         payload.size(), randomU32());
                    if (!sendAllSocket(sock, pong.data(), pong.size(), 1000)) {
                        ws_err = "WebSocket PONG send failed";
                        recv_break = true;
                        break;
                    }
                } else if (hdr.opcode == 0xAU) {
                    // PONG keepalive: ignore.
                } else if (hdr.opcode == 0x8U) {
                    close_seen = true;
                    (void)parseWsCloseCode(payload.empty() ? nullptr : payload.data(),
                                           payload.size(), &close_code);
                    const auto close_reply = buildWsClientFrame(
                        0x8U, payload.empty() ? nullptr : payload.data(), payload.size(), randomU32());
                    (void)sendAllSocket(sock, close_reply.data(), close_reply.size(), 300);
                    recv_break = true;
                    break;
                } else if (hdr.opcode == 0x1U || hdr.opcode == 0x2U) {
                    if (hdr.fin) {
                        if (hdr.opcode == 0x2U) processBinary(payload);
                    } else {
                        frag_opcode = hdr.opcode;
                        frag_payload = std::move(payload);
                    }
                } else if (hdr.opcode == 0x0U) {
                    if (frag_opcode == 0) {
                        ws_err = "Unexpected WebSocket continuation frame";
                        recv_break = true;
                        break;
                    }
                    if (frag_payload.size() + payload.size() > (1U << 20)) {
                        ws_err = "WebSocket fragmented message too large";
                        recv_break = true;
                        break;
                    }
                    frag_payload.insert(frag_payload.end(), payload.begin(), payload.end());
                    if (hdr.fin) {
                        if (frag_opcode == 0x2U) processBinary(frag_payload);
                        frag_opcode = 0;
                        frag_payload.clear();
                    }
                } else {
                    ws_err = "Unsupported WebSocket opcode";
                    recv_break = true;
                    break;
                }
            }
            if (recv_break) break;

            const int pr = pollSock(static_cast<NativeSocket>(sock), true, false, 100);
            if (pr < 0) {
                ws_err = "WebSocket poll failed";
                recv_break = true;
                break;
            }
            if (pr == 0) continue;
            uint8_t buf[8192];
            const auto n = ::recv(static_cast<NativeSocket>(sock), reinterpret_cast<char*>(buf),
                                  static_cast<int>(sizeof(buf)), 0);
            if (n <= 0) {
                if (n < 0 && isWouldBlock()) continue;
                abrupt_eof = true;
                ws_err = n == 0 ? "WebSocket stream closed" : "WebSocket recv failed";
                recv_break = true;
                break;
            }
            ws_buf.insert(ws_buf.end(), buf, buf + n);
            if (ws_buf.size() > (1U << 21)) {
                ws_err = "WebSocket frame buffer overflow";
                recv_break = true;
                break;
            }
        }

        setActiveSocket(static_cast<intptr_t>(kInvalidSock));
        closeSock(static_cast<NativeSocket>(sock));
        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            status_.connected = false;
        }
        if (stop_requested_.load()) break;

        // A single short drop may be a network glitch; only repeated short sessions indicate
        // being replaced by another client (avoids endless ping-pong kick loops).
        auto shortSessionTakeover = [&]() -> bool {
            if (!conn_got_packet) return false;
            const double elapsed_s =
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - conn_first_packet_at)
                    .count() /
                1000.0;
            if (elapsed_s < 5.0) {
                ++short_session_streak;
            } else {
                short_session_streak = 0;
            }
            if (short_session_streak >= 2) {
                std::lock_guard<std::mutex> lock(data_mutex_);
                status_.taken_over = true;
                status_.last_error = "audio_taken_over";
                exit_loop = true;
                return true;
            }
            return false;
        };

        if (close_seen) {
            if (close_code == 1000U) {
                clean_close = true;
            } else if (close_code == 1008U && !cfg.password.empty()) {
                need_reauth = true;
            }
            if (clean_close) {
                {
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    status_.last_error.clear();
                }
                exit_loop = true;
                break;
            }
            if (need_reauth) {
                token.clear();
                need_login = true;
                sleepBackoff();
                continue;
            }
            if (shortSessionTakeover()) {
                break;
            }
            {
                std::lock_guard<std::mutex> lock(data_mutex_);
                status_.last_error = "WebSocket closed (" + std::to_string(close_code) + ")";
            }
            sleepBackoff();
            continue;
        }

        if (abrupt_eof && decoder.stats().packets > 0) {
            if (shortSessionTakeover()) {
                break;
            }
        }

        {
            std::lock_guard<std::mutex> lock(data_mutex_);
            status_.last_error = ws_err.empty() ? "WebSocket stream ended" : ws_err;
        }
        sleepBackoff();
    }
    {
        std::lock_guard<std::mutex> lock(data_mutex_);
        status_.running = false;
        status_.connected = false;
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

} // namespace tefdeck::audio
