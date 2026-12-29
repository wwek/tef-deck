#pragma once

#include "tefconsole/io/transport.h"

#include <string>

namespace tefconsole::io {

// POSIX (macOS/Linux) and Win32 serial port transport, 8N1.
class SerialTransport final : public Transport {
public:
    SerialTransport() = default;
    ~SerialTransport() override;

    SerialTransport(const SerialTransport&) = delete;
    SerialTransport& operator=(const SerialTransport&) = delete;

    bool open(const std::string& path, int baud) override;
    void close() override;
    bool isOpen() const override { return handle_ >= 0; }
    int read(uint8_t* buffer, size_t max_len, int timeout_ms) override;
    int write(const uint8_t* data, size_t len) override;
    std::string lastError() const override { return last_error_; }

private:
    // On Win32 this stores a HANDLE value, on POSIX a file descriptor.
    long long handle_ = -1;
    std::string last_error_;
};

} // namespace tefconsole::io
