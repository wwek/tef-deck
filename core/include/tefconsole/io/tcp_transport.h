#pragma once

#include "tefconsole/io/transport.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

namespace tefconsole::io {

// Cross-platform TCP byte-stream transport for XDR-GTK / xdrd servers.
// Supports non-blocking connect with timeout, TCP_NODELAY, SO_KEEPALIVE,
// interruptible read(), and thread-safe idempotent close().
class TcpTransport final : public Transport {
public:
    TcpTransport();
    ~TcpTransport() override;

    TcpTransport(const TcpTransport&) = delete;
    TcpTransport& operator=(const TcpTransport&) = delete;

    // Transport::open compatibility: path may be "host:port" or "host";
    // if port is omitted in path, port_or_baud (>0 && <=65535) is used, else 7373.
    bool open(const std::string& path, int port_or_baud) override;
    bool openTcp(const std::string& host, uint16_t port, int connect_timeout_ms = 5000);
    void close() override;
    bool isOpen() const override;

    int read(uint8_t* buffer, size_t max_len, int timeout_ms) override;
    int write(const uint8_t* data, size_t len) override;
    std::string lastError() const override;

    // Last measured TCP handshake RTT in milliseconds, or -1 if unavailable.
    int connectRttMs() const;

    // Parse "host:port", "[ipv6]:port", or "host" into host and port.
    static bool parseEndpoint(const std::string& input, std::string* host,
                              uint16_t* port, uint16_t default_port = 7373);

private:
    void setError(const std::string& msg);
    void closeSocketLocked();

    mutable std::mutex mutex_;
#ifdef _WIN32
    uintptr_t sock_ = static_cast<uintptr_t>(~0ULL);
#else
    int sock_ = -1;
#endif
    std::atomic<bool> open_ {false};
    std::atomic<bool> closing_ {false};
    std::atomic<int> connect_rtt_ms_ {-1};
    std::string last_error_;
};

} // namespace tefconsole::io
