#pragma once

#include "tefconsole/io/transport.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>

namespace tefconsole::io {

// Cross-platform TCP byte-stream transport for XDR-GTK / xdrd servers.
// Uses poll() on POSIX (safe for fd >= 1024), ref-counted socket lifetime
// to eliminate read()/close() FD reuse races, TCP_NODELAY, SO_KEEPALIVE,
// and optional external cancel flag to prevent openTcp()/close() TOCTOU.
class TcpTransport final : public Transport {
public:
    TcpTransport();
    ~TcpTransport() override;

    TcpTransport(const TcpTransport&) = delete;
    TcpTransport& operator=(const TcpTransport&) = delete;

    bool open(const std::string& path, int port_or_baud) override;
    bool openTcp(const std::string& host, uint16_t port, int connect_timeout_ms = 5000,
                 const std::atomic<bool>* external_cancel = nullptr);
    void close() override;
    bool isOpen() const override;

    int read(uint8_t* buffer, size_t max_len, int timeout_ms) override;
    int write(const uint8_t* data, size_t len) override;
    // Best-effort single non-blocking send (0ms wait), used for graceful 'X' on disconnect.
    int writeNoWait(const uint8_t* data, size_t len);
    std::string lastError() const override;

    // Last measured TCP handshake RTT in milliseconds, or -1 if unavailable.
    int connectRttMs() const;

    static bool parseEndpoint(const std::string& input, std::string* host,
                              uint16_t* port, uint16_t default_port = 7373);

private:
    struct SocketHolder;

    void setError(const std::string& msg);
    std::shared_ptr<SocketHolder> takeHolderLocked();
    std::shared_ptr<SocketHolder> currentHolder() const;
    void invalidateHolder(const std::shared_ptr<SocketHolder>& expected);

    mutable std::mutex mutex_;
    std::mutex write_mutex_;
    std::shared_ptr<SocketHolder> holder_;
    std::atomic<bool> open_ {false};
    std::atomic<uint64_t> cancel_gen_ {0};
    std::atomic<int> connect_rtt_ms_ {-1};
    std::string last_error_;
};

} // namespace tefconsole::io
