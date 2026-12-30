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
#include <poll.h>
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

std::string socketErrorString(int code) { return "WSA error " + std::to_string(code); }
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

void shutdownNativeSocket(NativeSocket s) { shutdown(s, SD_BOTH); }
void closeNativeSocketOnly(NativeSocket s) { closesocket(s); }

int waitSocket(NativeSocket s, bool want_read, bool want_write, int timeout_ms)
{
    fd_set rfds;
    fd_set wfds;
    fd_set efds;
    FD_ZERO(&rfds);
    FD_ZERO(&wfds);
    FD_ZERO(&efds);
    if (want_read) FD_SET(s, &rfds);
    if (want_write) FD_SET(s, &wfds);
    FD_SET(s, &efds);
    struct timeval tv {};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return ::select(0, want_read ? &rfds : nullptr, want_write ? &wfds : nullptr, &efds, &tv);
}
#else
using NativeSocket = int;
constexpr NativeSocket kInvalidSocket = -1;

void ensureWinsock() {}
std::string socketErrorString(int code) { return std::strerror(code); }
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

void shutdownNativeSocket(NativeSocket s) { ::shutdown(s, SHUT_RDWR); }
void closeNativeSocketOnly(NativeSocket s) { ::close(s); }

// POSIX poll() safely handles any fd value (including fd >= 1024 on Android/macOS).
int waitSocket(NativeSocket s, bool want_read, bool want_write, int timeout_ms)
{
    struct pollfd pfd {};
    pfd.fd = s;
    pfd.events = static_cast<short>((want_read ? POLLIN : 0) | (want_write ? POLLOUT : 0));
    int rc = ::poll(&pfd, 1, timeout_ms);
    if (rc < 0 && errno == EINTR) {
        return 0;
    }
    return rc;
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

// Ref-counted socket wrapper: shutdown() wakes blocked poll()/recv() immediately,
// while ::close() is deferred until the last in-flight reader/writer drops its ref.
struct TcpTransport::SocketHolder {
    NativeSocket fd = kInvalidSocket;
    std::atomic<bool> closed {false};

    explicit SocketHolder(NativeSocket s) : fd(s) {}
    ~SocketHolder()
    {
        if (fd != kInvalidSocket) {
            if (!closed.exchange(true)) {
                shutdownNativeSocket(fd);
            }
            closeNativeSocketOnly(fd);
            fd = kInvalidSocket;
        }
    }

    void wakeAndMarkClosed()
    {
        if (!closed.exchange(true) && fd != kInvalidSocket) {
            shutdownNativeSocket(fd);
        }
    }
};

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
    const size_t scheme = trimmed.find("://");
    if (scheme != std::string::npos) {
        trimmed = trimmed.substr(scheme + 3);
    }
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
    return openTcp(host, port, 5000, nullptr);
}

bool TcpTransport::openTcp(const std::string& host, uint16_t port, int connect_timeout_ms,
                           const std::atomic<bool>* external_cancel)
{
    // Drop any previous socket without losing concurrent cancel generations.
    std::shared_ptr<SocketHolder> old_holder;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        old_holder = takeHolderLocked();
    }
    if (old_holder) {
        old_holder->wakeAndMarkClosed();
        old_holder.reset();
    }

    const uint64_t my_gen = cancel_gen_.load();
    auto isCancelled = [&]() -> bool {
        return (external_cancel != nullptr && external_cancel->load()) ||
               cancel_gen_.load() != my_gen;
    };

    connect_rtt_ms_.store(-1);
    if (isCancelled()) {
        setError("connect cancelled");
        return false;
    }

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
    if (isCancelled()) {
        freeaddrinfo(result);
        setError("connect cancelled");
        return false;
    }

    const int timeout_ms = std::clamp(connect_timeout_ms, 200, 30000);
    const uint64_t deadline = steadyMs() + static_cast<uint64_t>(timeout_ms);
    std::string last_attempt_err = "connect failed";
    NativeSocket connected_sock = kInvalidSocket;
    int measured_rtt = -1;

    for (struct addrinfo* rp = result; rp != nullptr && !isCancelled(); rp = rp->ai_next) {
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
            closeNativeSocketOnly(s);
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
            closeNativeSocketOnly(s);
            continue;
        }

        bool ok = false;
        while (!isCancelled()) {
            const uint64_t cur = steadyMs();
            if (cur >= deadline) {
                last_attempt_err = "connect timed out";
                break;
            }
            const int slice_ms = static_cast<int>(std::min<uint64_t>(50, deadline - cur));
            const int ready = waitSocket(s, false, true, slice_ms);
            if (ready < 0) {
                last_attempt_err = socketErrorString(lastSocketError());
                break;
            }
            if (ready == 0) {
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
        shutdownNativeSocket(s);
        closeNativeSocketOnly(s);
    }

    freeaddrinfo(result);

    if (connected_sock == kInvalidSocket) {
        setError(isCancelled() ? "connect cancelled" : last_attempt_err);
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

    auto new_holder = std::make_shared<SocketHolder>(connected_sock);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (isCancelled()) {
            last_error_ = "connect cancelled";
            return false;
        }
        holder_ = std::move(new_holder);
        open_.store(true);
        connect_rtt_ms_.store(std::max(0, measured_rtt));
        last_error_.clear();
    }
    return true;
}

std::shared_ptr<TcpTransport::SocketHolder> TcpTransport::takeHolderLocked()
{
    open_.store(false);
    return std::move(holder_);
}

std::shared_ptr<TcpTransport::SocketHolder> TcpTransport::currentHolder() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return holder_;
}

void TcpTransport::invalidateHolder(const std::shared_ptr<SocketHolder>& expected)
{
    std::shared_ptr<SocketHolder> drop;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (holder_ == expected) {
            drop = takeHolderLocked();
        }
    }
    if (drop) {
        drop->wakeAndMarkClosed();
    }
}

void TcpTransport::close()
{
    cancel_gen_.fetch_add(1);
    std::shared_ptr<SocketHolder> drop;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        drop = takeHolderLocked();
    }
    if (drop) {
        drop->wakeAndMarkClosed();
    }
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
    // Hold a ref-counted SocketHolder across poll()/recv() so fd cannot be closed/reused mid-call.
    auto h = currentHolder();
    if (!h || h->closed.load() || h->fd == kInvalidSocket) {
        return -1;
    }

    const int wait_ms = std::max(0, timeout_ms);
    const uint64_t deadline = steadyMs() + static_cast<uint64_t>(wait_ms);
    while (!h->closed.load() && open_.load()) {
        const uint64_t now = steadyMs();
        const int remain = now < deadline ? static_cast<int>(deadline - now) : 0;
        const int slice = std::min(remain, 50);

        const int ready = waitSocket(h->fd, true, false, slice);
        if (ready < 0) {
            if (h->closed.load() || !open_.load()) {
                return -1;
            }
            setError(socketErrorString(lastSocketError()));
            invalidateHolder(h);
            return -1;
        }
        if (ready == 0) {
            if (steadyMs() >= deadline) {
                return 0;
            }
            continue;
        }
        int n = static_cast<int>(::recv(h->fd, reinterpret_cast<char*>(buffer),
                                        static_cast<int>(max_len), 0));
        if (n > 0) {
            return n;
        }
        if (n == 0) {
            setError("peer closed connection");
            invalidateHolder(h);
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
        invalidateHolder(h);
        return -1;
    }
    return -1;
}

int TcpTransport::writeNoWait(const uint8_t* data, size_t len)
{
    if (data == nullptr || len == 0) {
        return 0;
    }
    std::lock_guard<std::mutex> write_lock(write_mutex_);
    auto h = currentHolder();
    if (!h || h->closed.load() || h->fd == kInvalidSocket) {
        return -1;
    }
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    return static_cast<int>(::send(h->fd, reinterpret_cast<const char*>(data),
                                   static_cast<int>(len), flags));
}

int TcpTransport::write(const uint8_t* data, size_t len)
{
    if (data == nullptr || len == 0) {
        return 0;
    }
    std::lock_guard<std::mutex> write_lock(write_mutex_);
    auto h = currentHolder();
    if (!h || h->closed.load() || h->fd == kInvalidSocket) {
        setError("socket not open");
        return -1;
    }

    size_t sent = 0;
    const uint64_t deadline = steadyMs() + 2000U;
    while (sent < len && !h->closed.load() && open_.load()) {
        int flags = 0;
#ifdef MSG_NOSIGNAL
        flags = MSG_NOSIGNAL;
#endif
        int n = static_cast<int>(::send(h->fd, reinterpret_cast<const char*>(data + sent),
                                        static_cast<int>(len - sent), flags));
        if (n > 0) {
            sent += static_cast<size_t>(n);
            continue;
        }
        if (n < 0) {
            const int err = lastSocketError();
            if (isWouldBlock(err) && steadyMs() < deadline) {
                (void)waitSocket(h->fd, false, true, 50);
                continue;
            }
            setError(socketErrorString(err));
            invalidateHolder(h);
            return -1;
        }
        setError("send returned 0");
        invalidateHolder(h);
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
