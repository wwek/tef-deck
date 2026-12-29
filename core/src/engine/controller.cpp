#include "tefconsole/engine/controller.h"

#include "tefconsole/io/serial_transport.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace tefconsole::engine {
namespace {

uint64_t nowMillis()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

} // namespace

uint32_t snapScanFrequencyKhz(double raw_khz, uint32_t tune_step_khz,
                              uint32_t from_khz, uint32_t to_khz)
{
    const double step = static_cast<double>(std::max<uint32_t>(1, tune_step_khz));
    double snapped = std::round(raw_khz / step) * step;
    if (to_khz >= from_khz) {
        snapped = std::clamp(snapped, static_cast<double>(from_khz),
                             static_cast<double>(to_khz));
    }
    return static_cast<uint32_t>(std::max(0.0, snapped));
}

bool nearestScanPoint(const std::vector<protocol::ScanPoint>& points, double freq_khz,
                      protocol::ScanPoint* out)
{
    if (points.empty()) {
        return false;
    }
    const protocol::ScanPoint* best = &points.front();
    double best_dist = std::fabs(static_cast<double>(best->freq_khz) - freq_khz);
    for (const protocol::ScanPoint& pt : points) {
        const double dist = std::fabs(static_cast<double>(pt.freq_khz) - freq_khz);
        if (dist < best_dist) {
            best = &pt;
            best_dist = dist;
        }
    }
    if (out != nullptr) {
        *out = *best;
    }
    return true;
}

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
    constexpr size_t kMaxLogText = 512;
    entry.text = text.size() <= kMaxLogText ? text : text.substr(0, kMaxLogText) + "...";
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
        state_.has_capabilities = false;
        capabilities_requested_ = false;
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
    RdsState& rds = state_.rds;
    const int old_pi = rds.pi;
    const int old_pty = rds.pty;
    const bool old_tp = rds.tp;
    const bool old_ta = rds.ta;
    const bool old_ms = rds.ms;
    const std::string old_ps = rds.ps;
    const std::string old_rt = rds.rt;
    const std::string old_pty_label = rds.pty_label;
    const std::vector<uint8_t> old_af = rds.af;

    rds.pi = rds_decoder_.pi();
    rds.pty = rds_decoder_.pty();
    rds.tp = rds_decoder_.tp();
    rds.ta = rds_decoder_.ta();
    rds.ms = rds_decoder_.ms();
    rds.ps_ready = rds_decoder_.psReady();
    rds.rt_ready = rds_decoder_.rtReady();
    rds.ps = rds_decoder_.ps();
    rds.rt = rds_decoder_.rt();
    rds.pty_label = rds_decoder_.ptyLabel();
    rds.af = rds_decoder_.afCodes();

    auto pushHistory = [&rds](std::string line) {
        if (!rds.history.empty() && rds.history.back() == line) {
            return;
        }
        rds.history.push_back(std::move(line));
        if (rds.history.size() > 100) {
            rds.history.erase(rds.history.begin());
        }
    };
    if (rds.pi != old_pi && rds.pi >= 0) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "PI %04X", static_cast<unsigned>(rds.pi & 0xFFFF));
        pushHistory(buf);
    }
    if (rds.pty != old_pty && rds.pty >= 0) {
        pushHistory("PTY " + std::to_string(rds.pty) + " " + rds.pty_label);
    }
    if (rds.ps != old_ps && rds.ps_ready && !rds.ps.empty()) {
        pushHistory("PS " + rds.ps);
    }
    if (rds.rt != old_rt && rds.rt_ready && !rds.rt.empty()) {
        pushHistory("RT " + rds.rt);
    }
    if (rds.tp != old_tp || rds.ta != old_ta || rds.ms != old_ms) {
        pushHistory(std::string("TP=") + (rds.tp ? "1" : "0") +
                    " TA=" + (rds.ta ? "1" : "0") + " MS=" + (rds.ms ? "1" : "0"));
    }
    for (uint8_t code : rds.af) {
        if (std::find(old_af.begin(), old_af.end(), code) != old_af.end()) {
            continue;
        }
        const int khz = protocol::RdsDecoder::afToFreqKhz(code);
        char buf[32];
        if (khz > 0) {
            std::snprintf(buf, sizeof(buf), "%.1f MHz", static_cast<double>(khz) / 1000.0);
        } else {
            std::snprintf(buf, sizeof(buf), "code %u", static_cast<unsigned>(code));
        }
        pushHistory(std::string("AF ") + buf);
    }
    (void)old_pty_label;
}

void RadioController::handleExtCapabilityLocked(const protocol::WireEvent& ev)
{
    state_.has_capabilities = true;
    state_.capabilities.clear();
    for (const auto& entry : ev.fields) {
        state_.capabilities[entry.first] = entry.second;
    }
    auto get = [&](const char* key) -> std::string {
        auto it = state_.capabilities.find(key);
        return it == state_.capabilities.end() ? std::string() : it->second;
    };
    auto getInt = [&](const char* key, int fallback = 0) -> int {
        std::string value = get(key);
        if (value.empty()) {
            return fallback;
        }
        try {
            return std::stoi(value);
        } catch (...) {
            return fallback;
        }
    };
    auto getBool = [&](const char* key) -> bool {
        return getInt(key, 0) != 0;
    };
    state_.firmware_version = get("version");
    state_.chip_version = getInt("chip_version");
    state_.chip_model = get("chip_model");
    state_.cap_air = getBool("air");
    state_.cap_ssb = getBool("ssb");
    state_.cap_sam = getBool("sam");
    state_.cap_nfm = getBool("nfm");
    state_.cap_polar = getBool("polar");
    state_.cap_fmsi = getBool("fmsi");
    state_.cap_fmsi_unlocked = getBool("fmsi_unlocked");
    state_.cap_mpx_spectrum = getBool("mpx_spectrum");
    state_.cap_decoder = getBool("decoder");
    state_.cap_iq_supported = getBool("iq_supported");
    state_.cap_iq_lowif12 = getBool("iq_lowif12");
    state_.cap_iq_stereo_offset = getBool("iq_stereo_offset");
    state_.cap_iq_zero_if = getBool("iq_zero_if");
    state_.cap_iq_draft_q = getBool("iq_draft_q");
    state_.cap_disc_supported = getBool("disc_supported");
    state_.cap_am_filters = getInt("am_filters");
    state_.cap_fm_own_filters = getInt("fm_own_filters");
    state_.cap_iq_modes = get("iq_modes");
    state_.cap_iq_offset_choices = get("iq_offset_choices");
    state_.cap_disc_bw_options = get("disc_bw_options");
}

void RadioController::handleLineLocked(const std::string& line, bool* notify_log_rx)
{
    auto events = protocol::parseLine(line);
    if (events.empty()) {
        return;
    }
    bool scan_only = true;
    bool decoder_text_only = true;
    for (const auto& ev : events) {
        if (ev.type != protocol::WireEvent::Type::ScanPoint) {
            scan_only = false;
        }
        if (ev.type != protocol::WireEvent::Type::ExtDecoderText) {
            decoder_text_only = false;
        }
    }
    if (*notify_log_rx && !scan_only && !decoder_text_only) {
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
            state_.freq_hz = ev.freq_khz * 1000U;
            if (ev.step_khz > 0) {
                state_.step_khz = ev.step_khz;
            }
            state_.scan_seek_done = false;
            break;
        case protocol::WireEvent::Type::Mode:
            state_.mode = ev.mode;
            state_.raw_mode = protocol::RawMode::Off;
            state_.demod = ev.mode == protocol::TunerMode::AM ? protocol::Demod::AM
                                                             : protocol::Demod::WFM;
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
        case protocol::WireEvent::Type::AlignmentValue:
            state_.alignment = ev.value;
            break;
        case protocol::WireEvent::Type::OutputMode:
            state_.output_mode = ev.value;
            break;
        case protocol::WireEvent::Type::Squelch:
            state_.squelch = ev.value;
            break;
        case protocol::WireEvent::Type::QualityInterval:
            if (ev.value >= 1 && ev.value < 31) {
                state_.scan_sensitivity = ev.value;
            } else if (ev.value >= 31 && ev.value <= 1000) {
                state_.quality_interval_ms = ev.value;
            }
            break;
        case protocol::WireEvent::Type::Antenna:
            state_.antenna = ev.value;
            break;
        case protocol::WireEvent::Type::Filter:
            if (ev.value >= 0) {
                state_.filter_index = ev.value;
            }
            break;
        case protocol::WireEvent::Type::AutoSquelch:
            state_.auto_squelch_enabled = ev.value != 0;
            break;
        case protocol::WireEvent::Type::DxScan:
            state_.dx_scan_enabled = ev.value != 0;
            break;
        case protocol::WireEvent::Type::ScanHold:
            state_.scan_hold = ev.value;
            break;
        case protocol::WireEvent::Type::SeekStart:
            state_.seeking = true;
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
            state_.scan_round_points = 0;
            if (!state_.scan_max_hold) {
                state_.scan_points.clear();
                state_.has_scan_peak = false;
                state_.scan_peak = protocol::ScanPoint {};
            } else {
                state_.has_scan_peak = false;
                for (const protocol::ScanPoint& pt : state_.scan_points) {
                    if (!state_.has_scan_peak || pt.level > state_.scan_peak.level) {
                        state_.scan_peak = pt;
                        state_.has_scan_peak = true;
                    }
                }
            }
            break;
        case protocol::WireEvent::Type::ScanPoint: {
            ++state_.scan_round_points;
            state_.scan_last_freq_khz = ev.freq_khz;
            state_.scan_last_level = ev.level;
            protocol::ScanPoint current {ev.freq_khz, ev.level};
            constexpr size_t kMaxScanPoints = 16384;
            if (state_.scan_max_hold) {
                auto it = std::find_if(state_.scan_points.begin(), state_.scan_points.end(),
                                       [&](const protocol::ScanPoint& pt) {
                                           return pt.freq_khz == ev.freq_khz;
                                       });
                if (it != state_.scan_points.end()) {
                    if (ev.level > it->level) {
                        it->level = ev.level;
                    }
                    current = *it;
                } else if (state_.scan_points.size() < kMaxScanPoints) {
                    state_.scan_points.push_back(current);
                }
            } else if (state_.scan_points.size() < kMaxScanPoints) {
                state_.scan_points.push_back(current);
            }
            if (!state_.has_scan_peak || current.level > state_.scan_peak.level) {
                state_.scan_peak = current;
                state_.has_scan_peak = true;
            }
            break;
        }
        case protocol::WireEvent::Type::ScanEnd:
            state_.scan_active = false;
            break;
        case protocol::WireEvent::Type::SeekDone:
            state_.scan_seek_done = true;
            state_.seeking = false;
            break;
        case protocol::WireEvent::Type::ExtCapability:
            handleExtCapabilityLocked(ev);
            break;
        case protocol::WireEvent::Type::ExtMode:
            state_.raw_mode = ev.raw_mode;
            if (ev.raw_mode == protocol::RawMode::Off) {
                state_.demod = ev.demod;
                state_.mode = state_.demod == protocol::Demod::AM ||
                                      state_.demod == protocol::Demod::USB ||
                                      state_.demod == protocol::Demod::LSB ||
                                      state_.demod == protocol::Demod::SAM ||
                                      state_.demod == protocol::Demod::CW ||
                                      state_.demod == protocol::Demod::RTTY ||
                                      state_.demod == protocol::Demod::PSK ||
                                      state_.demod == protocol::Demod::NFM
                                  ? protocol::TunerMode::AM
                                  : protocol::TunerMode::FM;
            } else if (ev.raw_mode == protocol::RawMode::DISC) {
                if (ev.disc_profile != protocol::DiscProfile::Off) {
                    state_.disc_profile = ev.disc_profile;
                }
            } else if (ev.raw_mode == protocol::RawMode::IQ) {
                if (ev.bw_khz == 12 || ev.bw_khz == 17) {
                    state_.iq_bw_khz = ev.bw_khz;
                }
            }
            break;
        case protocol::WireEvent::Type::ExtDisc:
            state_.disc_profile = ev.disc_profile;
            if (ev.disc_profile == protocol::DiscProfile::Off) {
                state_.raw_mode = protocol::RawMode::Off;
            } else {
                state_.raw_mode = protocol::RawMode::DISC;
            }
            break;
        case protocol::WireEvent::Type::ExtBand:
            state_.band = ev.band;
            if (ev.freq_hz > 0) {
                state_.freq_hz = ev.freq_hz;
                state_.freq_khz = ev.freq_hz / 1000U;
            }
            break;
        case protocol::WireEvent::Type::ExtTune:
            if (ev.freq_hz > 0) {
                state_.freq_hz = ev.freq_hz;
                state_.freq_khz = ev.freq_hz / 1000U;
            }
            state_.seeking = false;
            break;
        case protocol::WireEvent::Type::ExtFilter:
            if (ev.text == "am") {
                state_.am_filter = ev.value;
            } else if (ev.text == "fm") {
                state_.fm_custom_bw_khz = ev.value;
            }
            break;
        case protocol::WireEvent::Type::ExtBandwidth:
            state_.bandwidth = ev.value;
            state_.bandwidth_hz = ev.value;
            break;
        case protocol::WireEvent::Type::ExtStep:
            state_.step_hz = static_cast<uint32_t>(std::max(0, ev.value));
            if (ev.value > 0) {
                state_.step_khz = std::max(1, ev.value / 1000);
            }
            break;
        case protocol::WireEvent::Type::ExtMuteTune:
            state_.no_mute_tuning = ev.value != 0;
            break;
        case protocol::WireEvent::Type::ExtSsbAgc:
            state_.ssb_agc_fast = ev.value != 0;
            state_.ssb_agc = ev.value != 0 ? 1 : 0;
            break;
        case protocol::WireEvent::Type::ExtSamSide:
            state_.sam_side = ev.value;
            break;
        case protocol::WireEvent::Type::ExtPolar:
            state_.polar_mode = ev.value;
            break;
        case protocol::WireEvent::Type::ExtFmsi:
            state_.fmsi_enabled = ev.value != 0;
            break;
        case protocol::WireEvent::Type::ExtDecoder:
            state_.decoder_mode = ev.text.empty() ? "off" : ev.text;
            break;
        case protocol::WireEvent::Type::ExtDecoderText:
            if (!ev.text.empty()) {
                state_.decoder_mode = ev.text;
            }
            if (!ev.text2.empty()) {
                state_.decoder_text += ev.text2;
                state_.decoder_text.push_back('\n');
                if (state_.decoder_text.size() > 128U * 1024U) {
                    state_.decoder_text.erase(0, state_.decoder_text.size() - 64U * 1024U);
                }
            }
            break;
        case protocol::WireEvent::Type::ExtIq:
            state_.raw_mode = ev.raw_mode;
            state_.iq_mode = ev.text.empty() ? "off" : ev.text;
            if (ev.raw_mode == protocol::RawMode::Off) {
                state_.iq_mode = "off";
                state_.iq_offset_hz = 0;
                state_.iq_experimental = false;
                state_.iq_draft = false;
            } else {
                state_.iq_offset_hz = ev.offset_hz;
                state_.iq_experimental = ev.flag;
                state_.iq_draft = ev.flag2;
                if (ev.bw_khz == 12 || ev.bw_khz == 17) {
                    state_.iq_bw_khz = ev.bw_khz;
                }
            }
            break;
        case protocol::WireEvent::Type::ExtError:
            last_error_ = ev.error;
            pushLogLocked(LogEntry::Kind::Error, "device @ERR: " + ev.error);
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
        bool request_caps = false;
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
                if (state_.session_ready && !capabilities_requested_) {
                    capabilities_requested_ = true;
                    request_caps = true;
                }
            }
            if (rx_buffer_.size() > 4096) {
                rx_buffer_.clear();
            }
        }
        if (request_caps) {
            (void)sendCommand(protocol::commandExtCap());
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
        state_.scan_round_points = 0;
        state_.scan_total_points =
            (to_khz >= from_khz && step_khz > 0)
                ? static_cast<int>((to_khz - from_khz) / step_khz + 1)
                : 0;
        if (!state_.scan_max_hold) {
            state_.scan_points.clear();
            state_.has_scan_peak = false;
            state_.scan_peak = protocol::ScanPoint {};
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
    // FMDX/XDR firmware cancels scan on an empty line; reference consoles use
    // x. Send both so scanning stops cleanly on either firmware generation.
    bool sent = sendCommand(protocol::commandScanStop(), false);
    if (sent) {
        (void)sendCommand("x", false);
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        state_.scan_active = false;
    }
    notify();
    return sent;
}

bool RadioController::tuneToScanFrequency(uint32_t freq_khz)
{
    return tune(freq_khz);
}

bool RadioController::setExtMode(protocol::Demod demod)
{
    return sendCommand(protocol::commandExtMode(demod));
}

bool RadioController::setExtDisc(protocol::DiscProfile profile)
{
    return sendCommand(protocol::commandExtDisc(profile));
}

bool RadioController::setExtBand(protocol::Band band)
{
    return sendCommand(protocol::commandExtBand(band));
}

bool RadioController::setExtTuneHz(uint32_t freq_hz)
{
    return sendCommand(protocol::commandExtTuneHz(freq_hz));
}

bool RadioController::setExtFilterAm(int choice)
{
    return sendCommand(protocol::commandExtFilterAm(choice));
}

bool RadioController::setExtFilterFm(int bw_khz)
{
    return sendCommand(protocol::commandExtFilterFm(bw_khz));
}

bool RadioController::setExtBandwidth(uint32_t hz)
{
    return sendCommand(protocol::commandExtBandwidth(hz));
}

bool RadioController::setExtStep(uint32_t hz)
{
    return sendCommand(protocol::commandExtStep(hz));
}

bool RadioController::setExtMuteTune(bool no_mute)
{
    return sendCommand(protocol::commandExtMuteTune(no_mute));
}

bool RadioController::setExtSsbAgc(bool fast)
{
    return sendCommand(protocol::commandExtSsbAgc(fast));
}

bool RadioController::setExtSamSide(int side)
{
    return sendCommand(protocol::commandExtSamSide(side));
}

bool RadioController::setExtPolar(int mode)
{
    return sendCommand(protocol::commandExtPolar(mode));
}

bool RadioController::setExtFmsi(std::optional<bool> enabled)
{
    return sendCommand(protocol::commandExtFmsi(enabled));
}

bool RadioController::setExtDecoder(const std::string& mode, int rtty_mode, bool reverse,
                                    int pitch_hz)
{
    return sendCommand(protocol::commandExtDecoder(mode, rtty_mode, reverse, pitch_hz));
}

bool RadioController::enterIqLowif12(std::optional<int> bw_khz)
{
    return sendCommand(protocol::commandExtIqLowif12(bw_khz));
}

bool RadioController::enterIqOffset(int offset_hz, std::optional<int> bw_khz)
{
    return sendCommand(protocol::commandExtIqOffset(offset_hz, bw_khz));
}

bool RadioController::enterIqZeroIf(std::optional<int> bw_khz)
{
    return sendCommand(protocol::commandExtIqZeroIf(bw_khz));
}

bool RadioController::exitIq()
{
    return sendCommand(protocol::commandExtIqOff());
}

bool RadioController::requestCapabilities()
{
    return sendCommand(protocol::commandExtCap());
}

bool RadioController::seek(int direction)
{
    std::string cmd = protocol::commandSeek(direction);
    if (cmd.empty()) {
        return false;
    }
    return sendCommand(cmd);
}

bool RadioController::setAutoSquelch(std::optional<bool> enabled)
{
    return sendCommand(protocol::commandAutoSquelch(enabled));
}

bool RadioController::setScanSensitivity(int sensitivity)
{
    std::string cmd = protocol::commandScanSensitivity(sensitivity);
    if (cmd.empty()) {
        return false;
    }
    return sendCommand(cmd);
}

bool RadioController::setDxScan(std::optional<bool> enabled)
{
    return sendCommand(protocol::commandDxScan(enabled));
}

bool RadioController::setScanHold(int hold)
{
    std::string cmd = protocol::commandScanHold(hold);
    if (cmd.empty()) {
        return false;
    }
    return sendCommand(cmd);
}

bool RadioController::setScanFilter(int filter_code)
{
    return sendCommand(protocol::commandScanFilter(filter_code));
}

bool RadioController::setScanAntenna(int antenna)
{
    return sendCommand(protocol::commandScanAntenna(antenna));
}

bool RadioController::setFilterIndex(int index)
{
    return sendCommand(protocol::commandFilterIndex(index));
}

bool RadioController::setAlignmentDb(int db)
{
    return sendCommand(protocol::commandAlignmentDb(db));
}

bool RadioController::statusDump()
{
    return sendCommand(protocol::commandStatusDump());
}

bool RadioController::debugSnapshot()
{
    return sendCommand(protocol::commandDebugSnapshot());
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
