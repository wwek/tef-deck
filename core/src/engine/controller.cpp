#include "tefconsole/engine/controller.h"

#include "tefconsole/io/serial_transport.h"

#include <algorithm>
#include <chrono>

namespace tefconsole::engine {
namespace {

uint64_t nowMillis()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

} // namespace

RadioController::RadioController(std::unique_ptr<io::Transport> transport)
    : transport_(std::move(transport))
{
    state_.mode = protocol::TunerMode::FM;
    state_.freq_khz = protocol::defaultFrequencyKhz(state_.mode);
    state_.step_khz = protocol::defaultStepKhz(state_.mode);
    state_.scan_from_khz = protocol::defaultScanFromKhz(state_.mode);
    state_.scan_to_khz = protocol::defaultScanToKhz(state_.mode);
    state_.scan_step_khz = protocol::defaultScanStepKhz(state_.mode);
}

RadioController::~RadioController()
{
    disconnect();
}

void RadioController::setTransport(std::unique_ptr<io::Transport> transport)
{
    if (running_.load()) {
        disconnect();
    }
    transport_ = std::move(transport);
}

void RadioController::setEventCallback(EventCallback callback)
{
    std::lock_guard<std::mutex> lock(mutex_);
    callback_ = std::move(callback);
}

void RadioController::notify()
{
    EventCallback cb;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cb = callback_;
    }
    if (cb) {
        cb();
    }
}

void RadioController::pushLogLocked(LogEntry::Kind kind, const std::string& text)
{
    LogEntry entry;
    entry.kind = kind;
    entry.timestamp_ms = nowMillis();
    entry.text = text;
    logs_.push_back(std::move(entry));
    constexpr size_t kMaxLogs = 1200;
    if (logs_.size() > kMaxLogs) {
        logs_.erase(logs_.begin(), logs_.begin() + static_cast<long>(logs_.size() - kMaxLogs));
    }
}

void RadioController::pushLog(LogEntry::Kind kind, const std::string& text)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pushLogLocked(kind, text);
    }
    notify();
}

bool RadioController::connect(const std::string& path, int baud)
{
    if (running_.load() || reader_.joinable() || connected_.load()) {
        disconnect();
    }
    if (!transport_) {
        transport_ = std::make_unique<io::SerialTransport>();
    }
    if (!transport_->open(path, baud)) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_ = transport_->lastError();
            pushLogLocked(LogEntry::Kind::Error, "open " + path + " failed: " + last_error_);
            state_.connected = false;
            state_.session_ready = false;
        }
        notify();
        return false;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        rx_buffer_.clear();
        state_.connected = true;
        state_.session_ready = false;
        state_.scan_active = false;
        last_error_.clear();
        rds_decoder_.reset();
        state_.rds = RdsState {};
        pushLogLocked(LogEntry::Kind::System, "opened " + path + " at " + std::to_string(baud) + " baud");
    }
    connected_.store(true);
    running_.store(true);
    reader_ = std::thread(&RadioController::readLoop, this);
    notify();
    // Handshake: firmware replies OK.
    return sendCommand("x", true);
}

void RadioController::disconnect()
{
    running_.store(false);
    if (reader_.joinable()) {
        reader_.join();
    }
    bool was_connected = connected_.exchange(false);
    if (transport_ && transport_->isOpen()) {
        transport_->close();
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        was_connected = was_connected || state_.connected;
        state_.connected = false;
        state_.session_ready = false;
        state_.scan_active = false;
        if (was_connected) {
            pushLogLocked(LogEntry::Kind::System, "disconnected");
        }
    }
    if (was_connected) {
        notify();
    }
}

bool RadioController::isConnected() const
{
    return connected_.load();
}

std::string RadioController::lastError() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return last_error_;
}

RadioState RadioController::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_;
}

std::vector<LogEntry> RadioController::logs() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return logs_;
}

void RadioController::clearLogs()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        logs_.clear();
    }
    notify();
}

bool RadioController::sendCommand(const std::string& command, bool log_tx)
{
    if (!connected_.load() || !transport_ || !transport_->isOpen()) {
        return false;
    }
    std::string line = command + "\n";
    int written = transport_->write(reinterpret_cast<const uint8_t*>(line.data()), line.size());
    if (written != static_cast<int>(line.size())) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_ = transport_->lastError();
            pushLogLocked(LogEntry::Kind::Error, "write failed: " + last_error_);
        }
        notify();
        return false;
    }
    if (log_tx) {
        pushLog(LogEntry::Kind::Tx, command);
    }
    return true;
}

bool RadioController::sendRaw(const std::string& line)
{
    return sendCommand(line, true);
}

void RadioController::syncRdsLocked()
{
    state_.rds.pi = rds_decoder_.pi();
    state_.rds.pty = rds_decoder_.pty();
    state_.rds.tp = rds_decoder_.tp();
    state_.rds.ta = rds_decoder_.ta();
    state_.rds.ms = rds_decoder_.ms();
    state_.rds.ps_ready = rds_decoder_.psReady();
    state_.rds.rt_ready = rds_decoder_.rtReady();
    state_.rds.ps = rds_decoder_.ps();
    state_.rds.rt = rds_decoder_.rt();
    state_.rds.pty_label = rds_decoder_.ptyLabel();
    state_.rds.af = rds_decoder_.afCodes();
}

void RadioController::handleLineLocked(const std::string& line, bool* notify_log_rx)
{
    auto events = protocol::parseLine(line);
    if (events.empty()) {
        return;
    }
    bool scan_only = true;
    for (const auto& ev : events) {
        if (ev.type != protocol::WireEvent::Type::ScanPoint) {
            scan_only = false;
            break;
        }
    }
    if (*notify_log_rx && !scan_only) {
        pushLogLocked(LogEntry::Kind::Rx, line);
    }

    for (const auto& ev : events) {
        switch (ev.type) {
        case protocol::WireEvent::Type::Ok:
            state_.session_ready = true;
            state_.connected = true;
            pushLogLocked(LogEntry::Kind::System, "session established");
            break;
        case protocol::WireEvent::Type::Disconnect:
            state_.session_ready = false;
            state_.connected = false;
            connected_.store(false);
            pushLogLocked(LogEntry::Kind::System, "device closed session");
            break;
        case protocol::WireEvent::Type::Error:
            last_error_ = ev.error;
            pushLogLocked(LogEntry::Kind::Error, "device error: " + ev.error);
            break;
        case protocol::WireEvent::Type::Frequency:
            state_.freq_khz = ev.freq_khz;
            if (ev.step_khz > 0) {
                state_.step_khz = ev.step_khz;
            }
            state_.scan_seek_done = false;
            break;
        case protocol::WireEvent::Type::Mode:
            state_.mode = ev.mode;
            break;
        case protocol::WireEvent::Type::Fine:
            state_.fine_10hz = ev.fine_10hz;
            break;
        case protocol::WireEvent::Type::SsbAgc:
            state_.ssb_agc = ev.value;
            break;
        case protocol::WireEvent::Type::Calibration:
            state_.calibration_ppm = ev.value;
            break;
        case protocol::WireEvent::Type::NarrowPitch:
            state_.narrow_pitch_hz = ev.value;
            break;
        case protocol::WireEvent::Type::Bandwidth:
            state_.bandwidth = ev.value;
            break;
        case protocol::WireEvent::Type::Volume:
            state_.volume = ev.value;
            break;
        case protocol::WireEvent::Type::Deemphasis:
            state_.deemphasis = ev.value;
            break;
        case protocol::WireEvent::Type::Agc:
            state_.agc = ev.value;
            break;
        case protocol::WireEvent::Type::Alignment:
            state_.alignment = 0;
            break;
        case protocol::WireEvent::Type::OutputMode:
            state_.output_mode = ev.value;
            break;
        case protocol::WireEvent::Type::Squelch:
            state_.squelch = ev.value;
            break;
        case protocol::WireEvent::Type::QualityInterval:
            state_.quality_interval_ms = ev.value;
            break;
        case protocol::WireEvent::Type::Antenna:
            state_.antenna = ev.value;
            break;
        case protocol::WireEvent::Type::Filter:
            break;
        case protocol::WireEvent::Type::EqIms:
            state_.eq_enabled = ev.value != 0;
            state_.ims_enabled = ev.value2 != 0;
            if (ev.value3 >= 0) {
                state_.nr_enabled = ev.value3 != 0;
            }
            break;
        case protocol::WireEvent::Type::Signal:
            state_.stereo = ev.stereo;
            state_.level_dbf = ev.level;
            state_.has_level = true;
            state_.wam = ev.value;
            state_.usn = ev.value2;
            state_.bw_khz = ev.value3;
            break;
        case protocol::WireEvent::Type::Pi:
            rds_decoder_.setPi(ev.pi_hex);
            syncRdsLocked();
            break;
        case protocol::WireEvent::Type::Rds: {
            protocol::RdsGroup grp;
            grp.b = static_cast<uint16_t>(ev.rds_b);
            grp.c = static_cast<uint16_t>(ev.rds_c);
            grp.d = static_cast<uint16_t>(ev.rds_d);
            grp.err = static_cast<uint8_t>(ev.rds_err);
            (void)rds_decoder_.group(grp);
            syncRdsLocked();
            break;
        }
        case protocol::WireEvent::Type::ScanBegin:
            state_.scan_active = true;
            state_.scan_seek_done = false;
            if (!state_.scan_max_hold) {
                state_.scan_points.clear();
            }
            break;
        case protocol::WireEvent::Type::ScanPoint:
            if (state_.scan_max_hold) {
                auto it = std::find_if(state_.scan_points.begin(), state_.scan_points.end(),
                                       [&](const protocol::ScanPoint& pt) {
                                           return pt.freq_khz == ev.freq_khz;
                                       });
                if (it != state_.scan_points.end()) {
                    if (ev.level > it->level) {
                        it->level = ev.level;
                    }
                } else {
                    state_.scan_points.push_back({ev.freq_khz, ev.level});
                }
            } else {
                state_.scan_points.push_back({ev.freq_khz, ev.level});
            }
            break;
        case protocol::WireEvent::Type::ScanEnd:
            state_.scan_active = false;
            break;
        case protocol::WireEvent::Type::SeekDone:
            state_.scan_seek_done = true;
            break;
        case protocol::WireEvent::Type::Raw:
        case protocol::WireEvent::Type::None:
        default:
            break;
        }
    }
}

void RadioController::readLoop()
{
    std::vector<uint8_t> buffer(256);
    while (running_.load()) {
        if (!transport_ || !transport_->isOpen()) {
            break;
        }
        int n = transport_->read(buffer.data(), buffer.size(), 50);
        if (n < 0) {
            bool notify_needed = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = transport_->lastError();
                state_.connected = false;
                state_.session_ready = false;
                state_.scan_active = false;
                pushLogLocked(LogEntry::Kind::Error, "read failed: " + last_error_);
                notify_needed = true;
            }
            connected_.store(false);
            if (notify_needed) {
                notify();
            }
            break;
        }
        if (n == 0) {
            continue;
        }
        bool notify_log_rx = true;
        bool got_line = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            rx_buffer_.append(reinterpret_cast<const char*>(buffer.data()),
                              static_cast<size_t>(n));
            size_t newline = 0;
            while ((newline = rx_buffer_.find('\n')) != std::string::npos) {
                std::string line = rx_buffer_.substr(0, newline);
                rx_buffer_.erase(0, newline + 1);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                handleLineLocked(line, &notify_log_rx);
                got_line = true;
            }
            if (rx_buffer_.size() > 4096) {
                rx_buffer_.clear();
            }
        }
        if (got_line) {
            notify();
        }
    }
    running_.store(false);
}

// --- Command wrappers ---

bool RadioController::setMode(protocol::TunerMode mode)
{
    return sendCommand(protocol::commandMode(mode));
}

bool RadioController::tune(uint32_t freq_khz, std::optional<int> fine_10hz)
{
    return sendCommand(protocol::commandTune(freq_khz, fine_10hz));
}

bool RadioController::setFine(int fine_10hz)
{
    return sendCommand(protocol::commandFine(fine_10hz));
}

bool RadioController::setBandwidth(int value)
{
    return sendCommand(protocol::commandBandwidth(value));
}

bool RadioController::setVolume(int volume)
{
    return sendCommand(protocol::commandVolume(volume));
}

bool RadioController::setDeemphasis(int value)
{
    return sendCommand(protocol::commandDeemphasis(value));
}

bool RadioController::setAgc(int agc)
{
    return sendCommand(protocol::commandAgc(agc));
}

bool RadioController::setOutputMode(int mode)
{
    return sendCommand(protocol::commandOutputMode(mode));
}

bool RadioController::setSquelch(int squelch)
{
    return sendCommand(protocol::commandSquelch(squelch));
}

bool RadioController::setAntenna(int antenna)
{
    return sendCommand(protocol::commandAntenna(antenna));
}

bool RadioController::setEqIms(bool eq, bool ims, std::optional<bool> nr)
{
    return sendCommand(protocol::commandEqIms(eq, ims, nr));
}

bool RadioController::setSsbAgc(bool fast)
{
    return sendCommand(protocol::commandSsbAgc(fast));
}

bool RadioController::setNarrowPitch(int hz)
{
    return sendCommand(protocol::commandNarrowPitch(hz));
}

bool RadioController::setCalibrationPpm(int ppm)
{
    return sendCommand(protocol::commandCalibrationPpm(ppm));
}

bool RadioController::setQualityInterval(int ms)
{
    return sendCommand(protocol::commandQualityInterval(ms));
}

bool RadioController::setScanMaxHold(bool enabled)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.scan_max_hold = enabled;
    }
    notify();
    return true;
}

bool RadioController::startScan(uint32_t from_khz, uint32_t to_khz, uint32_t step_khz,
                                int bandwidth_hz, bool repeat)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.scan_from_khz = from_khz;
        state_.scan_to_khz = to_khz;
        state_.scan_step_khz = step_khz;
        state_.scan_repeat = repeat;
        state_.scan_active = true;
        if (!state_.scan_max_hold) {
            state_.scan_points.clear();
        }
    }
    notify();
    if (!sendCommand(protocol::commandScanFrom(from_khz))) {
        return false;
    }
    if (!sendCommand(protocol::commandScanTo(to_khz))) {
        return false;
    }
    if (!sendCommand(protocol::commandScanStep(step_khz))) {
        return false;
    }
    if (bandwidth_hz >= 0) {
        if (!sendCommand(protocol::commandScanBandwidth(bandwidth_hz))) {
            return false;
        }
    }
    return sendCommand(protocol::commandScanStart(repeat));
}

bool RadioController::stopScan()
{
    bool sent = sendCommand(protocol::commandScanStop());
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.scan_active = false;
    }
    notify();
    return sent;
}

bool RadioController::tuneToScanPeak()
{
    protocol::ScanPoint best {};
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& pt : state_.scan_points) {
            if (!found || pt.level > best.level) {
                best = pt;
                found = true;
            }
        }
    }
    if (!found) {
        return false;
    }
    return tune(best.freq_khz);
}

bool RadioController::requestStateDump()
{
    bool ok = sendCommand("M?");
    ok = sendCommand("T?") && ok;
    return ok;
}

} // namespace tefconsole::engine
