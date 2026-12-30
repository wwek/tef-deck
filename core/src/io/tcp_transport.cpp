#include "tefconsole/io/tcp_transport.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>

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
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace tefconsole::io {
namespace {

#ifdef _WIN32
using NativeSocket = SOCKET;
constexpr NativeSocket kInvalidSocket = INVALID_SOCKET;

void ensureWinsock()
{
    static bool initialized = []() {
        WSADATA wsa {};
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    (void)initialized;
}

std::string socketErrorString(int code)
{
    return "WSA error " + std::to_string(code);
}

int lastSocketError() { return WSAGetLastError(); }

bool isWouldBlock(int code)
{
    return code == WSAEWOULDBLOCK || code == WSAEINPROGRESS || code == WSAEALREADY;
}

bool setNonBlocking(NativeSocket s, bool non_blocking)
{
    u_long mode = non_blocking ? 1UL : 0UL;
    return ioctlsocket(s, FIONBIO, &mode) == 0;
}

void closeNativeSocket(NativeSocket s)
{
    shutdown(s, SD_BOTH);
    closesocket(s);
}
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidSocket = -1;

void ensureWinsock() {}

std::string socketErrorString(int code)
{
    return std::strerror(code);
}

int lastSocketError() { return errno; }

bool isWouldBlock(int code)
{
    return code == EINPROGRESS || code == EWOULDBLOCK || code == EAGAIN || code == EALREADY;
}

bool setNonBlocking(NativeSocket s, bool non_blocking)
{
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) {
        return false;
    }
    if (non_blocking) {
        flags |= O_NONBLOCK;
    } else {
        flags &= ~O_NONBLOCK;
    }
    return fcntl(s, F_SETFL, flags) == 0;
}

void closeNativeSocket(NativeSocket s)
{
    ::shutdown(s, SHUT_RDWR);
    ::close(s);
}
#endif

std::string trimCopy(const std::string& input)
{
    size_t b = 0;
    while (b < input.size() && std::isspace(static_cast<unsigned char>(input[b]))) {
        ++b;
    }
    size_t e = input.size();
    while (e > b && std::isspace(static_cast<unsigned char>(input[e - 1]))) {
        --e;
    }
    return input.substr(b, e - b);
}

uint64_t steadyMs()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

} // namespace

TcpTransport::TcpTransport()
{
    ensureWinsock();
}

TcpTransport::~TcpTransport()
{
    close();
}

bool TcpTransport::parseEndpoint(const std::string& input, std::string* host,
                                 uint16_t* port, uint16_t default_port)
{
    std::string trimmed = trimCopy(input);
    if (trimmed.empty()) {
        return false;
    }
    // Strip optional tcp:// or xdr:// scheme prefix.
    const size_t scheme = trimmed.find("://");
    if (scheme != std::string::npos) {
        trimmed = trimmed.substr(scheme + 3);
    }
    // Strip trailing path if pasted from URL.
    const size_t slash = trimmed.find('/');
    if (slash != std::string::npos) {
        trimmed = trimmed.substr(0, slash);
    }
    if (trimmed.empty()) {
        return false;
    }

    std::string parsed_host;
    uint16_t parsed_port = default_port;

    if (trimmed.front() == '[') {
        const size_t close_bracket = trimmed.find(']');
        if (close_bracket == std::string::npos || close_bracket <= 1) {
            return false;
        }
        parsed_host = trimmed.substr(1, close_bracket - 1);
        if (close_bracket + 1 < trimmed.size()) {
            if (trimmed[close_bracket + 1] != ':') {
                return false;
            }
            const std::string port_str = trimmed.substr(close_bracket + 2);
            if (port_str.empty()) {
                return false;
            }
            for (char ch : port_str) {
                if (!std::isdigit(static_cast<unsigned char>(ch))) {
                    return false;
                }
            }
            long p = std::strtol(port_str.c_str(), nullptr, 10);
            if (p <= 0 || p > 65535) {
                return false;
            }
            parsed_port = static_cast<uint16_t>(p);
        }
    } else {
        const size_t first_colon = trimmed.find(':');
        const size_t last_colon = trimmed.rfind(':');
        if (first_colon != std::string::npos && first_colon == last_colon) {
            parsed_host = trimCopy(trimmed.substr(0, first_colon));
            const std::string port_str = trimCopy(trimmed.substr(first_colon + 1));
            if (parsed_host.empty() || port_str.empty()) {
                return false;
            }
            for (char ch : port_str) {
                if (!std::isdigit(static_cast<unsigned char>(ch))) {
                    return false;
                }
            }
            long p = std::strtol(port_str.c_str(), nullptr, 10);
            if (p <= 0 || p > 65535) {
                return false;
            }
            parsed_port = static_cast<uint16_t>(p);
        } else {
            parsed_host = trimmed;
        }
    }

    if (parsed_host.empty()) {
        return false;
    }
    if (host != nullptr) {
        *host = parsed_host;
    }
    if (port != nullptr) {
        *port = parsed_port;
    }
    return true;
}

bool TcpTransport::open(const std::string& path, int port_or_baud)
{
    uint16_t fallback_port =
        (port_or_baud > 0 && port_or_baud <= 65535)
            ? static_cast<uint16_t>(port_or_baud)
            : static_cast<uint16_t>(7373);
    std::string host;
    uint16_t port = fallback_port;
    if (!parseEndpoint(path, &host, &port, fallback_port)) {
        setError("invalid TCP endpoint: " + path);
        return false;
    }
    return openTcp(host, port, 5000);
}

bool TcpTransport::openTcp(const std::string& host, uint16_t port, int connect_timeout_ms)
{
    close();
    closing_.store(false);
    connect_rtt_ms_.store(-1);

    const std::string clean_host = trimCopy(host);
    if (clean_host.empty() || port == 0) {
        setError("empty host or invalid port");
        return false;
    }

    struct addrinfo hints {};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_protocol = IPPROTO_TCP;

    const std::string port_str = std::to_string(port);
    struct addrinfo* result = nullptr;
    const int gai = getaddrinfo(clean_host.c_str(), port_str.c_str(), &hints, &result);
    if (gai != 0 || result == nullptr) {
        setError(std::string("DNS lookup failed: ") + gai_strerror(gai));
        return false;
    }

    const int timeout_ms = std::clamp(connect_timeout_ms, 200, 30000);
    const uint64_t deadline = steadyMs() + static_cast<uint64_t>(timeout_ms);
    std::string last_attempt_err = "connect failed";
    NativeSocket connected_sock = kInvalidSocket;
    int measured_rtt = -1;

    for (struct addrinfo* rp = result; rp != nullptr && !closing_.load(); rp = rp->ai_next) {
        const uint64_t now = steadyMs();
        if (now >= deadline) {
            last_attempt_err = "connect timed out";
            break;
        }
        NativeSocket s = socket(rp->ai_family, rp->ai_socktype, rp->ai_protocol);
        if (s == kInvalidSocket) {
            last_attempt_err = socketErrorString(lastSocketError());
            continue;
        }
        if (!setNonBlocking(s, true)) {
            last_attempt_err = socketErrorString(lastSocketError());
            closeNativeSocket(s);
            continue;
        }

        const uint64_t t0 = steadyMs();
        int rc = ::connect(s, rp->ai_addr, static_cast<int>(rp->ai_addrlen));
        if (rc == 0) {
            measured_rtt = static_cast<int>(steadyMs() - t0);
            connected_sock = s;
            break;
        }

        const int err = lastSocketError();
        if (!isWouldBlock(err)) {
            last_attempt_err = socketErrorString(err);
            closeNativeSocket(s);
            continue;
        }

        bool ok = false;
        while (!closing_.load()) {
            const uint64_t cur = steadyMs();
            if (cur >= deadline) {
                last_attempt_err = "connect timed out";
                break;
            }
            const int slice_ms = static_cast<int>(std::min<uint64_t>(50, deadline - cur));
            fd_set wfds;
            fd_set efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            FD_SET(s, &wfds);
            FD_SET(s, &efds);
            struct timeval tv {};
            tv.tv_sec = slice_ms / 1000;
            tv.tv_usec = (slice_ms % 1000) * 1000;
#ifdef _WIN32
            int sel = ::select(0, nullptr, &wfds, &efds, &tv);
#else
            int sel = ::select(s + 1, nullptr, &wfds, &efds, &tv);
#endif
            if (sel < 0) {
#ifndef _WIN32
                if (errno == EINTR) {
                    continue;
                }
#endif
                last_attempt_err = socketErrorString(lastSocketError());
                break;
            }
            if (sel == 0) {
                continue;
            }
            int so_err = 0;
            socklen_t so_len = sizeof(so_err);
            if (getsockopt(s, SOL_SOCKET, SO_ERROR,
                           reinterpret_cast<char*>(&so_err), &so_len) != 0) {
                last_attempt_err = socketErrorString(lastSocketError());
                break;
            }
            if (so_err != 0) {
                last_attempt_err = socketErrorString(so_err);
                break;
            }
            measured_rtt = static_cast<int>(steadyMs() - t0);
            ok = true;
            break;
        }

        if (ok) {
            connected_sock = s;
            break;
        }
        closeNativeSocket(s);
    }

    freeaddrinfo(result);

    if (connected_sock == kInvalidSocket) {
        if (closing_.load()) {
            setError("connect cancelled");
        } else {
            setError(last_attempt_err);
        }
        return false;
    }

    int one = 1;
    setsockopt(connected_sock, IPPROTO_TCP, TCP_NODELAY,
               reinterpret_cast<const char*>(&one), sizeof(one));
    setsockopt(connected_sock, SOL_SOCKET, SO_KEEPALIVE,
               reinterpret_cast<const char*>(&one), sizeof(one));
#ifdef SO_NOSIGPIPE
    setsockopt(connected_sock, SOL_SOCKET, SO_NOSIGPIPE,
               reinterpret_cast<const char*>(&one), sizeof(one));
#endif

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (closing_.load()) {
            closeNativeSocket(connected_sock);
            last_error_ = "connect cancelled";
            return false;
        }
        sock_ = connected_sock;
        open_.store(true);
        connect_rtt_ms_.store(std::max(0, measured_rtt));
        last_error_.clear();
    }
    return true;
}

void TcpTransport::closeSocketLocked()
{
    if (sock_ != kInvalidSocket) {
        closeNativeSocket(sock_);
        sock_ = kInvalidSocket;
    }
    open_.store(false);
}

void TcpTransport::close()
{
    closing_.store(true);
    std::lock_guard<std::mutex> lock(mutex_);
    closeSocketLocked();
}

bool TcpTransport::isOpen() const
{
    return open_.load();
}

int TcpTransport::read(uint8_t* buffer, size_t max_len, int timeout_ms)
{
    if (buffer == nullptr || max_len == 0) {
        return 0;
    }
    NativeSocket s = kInvalidSocket;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        s = sock_;
    }
    if (s == kInvalidSocket || !open_.load() || closing_.load()) {
        return -1;
    }

    const int wait_ms = std::max(0, timeout_ms);
    const uint64_t deadline = steadyMs() + static_cast<uint64_t>(wait_ms);
    while (!closing_.load() && open_.load()) {
        const uint64_t now = steadyMs();
        const int remain = now < deadline ? static_cast<int>(deadline - now) : 0;
        const int slice = std::min(remain, 50);

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(s, &rfds);
        struct timeval tv {};
        tv.tv_sec = slice / 1000;
        tv.tv_usec = (slice % 1000) * 1000;
#ifdef _WIN32
        int sel = ::select(0, &rfds, nullptr, nullptr, &tv);
#else
        int sel = ::select(s + 1, &rfds, nullptr, nullptr, &tv);
#endif
        if (sel < 0) {
#ifndef _WIN32
            if (errno == EINTR) {
                continue;
            }
#endif
            if (closing_.load() || !open_.load()) {
                return -1;
            }
            setError(socketErrorString(lastSocketError()));
            std::lock_guard<std::mutex> lock(mutex_);
            closeSocketLocked();
            return -1;
        }
        if (sel == 0) {
            if (steadyMs() >= deadline) {
                return 0;
            }
            continue;
        }
        int n = static_cast<int>(::recv(s, reinterpret_cast<char*>(buffer),
                                        static_cast<int>(max_len), 0));
        if (n > 0) {
            return n;
        }
        if (n == 0) {
            setError("peer closed connection");
            std::lock_guard<std::mutex> lock(mutex_);
            closeSocketLocked();
            return -1;
        }
        const int err = lastSocketError();
        if (isWouldBlock(err)) {
            if (steadyMs() >= deadline) {
                return 0;
            }
            continue;
        }
        setError(socketErrorString(err));
        std::lock_guard<std::mutex> lock(mutex_);
        closeSocketLocked();
        return -1;
    }
    return -1;
}

int TcpTransport::write(const uint8_t* data, size_t len)
{
    if (data == nullptr || len == 0) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (sock_ == kInvalidSocket || !open_.load() || closing_.load()) {
        last_error_ = "socket not open";
        return -1;
    }

    size_t sent = 0;
    const uint64_t deadline = steadyMs() + 2000U;
    while (sent < len && !closing_.load()) {
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags = MSG_NOSIGNAL;
#endif
        int n = static_cast<int>(::send(sock_, reinterpret_cast<const char*>(data + sent),
                                        static_cast<int>(len - sent), flags));
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0) {
            const int err = lastSocketError();
            if (isWouldBlock(err) && steadyMs() < deadline) {
                fd_set wfds;
                FD_ZERO(&wfds);
                FD_SET(sock_, &wfds);
                struct timeval tv {0, 50000};
#ifdef _WIN32
                (void)::select(0, nullptr, &wfds, nullptr, &tv);
#else
                (void)::select(sock_ + 1, nullptr, &wfds, nullptr, &tv);
#endif
                continue;
            }
            last_error_ = socketErrorString(err);
            closeSocketLocked();
            return -1;
        }
        last_error_ = "send returned 0";
        closeSocketLocked();
        return -1;
    }
    return static_cast<int>(sent);
}

std::string TcpTransport::lastError() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

int TcpTransport::connectRttMs() const
{
    return connect_rtt_ms_.load();
}

void TcpTransport::setError(const std::string& msg)
{
    std::lock_guard<std::mutex> lock(mutex_);
    last_error_ = msg;
}

} // namespace tefconsole::io
