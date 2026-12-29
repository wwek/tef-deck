#include "tefconsole/io/queue_transport.h"

#include <algorithm>
#include <chrono>

namespace tefconsole::io {

bool QueueTransport::open(const std::string& path, int baud)
{
    (void)path;
    (void)baud;
    std::lock_guard<std::mutex> lock(mutex_);
    rx_.clear();
    tx_.clear();
    open_ = true;
    last_error_.clear();
    return true;
}

void QueueTransport::close()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        open_ = false;
    }
    cv_.notify_all();
}

bool QueueTransport::isOpen() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return open_;
}

int QueueTransport::read(uint8_t* buffer, size_t max_len, int timeout_ms)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (!open_) {
        last_error_ = "transport closed";
        return -1;
    }
    if (rx_.empty()) {
        cv_.wait_for(lock, std::chrono::milliseconds(std::max(1, timeout_ms)),
                     [&]() { return !rx_.empty() || !open_; });
    }
    if (!open_) {
        last_error_ = "transport closed";
        return -1;
    }
    if (rx_.empty()) {
        return 0;
    }
    size_t n = std::min(max_len, rx_.size());
    for (size_t i = 0; i < n; ++i) {
        buffer[i] = rx_.front();
        rx_.pop_front();
    }
    return static_cast<int>(n);
}

int QueueTransport::write(const uint8_t* data, size_t len)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!open_) {
        last_error_ = "transport closed";
        return -1;
    }
    tx_.append(reinterpret_cast<const char*>(data), len);
    return static_cast<int>(len);
}

std::string QueueTransport::lastError() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

void QueueTransport::pushRx(const uint8_t* data, size_t len)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        rx_.insert(rx_.end(), data, data + len);
    }
    cv_.notify_one();
}

void QueueTransport::pushRxLine(const std::string& line)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        rx_.insert(rx_.end(), line.begin(), line.end());
        rx_.push_back('\n');
    }
    cv_.notify_one();
}

std::string QueueTransport::takeTx()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::string out;
    out.swap(tx_);
    return out;
}

size_t QueueTransport::txPending() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return tx_.size();
}

} // namespace tefconsole::io
