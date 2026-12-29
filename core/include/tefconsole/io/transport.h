#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tefconsole::io {

// Byte-stream transport abstraction. The controller thread owns read/write;
// implementations must make read() return within timeout_ms even when idle.
class Transport {
public:
    virtual ~Transport() = default;

    virtual bool open(const std::string& path, int baud) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const = 0;

    // Returns >0 bytes read, 0 on timeout, <0 on error.
    virtual int read(uint8_t* buffer, size_t max_len, int timeout_ms) = 0;
    // Returns bytes written or <0 on error.
    virtual int write(const uint8_t* data, size_t len) = 0;

    virtual std::string lastError() const = 0;
};

std::vector<std::string> listSerialPorts();

} // namespace tefconsole::io
