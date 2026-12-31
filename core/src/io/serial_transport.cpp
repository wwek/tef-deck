#include "tefconsole/io/serial_transport.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstring>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winreg.h>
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

namespace {

std::string toLowerAscii(std::string text)
{
    for (char& ch : text) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return text;
}

std::string trimPortName(const std::string& raw)
{
    size_t start = 0;
    while (start < raw.size() &&
           (raw[start] == '\0' || std::isspace(static_cast<unsigned char>(raw[start])))) {
        ++start;
    }
    size_t end = raw.size();
    while (end > start &&
           (raw[end - 1] == '\0' || std::isspace(static_cast<unsigned char>(raw[end - 1])))) {
        --end;
    }
    return raw.substr(start, end - start);
}

int parseComNumber(const std::string& port_name)
{
    const std::string lo = toLowerAscii(port_name);
    if (lo.rfind("com", 0) != 0 || lo.size() <= 3) {
        return 1000000;
    }
    int num = 0;
    for (size_t i = 3; i < lo.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(lo[i]))) {
            return 1000000;
        }
        if (num > 100000) {
            return 1000000;
        }
        num = num * 10 + (lo[i] - '0');
    }
    return num > 0 ? num : 1000000;
}

int windowsSerialPortTier(const std::string& device_key)
{
    const std::string lo = toLowerAscii(device_key);
    if (lo.find("bth") != std::string::npos || lo.find("bluetooth") != std::string::npos) {
        return 2;
    }
    if (lo.find("usb") != std::string::npos || lo.find("vcp") != std::string::npos ||
        lo.find("silab") != std::string::npos || lo.find("ftdi") != std::string::npos ||
        lo.find("ch34") != std::string::npos || lo.find("prolific") != std::string::npos ||
        lo.find("cdc") != std::string::npos) {
        return 0;
    }
    return 1;
}

} // namespace

std::vector<std::string> sortWindowsSerialPorts(
    const std::vector<WindowsSerialPortEntry>& entries)
{
    struct Candidate {
        std::string port_name;
        std::string lower_name;
        int tier = 1;
        int com_num = 1000000;
    };

    std::vector<Candidate> candidates;
    candidates.reserve(entries.size());
    std::unordered_set<std::string> seen;

    for (const auto& entry : entries) {
        const std::string cleaned = trimPortName(entry.port_name);
        if (cleaned.empty()) {
            continue;
        }
        const std::string lower = toLowerAscii(cleaned);
        if (!seen.insert(lower).second) {
            continue;
        }
        Candidate c;
        c.port_name = cleaned;
        c.lower_name = lower;
        c.tier = windowsSerialPortTier(entry.device_key);
        c.com_num = parseComNumber(cleaned);
        candidates.push_back(std::move(c));
    }

    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.tier != b.tier) {
            return a.tier < b.tier;
        }
        if (a.com_num != b.com_num) {
            return a.com_num < b.com_num;
        }
        return a.lower_name < b.lower_name;
    });

    std::vector<std::string> result;
    result.reserve(candidates.size());
    for (auto& c : candidates) {
        result.push_back(std::move(c.port_name));
    }
    return result;
}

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
    case 230400: return 230400;
    case 460800: return 460800;
    case 921600: return 921600;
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
    // Read active COM ports from the kernel registry map without calling CreateFile().
    // Blindly opening COM ports hangs for tens of seconds on offline Bluetooth virtual
    // SPP ports and can toggle DTR/RTS on attached USB microcontrollers.
    HKEY hkey = nullptr;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM", 0, KEY_READ,
                      &hkey) != ERROR_SUCCESS) {
        return {};
    }

    DWORD value_count = 0;
    DWORD max_name_len = 0;
    DWORD max_data_len = 0;
    std::vector<WindowsSerialPortEntry> entries;
    if (RegQueryInfoKeyA(hkey, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, &value_count,
                         &max_name_len, &max_data_len, nullptr, nullptr) == ERROR_SUCCESS &&
        value_count > 0) {
        const size_t name_cap = std::max<size_t>(static_cast<size_t>(max_name_len) + 2U, 260U);
        const size_t data_cap = std::max<size_t>(static_cast<size_t>(max_data_len) + 2U, 260U);
        std::vector<char> name_buf(name_cap, '\0');
        std::vector<BYTE> data_buf(data_cap, 0);
        entries.reserve(value_count);

        for (DWORD i = 0; i < value_count; ++i) {
            DWORD name_len = static_cast<DWORD>(name_buf.size() - 1U);
            DWORD data_len = static_cast<DWORD>(data_buf.size() - 1U);
            DWORD value_type = 0;
            const LONG rc = RegEnumValueA(hkey, i, name_buf.data(), &name_len, nullptr,
                                          &value_type, data_buf.data(), &data_len);
            if (rc != ERROR_SUCCESS) {
                continue;
            }
            if (value_type != REG_SZ && value_type != REG_EXPAND_SZ) {
                continue;
            }
            name_buf[name_len] = '\0';
            data_buf[data_len] = '\0';
            const std::string device_key(name_buf.data(), name_len);
            const std::string port_name(reinterpret_cast<const char*>(data_buf.data()), data_len);
            entries.push_back({device_key, port_name});
        }
    }

    RegCloseKey(hkey);
    return sortWindowsSerialPorts(entries);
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
