#pragma once

#include "tefconsole/io/transport.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>

namespace tefconsole::io {

// In-memory byte transport used by Android JNI (Java handles USB bulk
// endpoints) and by tests/headless bridges. pushRx() feeds received bytes,
// takeTx() drains bytes written by the controller.
class QueueTransport final : public Transport {
public:
    QueueTransport() = default;

    bool open(const std::string& path, int baud) override;
    void close() override;
    bool isOpen() const override;
    int read(uint8_t* buffer, size_t max_len, int timeout_ms) override;
    int write(const uint8_t* data, size_t len) override;
    std::string lastError() const override;

    void pushRx(const uint8_t* data, size_t len);
    void pushRxLine(const std::string& line);
    std::string takeTx();
    size_t txPending() const;

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<uint8_t> rx_;
    std::string tx_;
    bool open_ = false;
    std::string last_error_;
};

} // namespace tefconsole::io
