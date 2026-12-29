#include "tefconsole/io/serial_transport.h"

#include <cerrno>
#include <cstring>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#ifndef __ANDROID__
#include <glob.h>
#endif
#include <poll.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace tefconsole::io {

#ifdef _WIN32

namespace {

int baudConstant(int baud)
{
    switch (baud) {
    case 9600: return CBR_9600;
    case 19200: return CBR_19200;
    case 38400: return CBR_38400;
    case 57600: return CBR_57600;
    case 115200: return CBR_115200;
    case 230400: return CBR_230400;
    case 460800: return CBR_460800;
    case 921600: return CBR_921600;
    default: return CBR_115200;
    }
}

} // namespace

SerialTransport::~SerialTransport()
{
    close();
}

bool SerialTransport::open(const std::string& path, int baud)
{
    close();
    std::string device = path;
    if (device.rfind("\\\\.\\", 0) != 0) {
        device = "\\\\.\\" + device;
    }
    HANDLE h = CreateFileA(device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        last_error_ = "CreateFile failed for " + path + " (winerr " +
                      std::to_string(GetLastError()) + ")";
        return false;
    }
    DCB dcb {};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(h, &dcb)) {
        last_error_ = "GetCommState failed";
        CloseHandle(h);
        return false;
    }
    dcb.BaudRate = static_cast<DWORD>(baudConstant(baud));
    dcb.ByteSize = 8;
    dcb.StopBits = ONESTOPBIT;
    dcb.Parity = NOPARITY;
    dcb.fBinary = TRUE;
    dcb.fDtrControl = DTR_CONTROL_ENABLE;
    dcb.fRtsControl = RTS_CONTROL_ENABLE;
    if (!SetCommState(h, &dcb)) {
        last_error_ = "SetCommState failed";
        CloseHandle(h);
        return false;
    }
    COMMTIMEOUTS timeouts {};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = 50;
    timeouts.ReadTotalTimeoutMultiplier = 0;
    timeouts.WriteTotalTimeoutConstant = 1000;
    timeouts.WriteTotalTimeoutMultiplier = 0;
    SetCommTimeouts(h, &timeouts);
    PurgeComm(h, PURGE_RXCLEAR | PURGE_TXCLEAR);
    handle_ = reinterpret_cast<long long>(h);
    last_error_.clear();
    return true;
}

void SerialTransport::close()
{
    if (handle_ >= 0) {
        CloseHandle(reinterpret_cast<HANDLE>(handle_));
        handle_ = -1;
    }
}

int SerialTransport::read(uint8_t* buffer, size_t max_len, int timeout_ms)
{
    if (handle_ < 0) {
        last_error_ = "port not open";
        return -1;
    }
    DWORD read = 0;
    COMMTIMEOUTS timeouts {};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = static_cast<DWORD>(timeout_ms > 0 ? timeout_ms : 1);
    SetCommTimeouts(reinterpret_cast<HANDLE>(handle_), &timeouts);
    if (!ReadFile(reinterpret_cast<HANDLE>(handle_), buffer, static_cast<DWORD>(max_len),
                  &read, nullptr)) {
        last_error_ = "ReadFile failed (winerr " + std::to_string(GetLastError()) + ")";
        return -1;
    }
    return static_cast<int>(read);
}

int SerialTransport::write(const uint8_t* data, size_t len)
{
    if (handle_ < 0) {
        last_error_ = "port not open";
        return -1;
    }
    DWORD written = 0;
    if (!WriteFile(reinterpret_cast<HANDLE>(handle_), data, static_cast<DWORD>(len),
                   &written, nullptr)) {
        last_error_ = "WriteFile failed (winerr " + std::to_string(GetLastError()) + ")";
        return -1;
    }
    return static_cast<int>(written);
}

std::vector<std::string> listSerialPorts()
{
    std::vector<std::string> ports;
    for (int i = 1; i <= 32; ++i) {
        std::string name = "COM" + std::to_string(i);
        std::string device = "\\\\.\\" + name;
        HANDLE h = CreateFileA(device.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                               OPEN_EXISTING, 0, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            CloseHandle(h);
            ports.push_back(name);
        }
    }
    return ports;
}

#else

namespace {

speed_t baudConstant(int baud)
{
    switch (baud) {
    case 9600: return B9600;
    case 19200: return B19200;
    case 38400: return B38400;
    case 57600: return B57600;
    case 115200: return B115200;
#ifdef B230400
    case 230400: return B230400;
#endif
#ifdef B460800
    case 460800: return B460800;
#endif
#ifdef B921600
    case 921600: return B921600;
#endif
    default: return B115200;
    }
}

} // namespace

SerialTransport::~SerialTransport()
{
    close();
}

bool SerialTransport::open(const std::string& path, int baud)
{
    close();
    int fd = ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        last_error_ = "open(" + path + ") failed: " + std::strerror(errno);
        return false;
    }
    termios tty {};
    if (tcgetattr(fd, &tty) != 0) {
        last_error_ = "tcgetattr failed: " + std::string(std::strerror(errno));
        ::close(fd);
        return false;
    }
    cfmakeraw(&tty);
    speed_t speed = baudConstant(baud);
    cfsetispeed(&tty, speed);
    cfsetospeed(&tty, speed);
    tty.c_cflag |= (CLOCAL | CREAD);
    tty.c_cflag &= ~static_cast<tcflag_t>(CRTSCTS);
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 0;
    if (tcsetattr(fd, TCSANOW, &tty) != 0) {
        last_error_ = "tcsetattr failed: " + std::string(std::strerror(errno));
        ::close(fd);
        return false;
    }
    tcflush(fd, TCIOFLUSH);
    handle_ = fd;
    last_error_.clear();
    return true;
}

void SerialTransport::close()
{
    if (handle_ >= 0) {
        ::close(static_cast<int>(handle_));
        handle_ = -1;
    }
}

int SerialTransport::read(uint8_t* buffer, size_t max_len, int timeout_ms)
{
    if (handle_ < 0) {
        last_error_ = "port not open";
        return -1;
    }
    int fd = static_cast<int>(handle_);
    pollfd pfd {};
    pfd.fd = fd;
    pfd.events = POLLIN;
    int poll_rc = ::poll(&pfd, 1, timeout_ms);
    if (poll_rc < 0) {
        if (errno == EINTR) {
            return 0;
        }
        last_error_ = "poll failed: " + std::string(std::strerror(errno));
        return -1;
    }
    if (poll_rc == 0) {
        return 0;
    }
    if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) {
        // Still drain readable bytes first; caller sees disconnect on next call.
        if (!(pfd.revents & POLLIN)) {
            last_error_ = "port disconnected";
            return -1;
        }
    }
    ssize_t n = ::read(fd, buffer, max_len);
    if (n < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return 0;
        }
        last_error_ = "read failed: " + std::string(std::strerror(errno));
        return -1;
    }
    if (n == 0) {
        last_error_ = "port closed by peer";
        return -1;
    }
    return static_cast<int>(n);
}

int SerialTransport::write(const uint8_t* data, size_t len)
{
    if (handle_ < 0) {
        last_error_ = "port not open";
        return -1;
    }
    int fd = static_cast<int>(handle_);
    size_t offset = 0;
    while (offset < len) {
        ssize_t n = ::write(fd, data + offset, len - offset);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                pollfd pfd {};
                pfd.fd = fd;
                pfd.events = POLLOUT;
                if (::poll(&pfd, 1, 1000) <= 0) {
                    last_error_ = "write timeout";
                    return -1;
                }
                continue;
            }
            if (errno == EINTR) {
                continue;
            }
            last_error_ = "write failed: " + std::string(std::strerror(errno));
            return -1;
        }
        offset += static_cast<size_t>(n);
    }
    return static_cast<int>(offset);
}

std::vector<std::string> listSerialPorts()
{
    std::vector<std::string> ports;
#if defined(__ANDROID__)
    // Android USB serial is handled by the JNI USB bridge, not /dev nodes.
    return ports;
#else
#if defined(__APPLE__)
    const char* patterns[] = {"/dev/cu.*", "/dev/tty.usb*"};
#else
    const char* patterns[] = {"/dev/ttyACM*", "/dev/ttyUSB*", "/dev/ttyS*"};
#endif
    for (const char* pattern : patterns) {
        glob_t gl {};
        if (glob(pattern, 0, nullptr, &gl) == 0) {
            for (size_t i = 0; i < gl.gl_pathc; ++i) {
                ports.emplace_back(gl.gl_pathv[i]);
            }
            globfree(&gl);
        }
    }
    return ports;
#endif
}

#endif

} // namespace tefconsole::io
