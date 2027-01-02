#include "tefdeck/engine/controller.h"

#include "tefdeck/engine/operating_mode.h"
#include "tefdeck/io/queue_transport.h"
#include "tefdeck/io/serial_transport.h"
#include "tefdeck/io/tcp_transport.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>

namespace tefdeck::engine {
namespace {

uint64_t nowMillis()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

uint64_t steadyMillis()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

bool isValidSaltLine(const std::string& line)
{
    // xdrd and ESP32 xdr_tcp emit a 16-char token from [A-Za-z0-9_-].
    // Accept 8..64 printable non-whitespace chars that are not protocol responses.
    if (line.size() < 8 || line.size() > 64) {
        return false;
    }
    if (line == "a0" || line == "a1" || line == "OK" || line == "X") {
        return false;
    }
    for (unsigned char c : line) {
        if (c <= 0x20 || c >= 0x7F) {
            return false;
        }
    }
    return true;
}

int parseIntSafe(const std::string& val, int fallback = 0)
{
    if (val.empty()) {
        return fallback;
    }
    try {
        return std::stoi(val);
    } catch (...) {
        return fallback;
    }
}

constexpr size_t kMaxRxBufferNormal = 4096;
constexpr size_t kMaxRxBufferScan = 65536;

size_t rxBufferLimitFor(const std::string& rx_buffer)
{
    for (unsigned char ch : rx_buffer) {
        if (std::isspace(ch)) {
            continue;
        }
        return ch == 'U' ? kMaxRxBufferScan : kMaxRxBufferNormal;
    }
    return kMaxRxBufferNormal;
}

std::string redactSensitiveCommand(const std::string& command)
{
    // Redact sensitive password/credential commands (case-insensitive, leading whitespace trimmed):
    //   NP,<pw>, WF,<ssid>,<pw>, @SYS,tcp,pass|password|pwd,<pw>, @SYS,wifi,sta,<ssid>,<pw>,
    //   and any @SYS,<domain>,<pass|password|pwd|psk|secret|sta>,... variants.
    size_t start = 0;
    while (start < command.size() &&
           (command[start] == ' ' || command[start] == '\t' || command[start] == '\r')) {
        ++start;
    }
    std::string safe_cmd = command.substr(start);
    std::string lower_cmd = safe_cmd;
    for (char& ch : lower_cmd) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    if (lower_cmd.rfind("np,", 0) == 0) {
        return safe_cmd.substr(0, 3) + "<redacted>";
    }
    if (lower_cmd.rfind("wf,", 0) == 0) {
        const size_t second_comma = safe_cmd.find(',', 3);
        if (second_comma != std::string::npos) {
            return safe_cmd.substr(0, second_comma + 1) + "<redacted>";
        }
        return safe_cmd.substr(0, 3) + "<redacted>";
    }
    if (lower_cmd.rfind("@sys,", 0) == 0) {
        // Scan all comma-separated fields from index >= 2 (trimmed) so both
        // 3-token (@SYS,tcp,pass,<pw>) and 4-token (@SYS,tcp,set,pass,<pw>) forms
        // are strictly redacted.
        size_t pos = 0;
        size_t field_idx = 0;
        while (pos <= lower_cmd.size()) {
            const size_t next = lower_cmd.find(',', pos);
            const size_t len =
                (next == std::string::npos) ? (lower_cmd.size() - pos) : (next - pos);
            size_t t_start = pos;
            size_t t_end = pos + len;
            while (t_start < t_end &&
                   std::isspace(static_cast<unsigned char>(lower_cmd[t_start]))) {
                ++t_start;
            }
            while (t_end > t_start &&
                   std::isspace(static_cast<unsigned char>(lower_cmd[t_end - 1]))) {
                --t_end;
            }
            if (field_idx >= 2) {
                const std::string tok = lower_cmd.substr(t_start, t_end - t_start);
                if (tok == "sta") {
                    if (next == std::string::npos) {
                        return safe_cmd;
                    }
                    const size_t ssid_end = safe_cmd.find(',', next + 1);
                    if (ssid_end != std::string::npos) {
                        return safe_cmd.substr(0, ssid_end + 1) + "<redacted>";
                    }
                    return safe_cmd.substr(0, next + 1) + "<redacted>";
                }
                if (tok == "pass" || tok == "password" || tok == "pwd" ||
                    tok == "psk" || tok == "secret" ||
                    tok.find("pass") != std::string::npos ||
                    tok.find("pwd") != std::string::npos) {
                    if (next == std::string::npos) {
                        return safe_cmd;
                    }
                    return safe_cmd.substr(0, next + 1) + "<redacted>";
                }
            }
            if (next == std::string::npos) {
                break;
            }
            pos = next + 1;
            ++field_idx;
        }
    }
    return safe_cmd;
}

} // namespace

bool isSupportedExtStepHz(uint32_t hz)
{
    switch (hz) {
    case 0U:
    case 10U:
    case 100U:
    case 1000U:
    case 8330U:
    case 8333U:
        return true;
    default:
        return false;
    }
}

const char* transportKindName(TransportKind kind)
{
    switch (kind) {
    case TransportKind::Serial: return "serial";
    case TransportKind::UsbQueue: return "usb";
    case TransportKind::XdrTcp: return "tcp";
    case TransportKind::None:
    default: return "none";
    }
}

const char* connectionPhaseName(ConnectionPhase phase)
{
    switch (phase) {
    case ConnectionPhase::Connecting: return "connecting";
    case ConnectionPhase::Authenticating: return "authenticating";
    case ConnectionPhase::Handshaking: return "handshaking";
    case ConnectionPhase::Ready: return "ready";
    case ConnectionPhase::Reconnecting: return "reconnecting";
    case ConnectionPhase::AuthFailed: return "auth_failed";
    case ConnectionPhase::Disconnected:
    default: return "disconnected";
    }
}

const char* authRoleName(AuthRole role)
{
    return role == AuthRole::Guest ? "guest" : "owner";
}

uint32_t snapScanFrequencyKhz(double raw_khz, uint32_t tune_step_khz,
                              uint32_t from_khz, uint32_t to_khz)
{
    if (!std::isfinite(raw_khz)) {
        return from_khz;
    }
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

void ScanViewport::setFullRange(double from_khz, double to_khz, double step_khz)
{
    const double lo = std::max(1.0, std::min(from_khz, to_khz));
    const double hi = std::max(lo + 1.0, std::max(from_khz, to_khz));
    const double full_span = hi - lo;
    const double step = std::max(1.0, step_khz);
    const double new_min_span = std::min(full_span, std::max(0.5, step * 1.5));
    const bool range_changed =
        std::fabs(lo - full_from_khz) > 1e-6 || std::fabs(hi - full_to_khz) > 1e-6;
    full_from_khz = lo;
    full_to_khz = hi;
    min_span_khz = new_min_span;
    if (range_changed || view_to_khz <= view_from_khz) {
        reset();
    } else {
        clamp();
    }
}

void ScanViewport::clamp()
{
    const double full_span = std::max(1.0, full_to_khz - full_from_khz);
    const double min_span = std::clamp(min_span_khz, 0.5, full_span);
    if (view_to_khz <= view_from_khz) {
        view_from_khz = full_from_khz;
        view_to_khz = full_to_khz;
        return;
    }
    const double span = std::clamp(view_to_khz - view_from_khz, min_span, full_span);
    view_from_khz = std::clamp(view_from_khz, full_from_khz, full_to_khz - span);
    view_to_khz = view_from_khz + span;
}

void ScanViewport::reset()
{
    view_from_khz = full_from_khz;
    view_to_khz = full_to_khz;
}

void ScanViewport::zoomBy(double factor, double anchor_ratio)
{
    clamp();
    if (!std::isfinite(factor) || factor <= 0.0) {
        return;
    }
    const double ratio = std::clamp(anchor_ratio, 0.0, 1.0);
    const double full_span = std::max(1.0, full_to_khz - full_from_khz);
    const double min_span = std::clamp(min_span_khz, 0.5, full_span);
    const double cur_span = std::max(min_span, view_to_khz - view_from_khz);
    const double new_span = std::clamp(cur_span * factor, min_span, full_span);
    const double anchor = view_from_khz + cur_span * ratio;
    const double nf = std::clamp(anchor - new_span * ratio, full_from_khz, full_to_khz - new_span);
    view_from_khz = nf;
    view_to_khz = nf + new_span;
}

void ScanViewport::panByNormalizedDelta(double delta_norm)
{
    clamp();
    if (!std::isfinite(delta_norm)) {
        return;
    }
    const double full_span = std::max(1.0, full_to_khz - full_from_khz);
    const double cur_span = view_to_khz - view_from_khz;
    if (cur_span >= full_span - 1e-9) {
        return;
    }
    const double shift = delta_norm * cur_span;
    const double nf = std::clamp(view_from_khz + shift, full_from_khz, full_to_khz - cur_span);
    view_from_khz = nf;
    view_to_khz = nf + cur_span;
}

double ScanViewport::zoomRatio() const
{
    const double full_span = std::max(1.0, full_to_khz - full_from_khz);
    const double cur_span = std::max(1e-6, view_to_khz - view_from_khz);
    return std::max(1.0, full_span / cur_span);
}

double ScanViewport::viewSpanKhz() const
{
    return std::max(0.0, view_to_khz - view_from_khz);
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

std::shared_ptr<io::Transport> RadioController::currentTransport() const
{
    std::lock_guard<std::mutex> lock(transport_mutex_);
    return transport_;
}

void RadioController::replaceTransport(std::shared_ptr<io::Transport> transport)
{
    std::lock_guard<std::mutex> lock(transport_mutex_);
    transport_ = std::move(transport);
}

void RadioController::setTransport(std::unique_ptr<io::Transport> transport)
{
    setSharedTransport(std::shared_ptr<io::Transport>(std::move(transport)));
}

void RadioController::setSharedTransport(std::shared_ptr<io::Transport> transport)
{
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
    if (running_.load() || reader_.joinable()) {
        disconnectLocked();
    }
    replaceTransport(std::move(transport));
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
    bool is_serial = false;
    {
        std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
        if (running_.load() || reader_.joinable() || connected_.load()) {
            disconnectLocked();
        }
        stop_requested_.store(false);
        reconnect_now_.store(false);
        auto transport = currentTransport();
        if (!transport) {
            transport = std::make_shared<io::SerialTransport>();
            replaceTransport(transport);
        }
        const bool is_queue = dynamic_cast<io::QueueTransport*>(transport.get()) != nullptr;
        const bool is_real_serial = dynamic_cast<io::SerialTransport*>(transport.get()) != nullptr;
        const TransportKind kind = is_queue ? TransportKind::UsbQueue : TransportKind::Serial;
        is_serial = is_real_serial;
        if (!transport->open(path, baud)) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = transport->lastError();
                pushLogLocked(LogEntry::Kind::Error, "open " + path + " failed: " + last_error_);
                state_.connected = false;
                state_.session_ready = false;
                state_.transport_kind = kind;
                state_.conn_phase = ConnectionPhase::Disconnected;
                state_.endpoint_label = path;
                state_.last_error = last_error_;
            }
            notify();
            return false;
        }

        last_rx_steady_ms_.store(steadyMillis());
        {
            std::lock_guard<std::mutex> lock(mutex_);
            rx_buffer_.clear();
            state_.connected = true;
            state_.session_ready = false;
            state_.transport_kind = kind;
            state_.conn_phase = ConnectionPhase::Handshaking;
            state_.auth_role = AuthRole::Owner;
            state_.endpoint_label = path;
            state_.active_profile_id.clear();
            state_.online_auth = 0;
            state_.online_guest = 0;
            state_.rtt_ms = -1;
            state_.last_rx_age_ms = 0;
            state_.stream_stalled = false;
            state_.auto_reconnect = false;
            state_.reconnect_attempt = 0;
            state_.reconnect_in_ms = 0;
            resetSessionStateLocked();
            resetCapabilitiesLocked();
            capabilities_requested_ = false;
            info_requested_ = false;
            cap_probe_sent_ms_ = 0;
            last_error_.clear();
            state_.last_error.clear();
            pushLogLocked(LogEntry::Kind::System, "opened " + path + " at " + std::to_string(baud) + " baud");
        }
        connected_.store(true);
        running_.store(true);
        reader_ = std::thread(&RadioController::readLoop, this, transport);
    }
    notify();
    if (!is_serial) {
        // Non-SerialTransport (QueueTransport / mock loopback) has no DTR/RTS
        // auto-reset delay; handshake immediately.
        return sendCommand("x", true);
    }
    // Serial initial settle + handshake retries happen inside readLoop() on its
    // local shared_ptr<Transport>, keeping disconnect()/requestStop() non-blocking
    // and immune to cross-session 'x' races.
    return true;
}

bool RadioController::connectTcp(const TcpConnectOptions& raw_options)
{
    {
        std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
        if (running_.load() || reader_.joinable() || connected_.load()) {
            disconnectLocked();
        }

        TcpConnectOptions opts = raw_options;
        if (opts.port == 0) {
            opts.port = 7373;
        }
        std::string parsed_host;
        uint16_t parsed_port = opts.port;
        if (!io::TcpTransport::parseEndpoint(opts.host, &parsed_host, &parsed_port, opts.port)) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = "invalid TCP host";
                state_.connected = false;
                state_.session_ready = false;
                state_.transport_kind = TransportKind::XdrTcp;
                state_.conn_phase = ConnectionPhase::Disconnected;
                state_.last_error = last_error_;
                pushLogLocked(LogEntry::Kind::Error, "TCP connect failed: " + last_error_);
            }
            notify();
            return false;
        }
        opts.host = parsed_host;
        opts.port = parsed_port;
        opts.connect_timeout_ms = std::clamp(opts.connect_timeout_ms, 200, 30000);
        opts.initial_reconnect_ms = std::clamp(opts.initial_reconnect_ms, 20, 30000);
        opts.max_reconnect_ms = std::clamp(opts.max_reconnect_ms, opts.initial_reconnect_ms, 60000);
        opts.stall_timeout_ms = std::clamp(opts.stall_timeout_ms, 500, 60000);

        const std::string ep_addr = opts.host + ":" + std::to_string(opts.port);
        const std::string ep_label =
            opts.profile_name.empty() ? ep_addr : (opts.profile_name + " (" + ep_addr + ")");

        stop_requested_.store(false);
        reconnect_now_.store(false);
        connected_.store(false);
        last_rx_steady_ms_.store(0);
        auto tcp = std::make_shared<io::TcpTransport>();
        replaceTransport(tcp);

        {
            std::lock_guard<std::mutex> lock(mutex_);
            rx_buffer_.clear();
            state_.connected = false;
            state_.session_ready = false;
            state_.transport_kind = TransportKind::XdrTcp;
            state_.conn_phase = ConnectionPhase::Connecting;
            state_.auth_role = opts.guest_only ? AuthRole::Guest : AuthRole::Owner;
            state_.endpoint_label = ep_label;
            state_.active_profile_id = opts.profile_id;
            state_.online_auth = 0;
            state_.online_guest = 0;
            state_.rtt_ms = -1;
            state_.last_rx_age_ms = -1;
            state_.stream_stalled = false;
            state_.auto_reconnect = opts.auto_reconnect;
            state_.reconnect_attempt = 0;
            state_.reconnect_in_ms = 0;
            resetSessionStateLocked();
            resetCapabilitiesLocked();
            capabilities_requested_ = false;
            info_requested_ = false;
            cap_probe_sent_ms_ = 0;
            last_error_.clear();
            state_.last_error.clear();
            pushLogLocked(LogEntry::Kind::System, "connecting XDR TCP " + ep_addr + "...");
        }
        running_.store(true);
        reader_ = std::thread(&RadioController::tcpSessionLoop, this, opts, std::move(tcp));
    }
    notify();
    return true;
}

void RadioController::reconnectNow()
{
    reconnect_now_.store(true);
}

void RadioController::cancelReconnect()
{
    disconnect();
}

void RadioController::requestStop()
{
    stop_requested_.store(true);
    reconnect_now_.store(false);
    running_.store(false);
    auto transport = currentTransport();
    if (transport) {
        transport->close();
    }
}

void RadioController::disconnect()
{
    std::lock_guard<std::mutex> lifecycle_lock(lifecycle_mutex_);
    disconnectLocked();
}

void RadioController::disconnectLocked()
{
    stop_requested_.store(true);
    reconnect_now_.store(false);

    auto transport = currentTransport();

    // Best-effort single non-blocking 'X' before closing an active XDR TCP session (0ms wait).
    const bool send_x = [&]() {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_.transport_kind == TransportKind::XdrTcp && connected_.load();
    }();
    if (send_x && transport && transport->isOpen()) {
        if (auto* tcp = dynamic_cast<io::TcpTransport*>(transport.get())) {
            const std::string bye = protocol::commandDisconnect() + "\n";
            if (tcp->writeNoWait(reinterpret_cast<const uint8_t*>(bye.data()), bye.size()) > 0) {
                pushLog(LogEntry::Kind::Tx, protocol::commandDisconnect());
            }
        }
    }

    running_.store(false);
    if (transport) {
        transport->close();
    }
    if (reader_.joinable()) {
        reader_.join();
    }
    bool was_active = connected_.exchange(false);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        was_active = was_active || state_.connected ||
                     state_.conn_phase != ConnectionPhase::Disconnected;
        state_.connected = false;
        state_.session_ready = false;
        state_.conn_phase = ConnectionPhase::Disconnected;
        state_.stream_stalled = false;
        state_.reconnect_in_ms = 0;
        clearScanStateLocked();
        if (was_active) {
            pushLogLocked(LogEntry::Kind::System, "disconnected");
        }
    }
    if (was_active) {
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
    RadioState copy = state_;
    copy.last_error = last_error_;
    const uint64_t last_rx = last_rx_steady_ms_.load();
    if (copy.connected && last_rx > 0) {
        const uint64_t now = steadyMillis();
        copy.last_rx_age_ms = now >= last_rx ? static_cast<int>(now - last_rx) : 0;
    } else {
        copy.last_rx_age_ms = -1;
    }
    return copy;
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

bool RadioController::sendRawLineUnchecked(const std::string& command, bool log_tx)
{
    auto transport = currentTransport();
    if (!transport || !transport->isOpen()) {
        return false;
    }
    std::string line = command + "\n";
    int written = transport->write(reinterpret_cast<const uint8_t*>(line.data()), line.size());
    if (written != static_cast<int>(line.size())) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            last_error_ = transport->lastError();
            state_.last_error = last_error_;
            pushLogLocked(LogEntry::Kind::Error, "write failed: " + last_error_);
        }
        notify();
        return false;
    }
    if (log_tx) {
        pushLog(LogEntry::Kind::Tx, redactSensitiveCommand(command));
    }
    return true;
}

bool RadioController::sendExtCommand(const std::string& command)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (state_.protocol_mode != protocol::ProtocolMode::Extended) {
            return false;
        }
    }
    return sendCommand(command);
}

bool RadioController::sendCommand(const std::string& command, bool log_tx)
{
    auto transport = currentTransport();
    if (!connected_.load() || !transport || !transport->isOpen()) {
        return false;
    }
    bool is_guest = false;
    bool tcp_not_ready = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        is_guest = (state_.auth_role == AuthRole::Guest);
        tcp_not_ready = (state_.transport_kind == TransportKind::XdrTcp &&
                         state_.conn_phase != ConnectionPhase::Ready);
    }
    if (tcp_not_ready && command != "x" && command != "X") {
        pushLog(LogEntry::Kind::System, "TCP session not ready: command blocked");
        return false;
    }
    if (is_guest && command != "x" && command != "X") {
        pushLog(LogEntry::Kind::System, "guest read-only mode: command blocked");
        return false;
    }
    return sendRawLineUnchecked(command, log_tx);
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
    const int old_ecc = rds.ecc;
    const bool old_tp = rds.tp;
    const bool old_ta = rds.ta;
    const bool old_ms = rds.ms;
    const std::string old_ps = rds.ps;
    const std::string old_rt = rds.rt;
    const std::string old_ct = rds.ct_local;
    const std::string old_rtplus_title = rds.rtplus_title;
    const std::string old_rtplus_artist = rds.rtplus_artist;
    const std::string old_pty_label = rds.pty_label;
    const std::vector<uint8_t> old_af = rds.af;

    rds.pi = rds_decoder_.pi();
    rds.pty = rds_decoder_.pty();
    rds.ecc = rds_decoder_.ecc();
    rds.tp = rds_decoder_.tp();
    rds.ta = rds_decoder_.ta();
    rds.ms = rds_decoder_.ms();
    rds.ps_ready = rds_decoder_.psReady();
    rds.rt_ready = rds_decoder_.rtReady();
    rds.ps = rds_decoder_.ps();
    rds.rt = rds_decoder_.rt();
    rds.pty_label = rds_decoder_.ptyLabel();
    rds.ecc_entity = rds_decoder_.eccEntity();
    rds.ct_valid = rds_decoder_.ctValid();
    rds.ct_offset_min = rds_decoder_.ctOffsetMinutes();
    rds.ct_utc = rds_decoder_.ctUtc();
    rds.ct_local = rds_decoder_.ctLocal();
    rds.rtplus_active = rds_decoder_.rtPlusActive();
    rds.rtplus_running = rds_decoder_.rtPlusRunning();
    rds.rtplus_title = rds_decoder_.rtPlusTitle();
    rds.rtplus_artist = rds_decoder_.rtPlusArtist();
    rds.rtplus_album = rds_decoder_.rtPlusAlbum();
    rds.rtplus_station = rds_decoder_.rtPlusStation();
    rds.rtplus_programme = rds_decoder_.rtPlusProgramme();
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
    if (rds.ecc != old_ecc && rds.ecc > 0) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "ECC %02X %s", static_cast<unsigned>(rds.ecc & 0xFF),
                      rds.ecc_entity.c_str());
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
    if ((rds.rtplus_title != old_rtplus_title || rds.rtplus_artist != old_rtplus_artist) &&
        (!rds.rtplus_title.empty() || !rds.rtplus_artist.empty())) {
        std::string line = "RT+";
        if (!rds.rtplus_artist.empty()) line += " Artist=" + rds.rtplus_artist;
        if (!rds.rtplus_title.empty()) line += " Title=" + rds.rtplus_title;
        pushHistory(std::move(line));
    }
    if (rds.ct_valid && rds.ct_local != old_ct) {
        pushHistory("CT " + rds.ct_local);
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

void RadioController::resetCapabilitiesLocked()
{
    state_.protocol_mode = protocol::ProtocolMode::Probing;
    state_.has_capabilities = false;
    state_.cap_proto_version = 0;
    state_.capabilities.clear();
    state_.firmware_version.clear();
    state_.board_id.clear();
    state_.rtc_chip.clear();
    state_.chip_version = 0;
    state_.chip_model.clear();
    state_.cap_air = false;
    state_.cap_oirt = false;
    state_.cap_ssb = false;
    state_.cap_cw = false;
    state_.cap_sam = false;
    state_.cap_nfm = false;
    state_.cap_polar = false;
    state_.cap_fmsi = false;
    state_.cap_fmsi_unlocked = false;
    state_.cap_mpx_spectrum = false;
    state_.cap_decoder = false;
    state_.cap_iq_supported = false;
    state_.cap_iq_complex_supported = false;
    state_.cap_iq_lowif12 = false;
    state_.cap_iq_stereo_offset = false;
    state_.cap_iq_zero_if = false;
    state_.cap_iq_draft_q = false;
    state_.cap_dsp_ring_iq_known = false;
    state_.cap_dsp_ring_iq = false;
    state_.cap_disc_supported = false;
    state_.cap_has_i2s = protocol::TriState::Unknown;
    state_.cap_sig_fs_hz = 0;
    state_.cap_sig_paths.clear();
    state_.cap_sig_iq_draft.clear();
    state_.cap_sig_bw.clear();
    state_.cap_sig_bw_options.clear();
    state_.cap_am_filters = 0;
    state_.cap_fm_own_filters = 0;
    state_.cap_bands.clear();
    state_.cap_demods.clear();
    state_.cap_feats.clear();
    state_.cap_iq_modes.clear();
    state_.cap_iq_modes_list.clear();
    state_.cap_disc_bw_options.clear();
    state_.cap_disc_profiles.clear();
    state_.has_info = false;
    state_.info_stage = -1;
    state_.last_diag.clear();
    state_.diag_fields.clear();
    state_.last_error_code.clear();
    state_.last_error_detail.clear();
    state_.cap_has_net = false;
    state_.cap_net_http_port = 0;
    state_.cap_net_audio_http.clear();
    state_.cap_net_audio_ws.clear();
    state_.cap_net_rtsp_port = 0;
    state_.cap_net_rtp_push = false;
    state_.cap_net_rtp_port = 0;
    state_.cap_net_rtp_fmt.clear();
    state_.sig_format = protocol::SignalFormat::Unknown;
    state_.sig_tap.clear();
    state_.sig_fs_hz = 0;
    state_.sig_center_hz = 0;
    state_.sig_bw_hz = 0;
    state_.sig_draft = false;
    cap_multipart_in_progress_ = false;
    info_requested_ = false;
    // Do NOT clear cap_probe_sent_ms_ here: a truncated @CAP,proto=1 block without
    // @CAP,END must still trip the 400 ms fallback timeout to StandardXdr.
}

void RadioController::clearScanStateLocked()
{
    state_.scan_active = false;
    state_.scan_points.clear();
    state_.has_scan_peak = false;
    state_.scan_peak = protocol::ScanPoint {};
    state_.scan_seek_done = false;
    state_.scan_round_points = 0;
    state_.scan_total_points = 0;
    state_.scan_last_freq_khz = 0;
    state_.scan_last_level = 0.0;
    scan_ctx_band_ = protocol::Band::FM;
    scan_ctx_from_khz_ = 0;
    scan_ctx_to_khz_ = 0;
    scan_ctx_step_khz_ = 0;
}

void RadioController::resetSessionStateLocked()
{
    state_.mode = protocol::TunerMode::FM;
    state_.band = protocol::Band::FM;
    state_.demod = protocol::Demod::WFM;
    state_.freq_khz = protocol::defaultFrequencyKhz(protocol::TunerMode::FM);
    state_.freq_hz = state_.freq_khz * 1000U;
    state_.step_khz = protocol::defaultStepKhz(protocol::TunerMode::FM);
    state_.step_hz = 0;
    state_.fine_10hz = 0;
    state_.bandwidth = 0;
    state_.bandwidth_hz = 0;
    state_.bw_khz = 0;
    state_.raw_mode = protocol::RawMode::Off;
    state_.disc_profile = protocol::DiscProfile::Off;
    state_.iq_mode = "off";
    state_.iq_offset_hz = 0;
    state_.iq_bw_khz = 0;
    state_.iq_draft = false;
    state_.sig_format = protocol::SignalFormat::Unknown;
    state_.sig_tap.clear();
    state_.sig_fs_hz = 0;
    state_.sig_center_hz = 0;
    state_.sig_bw_hz = 0;
    state_.sig_draft = false;
    state_.stereo = protocol::StereoState::Mono;
    state_.level_dbf = 0.0;
    state_.has_level = false;
    state_.snr_db = 0.0;
    state_.has_snr = false;
    state_.wam = 0;
    state_.usn = 0;
    state_.seeking = false;
    state_.has_info = false;
    state_.info_stage = -1;
    rds_decoder_.reset();
    state_.rds = RdsState {};
    clearScanStateLocked();
    iq_assembler_.reset();
}

void RadioController::checkCapProbeTimeoutLocked(uint64_t now_ms, bool* notify_needed)
{
    uint64_t timeout_ms = 400U;
    if (state_.transport_kind == TransportKind::XdrTcp && state_.rtt_ms > 0) {
        // Scale probe timeout with measured TCP RTT (min 400 ms, capped at 3000 ms).
        const uint64_t rtt_scaled = static_cast<uint64_t>(state_.rtt_ms) * 2U + 150U;
        timeout_ms = std::clamp<uint64_t>(rtt_scaled, 400U, 3000U);
    }
    if (state_.session_ready && capabilities_requested_ &&
        state_.protocol_mode == protocol::ProtocolMode::Probing &&
        cap_probe_sent_ms_ > 0 && (now_ms - cap_probe_sent_ms_ >= timeout_ms)) {
        state_.protocol_mode = protocol::ProtocolMode::StandardXdr;
        state_.has_capabilities = false;
        cap_probe_sent_ms_ = 0;
        pushLogLocked(LogEntry::Kind::System,
                      "Standard XDR mode (no @CAP reply within " +
                          std::to_string(timeout_ms) + " ms)");
        if (notify_needed != nullptr) {
            *notify_needed = true;
        }
    }
}

void RadioController::handleExtCapabilityLocked(const protocol::WireEvent& ev)
{
    auto toLower = [](std::string s) {
        for (char& ch : s) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        return s;
    };
    auto hasPipeToken = [&](const std::string& list, const char* needle) -> bool {
        if (list.empty()) {
            return false;
        }
        const std::string target = toLower(needle);
        size_t pos = 0;
        while (pos <= list.size()) {
            size_t next = list.find('|', pos);
            std::string part =
                next == std::string::npos ? list.substr(pos) : list.substr(pos, next - pos);
            if (toLower(part) == target) {
                return true;
            }
            if (next == std::string::npos) {
                break;
            }
            pos = next + 1;
        }
        return false;
    };

    auto splitPipe = [&](const std::string& list) -> std::vector<std::string> {
        std::vector<std::string> out;
        if (list.empty()) {
            return out;
        }
        size_t pos = 0;
        while (pos <= list.size()) {
            size_t next = list.find('|', pos);
            std::string part =
                next == std::string::npos ? list.substr(pos) : list.substr(pos, next - pos);
            if (!part.empty() && toLower(part) != "none") {
                out.push_back(part);
            }
            if (next == std::string::npos) {
                break;
            }
            pos = next + 1;
        }
        return out;
    };

    // Bound total entries stored in state_.capabilities so untrusted servers emitting
    // many unknown @CAP groups cannot grow the map unboundedly across snapshots.
    constexpr size_t kMaxCapabilityEntries = 256;
    auto putCap = [&](const std::string& key, const std::string& val) {
        auto it = state_.capabilities.find(key);
        if (it != state_.capabilities.end()) {
            it->second = val;
        } else if (state_.capabilities.size() < kMaxCapabilityEntries) {
            state_.capabilities.emplace(key, val);
        }
    };

    const std::string group_lower = toLower(ev.cap_group);

    // Case 1: Explicit terminator "@CAP,END" completes a multi-line capability block.
    if (group_lower == "end") {
        cap_multipart_in_progress_ = false;
        state_.has_capabilities = true;
        state_.protocol_mode = protocol::ProtocolMode::Extended;
        cap_probe_sent_ms_ = 0;
        pushLogLocked(LogEntry::Kind::System,
                      "Extended mode (@CAP proto=" + std::to_string(state_.cap_proto_version) + ")");
        return;
    }

    // Check whether this line starts a proto=N multi-line block.
    bool has_proto = false;
    for (const auto& entry : ev.fields) {
        if (entry.first == "proto") {
            has_proto = true;
            break;
        }
    }

    if (has_proto && group_lower.empty()) {
        // "@CAP,proto=1,fw=...,board=...,chip=...,patch=...,rtc=..." resets old cache
        // and enters incremental multi-line merge until "@CAP,END".
        resetCapabilitiesLocked();
        cap_multipart_in_progress_ = true;
        for (const auto& entry : ev.fields) {
            putCap(entry.first, entry.second);
            if (entry.first == "proto") state_.cap_proto_version = parseIntSafe(entry.second);
            else if (entry.first == "fw" || entry.first == "version") state_.firmware_version = entry.second;
            else if (entry.first == "board") state_.board_id = entry.second;
            else if (entry.first == "chip" || entry.first == "chip_model") state_.chip_model = entry.second;
            else if (entry.first == "patch" || entry.first == "chip_version") state_.chip_version = parseIntSafe(entry.second);
            else if (entry.first == "rtc") state_.rtc_chip = entry.second;
        }
        return;
    }

    if (!group_lower.empty()) {
        // Segmented group line "@CAP,<group>,k=v,...": incrementally merge without clearing.
        for (const auto& entry : ev.fields) {
            putCap(group_lower + "." + entry.first, entry.second);
            putCap(entry.first, entry.second);
        }
        auto getEv = [&](const char* key) -> std::optional<std::string> {
            for (const auto& entry : ev.fields) {
                if (entry.first == key) {
                    return entry.second;
                }
            }
            return std::nullopt;
        };
        // 独立 @IQ 机内直采能力位（兼容未来 @CAP,dsp,ring=1 / @CAP,rx,dsp_ring=1 /
        // rx.feat=...|dsp_ring 等多种声明方式）。
        for (const auto& entry : ev.fields) {
            if (entry.first == "dsp_ring" || entry.first == "dsp_ring_iq" ||
                (group_lower == "dsp" && entry.first == "ring")) {
                const std::string v = toLower(entry.second);
                state_.cap_dsp_ring_iq_known = true;
                state_.cap_dsp_ring_iq =
                    !(v == "0" || v == "false" || v == "no" || v == "off" ||
                      v == "none" || v == "unsupported");
            }
        }
        if (group_lower == "rx") {
            if (auto bands = getEv("bands")) {
                state_.cap_bands = *bands;
                state_.cap_air = hasPipeToken(*bands, "air");
                state_.cap_oirt = hasPipeToken(*bands, "oirt");
            }
            if (auto demod = getEv("demod")) {
                state_.cap_demods = *demod;
                state_.cap_ssb = hasPipeToken(*demod, "usb") || hasPipeToken(*demod, "lsb") ||
                                 hasPipeToken(*demod, "ssb");
                state_.cap_cw = hasPipeToken(*demod, "cw");
                state_.cap_sam = hasPipeToken(*demod, "sam");
                state_.cap_nfm = hasPipeToken(*demod, "nfm");
            }
            if (auto feat = getEv("feat")) {
                state_.cap_feats = *feat;
                state_.cap_fmsi = hasPipeToken(*feat, "fmsi") ||
                                  hasPipeToken(*feat, "fmsi_unlocked") ||
                                  hasPipeToken(*feat, "fmsi_locked");
                state_.cap_fmsi_unlocked = hasPipeToken(*feat, "fmsi_unlocked");
                state_.cap_mpx_spectrum = hasPipeToken(*feat, "mpx");
                state_.cap_polar = hasPipeToken(*feat, "polar");
                state_.cap_decoder = hasPipeToken(*feat, "dec") || hasPipeToken(*feat, "decoder");
                if (hasPipeToken(*feat, "dsp_ring") || hasPipeToken(*feat, "dsp_ring_iq") ||
                    hasPipeToken(*feat, "iq_ring")) {
                    state_.cap_dsp_ring_iq_known = true;
                    state_.cap_dsp_ring_iq = true;
                }
            }
            if (auto am_flt = getEv("am_flt")) {
                state_.cap_am_filters = parseIntSafe(*am_flt);
            }
            if (auto fm_flt = getEv("fm_flt")) {
                state_.cap_fm_own_filters = parseIntSafe(*fm_flt);
            }
        } else if (group_lower == "sig") {
            if (auto i2s = getEv("i2s")) {
                state_.cap_has_i2s = protocol::parseTriState(*i2s);
            }
            if (auto fs = getEv("fs")) {
                state_.cap_sig_fs_hz = parseIntSafe(*fs);
            }
            if (auto paths = getEv("paths")) {
                state_.cap_sig_paths = *paths;
                state_.cap_disc_supported = hasPipeToken(*paths, "disc");
                state_.cap_iq_lowif12 = hasPipeToken(*paths, "if") ||
                                        hasPipeToken(*paths, "if12") ||
                                        hasPipeToken(*paths, "lowif12");
                state_.cap_iq_complex_supported =
                    hasPipeToken(*paths, "iq") || hasPipeToken(*paths, "iq40") ||
                    hasPipeToken(*paths, "complex_iq");
                state_.cap_iq_supported = state_.cap_iq_lowif12 || state_.cap_iq_complex_supported;
            }
            if (auto disc = getEv("disc")) {
                state_.cap_disc_bw_options = *disc;
                state_.cap_disc_profiles = splitPipe(*disc);
                if (!state_.cap_disc_profiles.empty()) {
                    state_.cap_disc_supported = true;
                }
            }
            if (auto iq_modes = getEv("iq_modes")) {
                state_.cap_iq_modes = *iq_modes;
                state_.cap_iq_modes_list = splitPipe(*iq_modes);
                state_.cap_iq_zero_if = hasPipeToken(*iq_modes, "zero_if");
                state_.cap_iq_stereo_offset = hasPipeToken(*iq_modes, "offset6") ||
                                              hasPipeToken(*iq_modes, "offset8") ||
                                              hasPipeToken(*iq_modes, "offset12") ||
                                              hasPipeToken(*iq_modes, "stereo_offset");
            }
            if (auto iq_draft = getEv("iq_draft")) {
                state_.cap_sig_iq_draft = *iq_draft;
                const std::string low = toLower(*iq_draft);
                state_.cap_iq_draft_q =
                    (low == "1" || low == "true" || hasPipeToken(*iq_draft, "zero_if") ||
                     hasPipeToken(*iq_draft, "stereo_offset"));
            }
            if (auto sig_bw = getEv("sig_bw")) {
                state_.cap_sig_bw = *sig_bw;
                state_.cap_sig_bw_options.clear();
                for (const std::string& tok : splitPipe(*sig_bw)) {
                    const int bw = parseIntSafe(tok, 0);
                    if (bw > 0) {
                        state_.cap_sig_bw_options.push_back(bw);
                    }
                }
                // Keep sig_bw sorted ascending & deduplicated regardless of firmware order.
                std::sort(state_.cap_sig_bw_options.begin(), state_.cap_sig_bw_options.end());
                state_.cap_sig_bw_options.erase(
                    std::unique(state_.cap_sig_bw_options.begin(),
                                state_.cap_sig_bw_options.end()),
                    state_.cap_sig_bw_options.end());
            }
        } else if (group_lower == "net") {
            state_.cap_has_net = true;
            if (auto hp = getEv("http_port")) {
                state_.cap_net_http_port = parseIntSafe(*hp);
            }
            if (auto ah = getEv("audio_http")) {
                state_.cap_net_audio_http = *ah;
            }
            if (auto aw = getEv("audio_ws")) {
                state_.cap_net_audio_ws = *aw;
            }
            if (auto rp = getEv("rtsp_port")) {
                state_.cap_net_rtsp_port = parseIntSafe(*rp);
            }
            if (auto rtp_en = getEv("rtp_push")) {
                state_.cap_net_rtp_push = parseIntSafe(*rtp_en) != 0;
            }
            if (auto rtp_p = getEv("rtp_port")) {
                state_.cap_net_rtp_port = parseIntSafe(*rtp_p);
            }
            if (auto rtp_f = getEv("rtp_fmt")) {
                state_.cap_net_rtp_fmt = *rtp_f;
            }
        }
        // Unknown groups are silently ignored without disturbing existing capabilities.
        return;
    }

    // Legacy single-line "@CAP,version=..." fallback is retired per Layer C;
    // only proto=1 segmented @CAP + @CAP,END is accepted.
    pushLogLocked(LogEntry::Kind::System,
                  "ignored non-proto=1 @CAP line (requires segmented proto=1 + @CAP,END)");
}

void RadioController::handleLineLocked(const std::string& line, bool* notify_log_rx)
{
    auto events = protocol::parseLine(line);
    if (events.empty()) {
        return;
    }
    bool scan_only = true;
    bool decoder_text_only = true;
    bool iq_block_only = true;
    for (const auto& ev : events) {
        if (ev.type != protocol::WireEvent::Type::ScanPoint) {
            scan_only = false;
        }
        if (ev.type != protocol::WireEvent::Type::ExtDecoderText) {
            decoder_text_only = false;
        }
        if (ev.type != protocol::WireEvent::Type::ExtIqMeta &&
            ev.type != protocol::WireEvent::Type::ExtIqData &&
            ev.type != protocol::WireEvent::Type::ExtIqEnd) {
            iq_block_only = false;
        }
    }
    if (*notify_log_rx && !scan_only && !decoder_text_only && !iq_block_only) {
        pushLogLocked(LogEntry::Kind::Rx, line);
    }

    bool saw_scan_point = false;
    for (const auto& ev : events) {
        switch (ev.type) {
        case protocol::WireEvent::Type::Ok:
            state_.session_ready = true;
            state_.connected = true;
            state_.conn_phase = ConnectionPhase::Ready;
            state_.stream_stalled = false;
            pushLogLocked(LogEntry::Kind::System, "session established");
            break;
        case protocol::WireEvent::Type::Disconnect:
            state_.session_ready = false;
            state_.connected = false;
            state_.conn_phase = ConnectionPhase::Disconnected;
            connected_.store(false);
            pushLogLocked(LogEntry::Kind::System, "device closed session");
            break;
        case protocol::WireEvent::Type::TcpAuthFailed:
            state_.session_ready = false;
            state_.connected = false;
            state_.conn_phase = ConnectionPhase::AuthFailed;
            last_error_ = "XDR TCP authentication failed (password rejected)";
            state_.last_error = last_error_;
            connected_.store(false);
            pushLogLocked(LogEntry::Kind::Error, last_error_);
            break;
        case protocol::WireEvent::Type::TcpGuestMode:
            state_.auth_role = AuthRole::Guest;
            pushLogLocked(LogEntry::Kind::System, "XDR TCP guest read-only mode granted");
            break;
        case protocol::WireEvent::Type::TcpOnlineUsers:
            state_.online_auth = ev.value;
            state_.online_guest = ev.value2;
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
            if (ev.mode != state_.mode) {
                state_.bandwidth = 0;
                state_.bandwidth_hz = 0;
                state_.bw_khz = 0;
                if (!state_.scan_active && !state_.scan_points.empty()) {
                    state_.scan_points.clear();
                    state_.has_scan_peak = false;
                    state_.scan_peak = protocol::ScanPoint {};
                    scan_ctx_from_khz_ = 0;
                    scan_ctx_to_khz_ = 0;
                    scan_ctx_step_khz_ = 0;
                }
            }
            state_.mode = ev.mode;
            state_.raw_mode = protocol::RawMode::Off;
            state_.sig_format = protocol::SignalFormat::RealAf;
            state_.sig_tap.clear();
            state_.iq_mode = "off";
            state_.disc_profile = protocol::DiscProfile::Off;
            state_.iq_offset_hz = 0;
            state_.iq_bw_khz = 0;
            state_.sig_fs_hz = 0;
            state_.sig_center_hz = 0;
            state_.sig_bw_hz = 0;
            state_.sig_draft = false;
            state_.iq_draft = false;
            state_.demod = ev.mode == protocol::TunerMode::AM ? protocol::Demod::AM
                                                             : protocol::Demod::WFM;
            break;
        case protocol::WireEvent::Type::Bandwidth:
            state_.bandwidth = ev.value;
            state_.bandwidth_hz = ev.value;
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
            if (ev.value >= 31 && ev.value <= 1000) {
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
            if (ev.value3 > 0) {
                const int sig_bw_hz = ev.value3 * 1000;
                // Keep exact sub-kHz @BW values (e.g. 2400 Hz vs rounded S-frame 2 kHz),
                // but update when S-frame reports a materially different kHz step.
                if (state_.bandwidth_hz <= 0 ||
                    std::abs(state_.bandwidth_hz - sig_bw_hz) >= 1000) {
                    state_.bandwidth_hz = sig_bw_hz;
                    state_.bandwidth = sig_bw_hz;
                }
            }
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
        case protocol::WireEvent::Type::ScanPoint: {
            saw_scan_point = true;
            ++state_.scan_round_points;
            state_.scan_last_freq_khz = ev.freq_khz;
            state_.scan_last_level = ev.level;
            protocol::ScanPoint current {ev.freq_khz, ev.level};
            constexpr size_t kMaxScanPoints = 16384;
            // Keep scan_points sorted by freq_khz so single/repeat Max Hold merges
            // cleanly without zigzag lines or duplicate frequencies.
            auto it = std::lower_bound(
                state_.scan_points.begin(), state_.scan_points.end(), ev.freq_khz,
                [](const protocol::ScanPoint& pt, uint32_t f) { return pt.freq_khz < f; });
            if (it != state_.scan_points.end() && it->freq_khz == ev.freq_khz) {
                if (state_.scan_max_hold) {
                    if (ev.level > it->level) {
                        it->level = ev.level;
                    }
                } else {
                    it->level = ev.level;
                }
                current = *it;
            } else if (state_.scan_points.size() < kMaxScanPoints) {
                state_.scan_points.insert(it, current);
            }
            if (!state_.has_scan_peak || current.level > state_.scan_peak.level) {
                state_.scan_peak = current;
                state_.has_scan_peak = true;
            }
            break;
        }
        case protocol::WireEvent::Type::SeekDone:
            state_.scan_seek_done = true;
            state_.seeking = false;
            break;
        case protocol::WireEvent::Type::ExtCapability:
            handleExtCapabilityLocked(ev);
            break;
        case protocol::WireEvent::Type::ExtInfo: {
            bool has_band = false;
            bool has_mode = false;
            bool has_bw = false;
            bool has_sig = false;
            bool has_draft = false;
            bool has_stage = false;
            for (const auto& entry : ev.fields) {
                if (entry.first == "band") has_band = true;
                else if (entry.first == "mode") has_mode = true;
                else if (entry.first == "bw") has_bw = true;
                else if (entry.first == "sig") has_sig = true;
                else if (entry.first == "draft") has_draft = true;
                else if (entry.first == "stage") has_stage = true;
            }
            state_.has_info = true;
            if (has_band) {
                state_.band = ev.band;
            }
            if (has_mode) {
                state_.demod = ev.demod;
            }
            if (has_band || has_mode) {
                const bool fm_family = (state_.band == protocol::Band::FM ||
                                        state_.band == protocol::Band::OIRT ||
                                        state_.band == protocol::Band::AIR);
                state_.mode = (fm_family || state_.demod == protocol::Demod::WFM)
                                  ? protocol::TunerMode::FM
                                  : protocol::TunerMode::AM;
            }
            if (ev.freq_hz > 0) {
                state_.freq_hz = ev.freq_hz;
                state_.freq_khz = ev.freq_hz / 1000U;
            }
            if (has_bw && ev.bw_hz >= 0) {
                state_.bandwidth = ev.bw_hz;
                state_.bandwidth_hz = ev.bw_hz;
                state_.bw_khz = ev.bw_hz > 0 ? (ev.bw_hz + 500) / 1000 : 0;
            }
            if (has_sig) {
                state_.raw_mode = ev.raw_mode;
            }
            if (ev.signal_format != protocol::SignalFormat::Unknown) {
                state_.sig_format = ev.signal_format;
            }
            if (has_sig && ev.raw_mode == protocol::RawMode::Off) {
                state_.iq_mode = "off";
                state_.disc_profile = protocol::DiscProfile::Off;
                state_.sig_tap.clear();
                state_.sig_fs_hz = 0;
                state_.sig_center_hz = 0;
                state_.sig_bw_hz = 0;
                state_.iq_offset_hz = 0;
                state_.iq_bw_khz = 0;
                state_.iq_draft = false;
            } else if (has_sig && ev.raw_mode == protocol::RawMode::DISC) {
                state_.iq_mode = "off";
                state_.sig_tap.clear();
                if (ev.disc_profile != protocol::DiscProfile::Off) {
                    state_.disc_profile = ev.disc_profile;
                }
                // @INFO bw= is the receiver demod bandwidth; only seed sig_bw_hz
                // when no @SIG echo has populated it yet.
                if (has_bw && ev.bw_hz > 0 && state_.sig_bw_hz <= 0) {
                    state_.sig_bw_hz = ev.bw_hz;
                }
            } else if (has_sig && ev.raw_mode == protocol::RawMode::IQ) {
                state_.disc_profile = protocol::DiscProfile::Off;
                if (state_.iq_mode.empty() || state_.iq_mode == "off") {
                    state_.iq_mode =
                        (ev.signal_format == protocol::SignalFormat::RealIf) ? "if" : "iq";
                }
                // @INFO 显式携带 tap= 时更新，未携带时保留已由 @SIG 解析的 sig_tap（不清空、不污染）
                if (!ev.sig_tap.empty()) {
                    state_.sig_tap = ev.sig_tap;
                } else if (ev.signal_format == protocol::SignalFormat::RealIf) {
                    state_.sig_tap.clear();
                }
                // Keep @SIG,iq,mem sig_bw_hz (e.g. 40000) intact when @INFO reports
                // a narrow receiver demod bandwidth such as bw=6000.
                if (has_bw && ev.bw_hz > 0 && state_.sig_bw_hz <= 0) {
                    state_.sig_bw_hz = ev.bw_hz;
                    state_.iq_bw_khz = (ev.bw_hz + 500) / 1000;
                }
            }
            for (const auto& entry : ev.fields) {
                if (entry.first == "center") {
                    const int c = parseIntSafe(entry.second, state_.sig_center_hz);
                    state_.sig_center_hz = c;
                    state_.iq_offset_hz = c;
                } else if (entry.first == "sig_bw") {
                    const int sb = parseIntSafe(entry.second, 0);
                    if (sb > 0) {
                        state_.sig_bw_hz = sb;
                        state_.iq_bw_khz = (sb + 500) / 1000;
                    }
                }
            }
            if (has_draft) {
                state_.sig_draft = ev.flag2;
                state_.iq_draft = ev.flag2;
            }
            if (has_stage && ev.value > 0) {
                state_.info_stage = ev.value;
            }
            if (ev.has_snr) {
                state_.snr_db = ev.snr_db;
                state_.has_snr = true;
            }
            break;
        }
        case protocol::WireEvent::Type::ExtDiag:
            state_.last_diag = ev.text;
            state_.diag_fields = ev.fields;
            break;
        case protocol::WireEvent::Type::ExtMode: {
            if (ev.demod != state_.demod) {
                state_.bandwidth = 0;
                state_.bandwidth_hz = 0;
                state_.bw_khz = 0;
            }
            state_.raw_mode = protocol::RawMode::Off;
            state_.sig_format = protocol::SignalFormat::RealAf;
            state_.sig_tap.clear();
            state_.iq_mode = "off";
            state_.disc_profile = protocol::DiscProfile::Off;
            state_.iq_offset_hz = 0;
            state_.iq_bw_khz = 0;
            state_.sig_fs_hz = 0;
            state_.sig_center_hz = 0;
            state_.sig_bw_hz = 0;
            state_.sig_draft = false;
            state_.iq_draft = false;
            state_.demod = ev.demod;
            const bool fm_family = (state_.band == protocol::Band::FM ||
                                    state_.band == protocol::Band::OIRT ||
                                    state_.band == protocol::Band::AIR);
            state_.mode = (fm_family || ev.demod == protocol::Demod::WFM)
                              ? protocol::TunerMode::FM
                              : protocol::TunerMode::AM;
            break;
        }
        case protocol::WireEvent::Type::ExtBand:
            if (ev.band != state_.band) {
                if (!state_.scan_active && !state_.scan_points.empty()) {
                    state_.scan_points.clear();
                    state_.has_scan_peak = false;
                    state_.scan_peak = protocol::ScanPoint {};
                    scan_ctx_from_khz_ = 0;
                    scan_ctx_to_khz_ = 0;
                    scan_ctx_step_khz_ = 0;
                }
                // Clear AIR 8.33 kHz fine step when moving back to a non-AIR band.
                if (ev.band != protocol::Band::AIR &&
                    (state_.step_hz == 8330U || state_.step_hz == 8333U)) {
                    state_.step_hz = 0U;
                    state_.step_khz =
                        std::max<uint32_t>(1U, defaultStepHzForBand(ev.band) / 1000U);
                }
            }
            state_.band = ev.band;
            state_.mode = (ev.band == protocol::Band::FM ||
                           ev.band == protocol::Band::OIRT ||
                           ev.band == protocol::Band::AIR)
                              ? protocol::TunerMode::FM
                              : protocol::TunerMode::AM;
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
        case protocol::WireEvent::Type::ExtBandwidth:
            state_.bandwidth = ev.value;
            state_.bandwidth_hz = ev.value;
            break;
        case protocol::WireEvent::Type::ExtOpt: {
            if (!ev.flag || !ev.flag2) {
                break;
            }
            if (ev.text == "step") {
                if (ev.value >= 0 && !ev.text2.empty() &&
                    std::all_of(ev.text2.begin(), ev.text2.end(),
                                [](unsigned char c) { return std::isdigit(c); })) {
                    state_.step_hz = static_cast<uint32_t>(ev.value);
                    if (ev.value > 0) {
                        state_.step_khz = std::max(1, ev.value / 1000);
                    }
                }
            } else if (ev.text == "mute_tune") {
                if (ev.text2 == "0" || ev.text2 == "1") {
                    state_.no_mute_tuning = (ev.value != 0);
                }
            } else if (ev.text == "ssb_agc") {
                if (ev.text2 == "slow" || ev.text2 == "fast" ||
                    ev.text2 == "0" || ev.text2 == "1") {
                    state_.ssb_agc_fast = (ev.value != 0);
                    state_.ssb_agc = ev.value != 0 ? 1 : 0;
                }
            } else if (ev.text == "sam_side") {
                if (ev.text2 == "both" || ev.text2 == "usb" || ev.text2 == "lsb" ||
                    ev.text2 == "0" || ev.text2 == "1" || ev.text2 == "2") {
                    state_.sam_side = ev.value;
                }
            } else if (ev.text == "polar") {
                if (ev.text2 == "0" || ev.text2 == "1" || ev.text2 == "2" ||
                    ev.text2 == "mono") {
                    state_.polar_mode = ev.value;
                }
            } else if (ev.text == "fmsi") {
                if (ev.text2 == "0" || ev.text2 == "1") {
                    state_.fmsi_enabled = (ev.value != 0);
                }
            }
            break;
        }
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
        case protocol::WireEvent::Type::ExtSig:
            state_.raw_mode = ev.raw_mode;
            if (ev.signal_format != protocol::SignalFormat::Unknown) {
                state_.sig_format = ev.signal_format;
            }
            if (ev.sample_rate_hz > 0) state_.sig_fs_hz = ev.sample_rate_hz;
            state_.sig_center_hz = ev.center_hz;
            state_.sig_bw_hz = ev.bw_hz;
            state_.sig_draft = ev.flag2;
            if (ev.raw_mode == protocol::RawMode::Off) {
                state_.iq_mode = "off";
                state_.disc_profile = protocol::DiscProfile::Off;
                state_.sig_tap.clear();
                state_.iq_offset_hz = 0;
                state_.iq_draft = false;
            } else if (ev.raw_mode == protocol::RawMode::DISC) {
                state_.sig_tap.clear();
                if (ev.disc_profile != protocol::DiscProfile::Off) {
                    state_.disc_profile = ev.disc_profile;
                }
            } else if (ev.raw_mode == protocol::RawMode::IQ) {
                state_.iq_mode = ev.text2.empty() ? ev.text : ev.text2;
                state_.iq_offset_hz = ev.offset_hz;
                state_.iq_draft = ev.flag2;
                // 保存显式回显的 tap=；若为 @SIG,iq,mem 且未携带 tap=，兜底推断为 i2s_mem
                if (!ev.sig_tap.empty()) {
                    state_.sig_tap = ev.sig_tap;
                } else {
                    std::string mode_lower = state_.iq_mode;
                    for (char& ch : mode_lower) {
                        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                    }
                    if (mode_lower == "mem" &&
                        state_.sig_format == protocol::SignalFormat::ComplexIq) {
                        state_.sig_tap = "i2s_mem";
                    } else {
                        state_.sig_tap.clear();
                    }
                }
                if (ev.bw_khz > 0) {
                    state_.iq_bw_khz = ev.bw_khz;
                }
            }
            break;
        case protocol::WireEvent::Type::ExtIqMeta: {
            dsp::DspRingIqMeta meta;
            meta.seq = ev.iq_seq;
            meta.tap = ev.iq_tap;
            meta.mode = ev.iq_mode;
            meta.stream = ev.iq_stream;
            meta.block = ev.iq_block;
            meta.blocks = ev.iq_blocks;
            meta.t_ms = ev.iq_t_ms;
            meta.pairs = ev.iq_pairs;
            meta.fs_hz = ev.iq_fs_hz;
            meta.center_hz = ev.iq_center_hz;
            meta.inverted = ev.iq_inverted;
            iq_assembler_.onMeta(meta, nowMillis());
            break;
        }
        case protocol::WireEvent::Type::ExtIqData:
            iq_assembler_.onData(ev.iq_seq, ev.iq_chunk, ev.iq_hex, nowMillis());
            break;
        case protocol::WireEvent::Type::ExtIqEnd:
            iq_assembler_.onEnd(ev.iq_seq, nowMillis());
            break;
        case protocol::WireEvent::Type::ExtIqStreamEnd: {
            dsp::DspRingIqStreamSummary summary;
            summary.valid = true;
            summary.ok = ev.iq_ok;
            summary.failed = ev.iq_failed;
            summary.elapsed_ms = ev.iq_elapsed_ms;
            summary.avg_block_ms = ev.iq_avg_block_ms;
            summary.blocks = ev.iq_blocks;
            iq_assembler_.onStreamEnd(summary, nowMillis());
            break;
        }
        case protocol::WireEvent::Type::ExtError:
            if (iq_assembler_.requestPending()) {
                iq_assembler_.onError(ev.error, ev.text, nowMillis());
            }
            state_.last_error_code = ev.error;
            state_.last_error_detail = ev.text;
            last_error_ = ev.text.empty() ? ev.error : (ev.error + "," + ev.text);
            state_.last_error = last_error_;
            if (ev.error == "unknown" &&
                state_.protocol_mode == protocol::ProtocolMode::Probing) {
                state_.protocol_mode = protocol::ProtocolMode::StandardXdr;
                state_.has_capabilities = false;
                cap_probe_sent_ms_ = 0;
                pushLogLocked(LogEntry::Kind::System,
                              "Standard XDR mode (@CAP rejected with @ERR,unknown)");
            } else {
                pushLogLocked(LogEntry::Kind::Error, "device @ERR: " + last_error_);
            }
            break;
        case protocol::WireEvent::Type::Raw:
        case protocol::WireEvent::Type::None:
        default:
            break;
        }
    }
    // Single batched U<f>=<l>,... line completes non-repeat scans automatically.
    if (saw_scan_point && state_.scan_active && !state_.scan_repeat) {
        state_.scan_active = false;
    }
}

void RadioController::readLoop(std::shared_ptr<io::Transport> transport)
{
    std::vector<uint8_t> buffer(512);
    const uint64_t connect_ms = steadyMillis();
    const bool is_serial = dynamic_cast<io::SerialTransport*>(transport.get()) != nullptr;
    bool serial_initial_hs_sent = !is_serial;
    int serial_hs_retries = 0;
    auto sendHandshakeOnLocal = [&]() {
        if (!running_.load() || stop_requested_.load() || !transport || !transport->isOpen()) {
            return;
        }
        if (currentTransport() != transport) {
            return;
        }
        const std::string hs = "x\n";
        const int written =
            transport->write(reinterpret_cast<const uint8_t*>(hs.data()), hs.size());
        if (written == static_cast<int>(hs.size())) {
            pushLog(LogEntry::Kind::Tx, "x");
        }
    };
    while (running_.load()) {
        if (!transport || !transport->isOpen()) {
            break;
        }
        if (!serial_initial_hs_sent && (steadyMillis() - connect_ms >= 150U)) {
            serial_initial_hs_sent = true;
            sendHandshakeOnLocal();
        }
        int n = transport->read(buffer.data(), buffer.size(), 50);
        if (n < 0) {
            bool notify_needed = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = transport->lastError();
                state_.last_error = last_error_;
                state_.connected = false;
                state_.session_ready = false;
                state_.conn_phase = ConnectionPhase::Disconnected;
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
            bool timeout_notify = false;
            bool retry_hs = false;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                checkCapProbeTimeoutLocked(steadyMillis(), &timeout_notify);
                if (is_serial && serial_initial_hs_sent && !state_.session_ready &&
                    serial_hs_retries < 2) {
                    const uint64_t elapsed = steadyMillis() - connect_ms;
                    const uint64_t next_at =
                        150U + static_cast<uint64_t>(serial_hs_retries + 1) * 550U;
                    if (elapsed >= next_at) {
                        ++serial_hs_retries;
                        retry_hs = true;
                    }
                }
            }
            if (retry_hs) {
                sendHandshakeOnLocal();
            }
            if (timeout_notify) {
                notify();
            }
            continue;
        }
        last_rx_steady_ms_.store(steadyMillis());
        bool notify_log_rx = true;
        bool got_line = false;
        bool request_caps = false;
        bool request_info = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            state_.stream_stalled = false;
            rx_buffer_.append(reinterpret_cast<const char*>(buffer.data()),
                              static_cast<size_t>(n));
            size_t newline = 0;
            while ((newline = rx_buffer_.find('\n')) != std::string::npos) {
                std::string line = rx_buffer_.substr(0, newline);
                rx_buffer_.erase(0, newline + 1);
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                if (line.empty()) {
                    continue; // Tolerate double-newline \n\n on S frames (e.g. PE5PVB v3.0.0).
                }
                handleLineLocked(line, &notify_log_rx);
                got_line = true;
                if (state_.session_ready && !capabilities_requested_) {
                    capabilities_requested_ = true;
                    cap_probe_sent_ms_ = steadyMillis();
                    request_caps = true;
                }
                if (state_.protocol_mode == protocol::ProtocolMode::Extended &&
                    state_.has_capabilities && !info_requested_) {
                    info_requested_ = true;
                    request_info = true;
                }
            }
            checkCapProbeTimeoutLocked(steadyMillis(), &got_line);
            if (rx_buffer_.size() > rxBufferLimitFor(rx_buffer_)) {
                rx_buffer_.clear();
            }
        }
        if (request_caps) {
            (void)sendCommand(protocol::commandExtCap());
        }
        if (request_info) {
            (void)sendCommand(protocol::commandExtInfo());
        }
        if (got_line) {
            notify();
        }
    }
    running_.store(false);
}

void RadioController::tcpSessionLoop(TcpConnectOptions options,
                                     std::shared_ptr<io::TcpTransport> tcp)
{
    if (!tcp) {
        running_.store(false);
        return;
    }

    int backoff_ms = options.initial_reconnect_ms;
    int attempt = 0;
    std::vector<uint8_t> buffer(512);

    while (running_.load() && !stop_requested_.load()) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            state_.connected = false;
            state_.session_ready = false;
            state_.conn_phase =
                attempt == 0 ? ConnectionPhase::Connecting : ConnectionPhase::Reconnecting;
            state_.stream_stalled = false;
            state_.reconnect_attempt = attempt;
            state_.reconnect_in_ms = 0;
            state_.auth_role = options.guest_only ? AuthRole::Guest : AuthRole::Owner;
            state_.scan_active = false;
            resetCapabilitiesLocked();
            capabilities_requested_ = false;
            info_requested_ = false;
            cap_probe_sent_ms_ = 0;
            rx_buffer_.clear();
        }
        notify();

        if (!tcp->openTcp(options.host, options.port, options.connect_timeout_ms,
                          &stop_requested_)) {
            if (stop_requested_.load() || !running_.load()) {
                break;
            }
            const std::string err = tcp->lastError();
            {
                std::lock_guard<std::mutex> lock(mutex_);
                last_error_ = err;
                state_.last_error = err;
                pushLogLocked(LogEntry::Kind::Error, "TCP connect failed: " + err);
            }
            notify();
        } else {
            const int tcp_rtt = tcp->connectRttMs();
            connected_.store(true);
            last_rx_steady_ms_.store(steadyMillis());
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_.connected = true;
                state_.conn_phase = ConnectionPhase::Authenticating;
                state_.rtt_ms = tcp_rtt;
                state_.stream_stalled = false;
                state_.online_auth = 0;
                state_.online_guest = 0;
                last_error_.clear();
                state_.last_error.clear();
                rds_decoder_.reset();
                state_.rds = RdsState {};
                pushLogLocked(LogEntry::Kind::System,
                              "TCP connected to " + options.host + ":" +
                                  std::to_string(options.port) +
                                  (tcp_rtt >= 0 ? (" (RTT " + std::to_string(tcp_rtt) + " ms)")
                                                : ""));
            }
            notify();

            enum class TcpStage { WaitSalt, WaitAuth, Active };
            TcpStage stage = TcpStage::WaitSalt;
            uint64_t stage_start_ms = steadyMillis();
            uint64_t handshake_sent_ms = 0;
            bool auth_failed_fatal = false;
            bool session_had_ready = false;

            while (running_.load() && !stop_requested_.load() && tcp->isOpen()) {
                const int n = tcp->read(buffer.data(), buffer.size(), 50);
                if (n < 0) {
                    if (!stop_requested_.load() && running_.load()) {
                        const std::string err = tcp->lastError();
                        std::lock_guard<std::mutex> lock(mutex_);
                        if (state_.conn_phase != ConnectionPhase::AuthFailed) {
                            last_error_ = err;
                            state_.last_error = err;
                            pushLogLocked(LogEntry::Kind::Error, "TCP read closed: " + err);
                        }
                    }
                    break;
                }

                const uint64_t now = steadyMillis();
                if (n == 0) {
                    bool cap_timeout_notify = false;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        checkCapProbeTimeoutLocked(now, &cap_timeout_notify);
                    }
                    if (cap_timeout_notify) {
                        notify();
                    }
                    const uint64_t timeout_u64 = static_cast<uint64_t>(options.connect_timeout_ms);
                    if (stage == TcpStage::WaitSalt && now - stage_start_ms > timeout_u64) {
                        std::lock_guard<std::mutex> lock(mutex_);
                        last_error_ = "XDR TCP salt challenge timed out";
                        state_.last_error = last_error_;
                        pushLogLocked(LogEntry::Kind::Error, last_error_);
                        break;
                    }
                    if (stage == TcpStage::WaitAuth && now - stage_start_ms > timeout_u64) {
                        std::lock_guard<std::mutex> lock(mutex_);
                        last_error_ = "XDR TCP auth response timed out";
                        state_.last_error = last_error_;
                        pushLogLocked(LogEntry::Kind::Error, last_error_);
                        break;
                    }
                    if (stage == TcpStage::Active && !session_had_ready &&
                        now - stage_start_ms > timeout_u64) {
                        std::lock_guard<std::mutex> lock(mutex_);
                        last_error_ = "XDR TCP handshake timed out";
                        state_.last_error = last_error_;
                        pushLogLocked(LogEntry::Kind::Error, last_error_);
                        break;
                    }
                    if (stage == TcpStage::Active && session_had_ready) {
                        // Exempt idle xdrd guest sessions (online_auth == 0) from 6s stall reconnect loop.
                        const bool idle_guest = [&]() {
                            std::lock_guard<std::mutex> lock(mutex_);
                            return state_.auth_role == AuthRole::Guest && state_.online_auth == 0;
                        }();
                        if (!idle_guest) {
                            const uint64_t last_rx = last_rx_steady_ms_.load();
                            if (last_rx > 0 &&
                                now - last_rx > static_cast<uint64_t>(options.stall_timeout_ms)) {
                                {
                                    std::lock_guard<std::mutex> lock(mutex_);
                                    state_.stream_stalled = true;
                                    last_error_ = "XDR TCP stream stalled (no data received)";
                                    state_.last_error = last_error_;
                                    pushLogLocked(LogEntry::Kind::Error, last_error_);
                                }
                                notify();
                                break;
                            }
                        }
                    }
                    continue;
                }

                last_rx_steady_ms_.store(now);
                std::string auth_response_to_send;
                bool send_startup_x = false;
                bool request_caps = false;
                bool request_info = false;
                bool got_event = false;

                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    state_.stream_stalled = false;
                    rx_buffer_.append(reinterpret_cast<const char*>(buffer.data()),
                                      static_cast<size_t>(n));
                    size_t newline = 0;
                    while ((newline = rx_buffer_.find('\n')) != std::string::npos) {
                        std::string line = rx_buffer_.substr(0, newline);
                        rx_buffer_.erase(0, newline + 1);
                        if (!line.empty() && line.back() == '\r') {
                            line.pop_back();
                        }
                        if (line.empty()) {
                            continue;
                        }

                        if (stage == TcpStage::WaitSalt) {
                            if (line == "a0") {
                                bool log_rx = true;
                                handleLineLocked(line, &log_rx);
                                auth_failed_fatal = true;
                                got_event = true;
                                break;
                            }
                            if (isValidSaltLine(line)) {
                                if (options.guest_only) {
                                    auth_response_to_send = std::string(40, '0');
                                    pushLogLocked(LogEntry::Kind::System,
                                                  "TCP auth challenge received (guest mode)");
                                } else {
                                    auth_response_to_send =
                                        protocol::xdrTcpAuthHash(line, options.password);
                                    pushLogLocked(LogEntry::Kind::System,
                                                  "TCP auth challenge received (SHA-1 redacted)");
                                }
                                stage = TcpStage::WaitAuth;
                                stage_start_ms = now;
                                got_event = true;
                                break;
                            }
                            // Non-salt server line: fall through to protocol parser.
                        }

                        bool notify_log_rx = true;
                        handleLineLocked(line, &notify_log_rx);
                        got_event = true;

                        if (state_.conn_phase == ConnectionPhase::AuthFailed) {
                            auth_failed_fatal = true;
                            break;
                        }

                        if (stage == TcpStage::WaitAuth) {
                            // Server sent 'a1', 'o<auth>,<guest>', or initial tuner state.
                            stage = TcpStage::Active;
                            stage_start_ms = now;
                            if (state_.auth_role == AuthRole::Guest) {
                                // xdrd does not forward 'x' to the tuner for guest clients;
                                // the guest session is ready immediately upon receiving a1/state.
                                state_.session_ready = true;
                                state_.conn_phase = ConnectionPhase::Ready;
                                state_.protocol_mode = protocol::ProtocolMode::StandardXdr;
                                session_had_ready = true;
                            } else if (!state_.session_ready) {
                                state_.conn_phase = ConnectionPhase::Handshaking;
                                send_startup_x = true;
                            }
                        }

                        if (state_.session_ready) {
                            session_had_ready = true;
                            if (handshake_sent_ms > 0) {
                                const int hs_rtt = static_cast<int>(now - handshake_sent_ms);
                                if (hs_rtt >= 0 && (state_.rtt_ms < 0 || hs_rtt < 5000)) {
                                    state_.rtt_ms = hs_rtt;
                                }
                                handshake_sent_ms = 0;
                            }
                            if (!capabilities_requested_ &&
                                state_.auth_role != AuthRole::Guest) {
                                capabilities_requested_ = true;
                                cap_probe_sent_ms_ = now;
                                request_caps = true;
                            }
                            if (state_.protocol_mode == protocol::ProtocolMode::Extended &&
                                state_.has_capabilities && !info_requested_ &&
                                state_.auth_role != AuthRole::Guest) {
                                info_requested_ = true;
                                request_info = true;
                            }
                        }
                    }
                    checkCapProbeTimeoutLocked(now, &got_event);
                    if (rx_buffer_.size() > rxBufferLimitFor(rx_buffer_)) {
                        rx_buffer_.clear();
                    }
                }

                if (!auth_response_to_send.empty()) {
                    // Never log SHA-1 auth response or password.
                    if (!sendRawLineUnchecked(auth_response_to_send, false)) {
                        break;
                    }
                }
                if (send_startup_x) {
                    handshake_sent_ms = steadyMillis();
                    if (!sendRawLineUnchecked("x", true)) {
                        break;
                    }
                }
                if (request_caps) {
                    (void)sendCommand(protocol::commandExtCap());
                }
                if (request_info) {
                    (void)sendCommand(protocol::commandExtInfo());
                }
                if (got_event) {
                    notify();
                }
                if (auth_failed_fatal) {
                    break;
                }
            }

            connected_.store(false);
            tcp->close();

            if (auth_failed_fatal) {
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    state_.connected = false;
                    state_.session_ready = false;
                    state_.conn_phase = ConnectionPhase::AuthFailed;
                    state_.reconnect_in_ms = 0;
                }
                notify();
                break;
            }

            if (session_had_ready) {
                backoff_ms = options.initial_reconnect_ms;
                attempt = 0;
            }
        }

        if (stop_requested_.load() || !running_.load() || !options.auto_reconnect) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_.connected = false;
                state_.session_ready = false;
                if (state_.conn_phase != ConnectionPhase::AuthFailed) {
                    state_.conn_phase = ConnectionPhase::Disconnected;
                }
                state_.reconnect_in_ms = 0;
            }
            notify();
            break;
        }

        ++attempt;
        const int wait_ms = backoff_ms;
        backoff_ms = std::min(backoff_ms * 2, options.max_reconnect_ms);
        const uint64_t wake_at = steadyMillis() + static_cast<uint64_t>(wait_ms);
        {
            std::lock_guard<std::mutex> lock(mutex_);
            state_.connected = false;
            state_.session_ready = false;
            state_.conn_phase = ConnectionPhase::Reconnecting;
            state_.reconnect_attempt = attempt;
            state_.reconnect_in_ms = wait_ms;
            pushLogLocked(LogEntry::Kind::System,
                          "reconnecting in " + std::to_string(wait_ms) + " ms (attempt " +
                              std::to_string(attempt) + ")");
        }
        notify();

        while (running_.load() && !stop_requested_.load()) {
            if (reconnect_now_.exchange(false)) {
                break;
            }
            const uint64_t now = steadyMillis();
            if (now >= wake_at) {
                break;
            }
            const int rem = static_cast<int>(wake_at - now);
            {
                std::lock_guard<std::mutex> lock(mutex_);
                state_.reconnect_in_ms = rem;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(std::min(rem, 40)));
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
        if (!connected_.load() || !state_.session_ready || state_.auth_role == AuthRole::Guest) {
            return false;
        }
        const bool same_context = scan_ctx_from_khz_ == from_khz &&
                                  scan_ctx_to_khz_ == to_khz &&
                                  scan_ctx_step_khz_ == step_khz &&
                                  scan_ctx_band_ == state_.band;
        scan_ctx_band_ = state_.band;
        scan_ctx_from_khz_ = from_khz;
        scan_ctx_to_khz_ = to_khz;
        scan_ctx_step_khz_ = step_khz;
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
        if (!state_.scan_max_hold || !same_context) {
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
    }
    notify();

    auto rollbackScan = [&]() -> bool {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            state_.scan_active = false;
        }
        notify();
        return false;
    };

    if (!sendCommand(protocol::commandScanFrom(from_khz))) {
        return rollbackScan();
    }
    if (!sendCommand(protocol::commandScanTo(to_khz))) {
        return rollbackScan();
    }
    if (!sendCommand(protocol::commandScanStep(step_khz))) {
        return rollbackScan();
    }
    if (bandwidth_hz >= 0) {
        if (!sendCommand(protocol::commandScanBandwidth(bandwidth_hz))) {
            return rollbackScan();
        }
    }
    if (!sendCommand(protocol::commandScanStart(repeat))) {
        return rollbackScan();
    }
    return true;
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

void RadioController::clearScanData()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        clearScanStateLocked();
    }
    notify();
}

bool RadioController::tuneToScanFrequency(uint32_t freq_khz)
{
    return tune(freq_khz);
}

bool RadioController::setExtMode(protocol::Demod demod)
{
    return sendExtCommand(protocol::commandExtMode(demod));
}

bool RadioController::setExtBand(protocol::Band band)
{
    bool need_sig_off = false;
    bool need_reset_step = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const bool is_ext = (state_.protocol_mode == protocol::ProtocolMode::Extended);
        need_sig_off = is_ext && (state_.raw_mode != protocol::RawMode::Off);
        need_reset_step = is_ext && band != protocol::Band::AIR &&
                          (state_.band == protocol::Band::AIR ||
                           state_.step_hz == 8330U || state_.step_hz == 8333U);
    }
    if (need_sig_off) {
        (void)sendExtCommand(protocol::commandExtSigOff());
    }
    const bool ok = sendExtCommand(protocol::commandExtBand(band));
    if (ok && need_reset_step) {
        (void)setExtStep(0U);
    }
    return ok;
}

bool RadioController::setExtTuneHz(uint32_t freq_hz)
{
    bool need_sig_off = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        need_sig_off = (state_.protocol_mode == protocol::ProtocolMode::Extended &&
                        state_.raw_mode != protocol::RawMode::Off);
    }
    if (need_sig_off) {
        (void)sendExtCommand(protocol::commandExtSigOff());
    }
    return sendExtCommand(protocol::commandExtTuneHz(freq_hz));
}

bool RadioController::hasCapabilities() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.has_capabilities;
}

bool RadioController::isExtendedMode() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.protocol_mode == protocol::ProtocolMode::Extended;
}

bool RadioController::isStandardXdrMode() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.protocol_mode == protocol::ProtocolMode::StandardXdr;
}

protocol::ProtocolMode RadioController::protocolMode() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return state_.protocol_mode;
}

bool RadioController::tuneSmartHz(uint32_t freq_hz)
{
    if (isExtendedMode()) {
        return setExtTuneHz(freq_hz);
    }
    const uint32_t khz = (freq_hz + 500U) / 1000U;
    return tune(khz);
}

bool RadioController::tuneSmartKhz(uint32_t freq_khz)
{
    if (isExtendedMode()) {
        return setExtTuneHz(freq_khz * 1000U);
    }
    return tune(freq_khz);
}

bool RadioController::setBandSmart(protocol::Band band)
{
    if (isExtendedMode()) {
        return setExtBand(band);
    }
    const bool is_fm_family = band == protocol::Band::FM || band == protocol::Band::OIRT ||
                              band == protocol::Band::AIR;
    return setMode(is_fm_family ? protocol::TunerMode::FM : protocol::TunerMode::AM);
}

bool RadioController::setDemodSmart(protocol::Demod demod)
{
    if (isExtendedMode()) {
        return setExtMode(demod);
    }
    const bool is_fm_family = demod == protocol::Demod::WFM || demod == protocol::Demod::NFM;
    return setMode(is_fm_family ? protocol::TunerMode::FM : protocol::TunerMode::AM);
}

bool RadioController::setBandwidthSmart(int hz)
{
    if (hz < 0) {
        return false;
    }
    if (isExtendedMode()) {
        return setExtBandwidth(static_cast<uint32_t>(hz));
    }
    return setBandwidth(hz);
}

bool RadioController::setSsbAgcSmart(bool fast)
{
    if (isExtendedMode()) {
        return setExtSsbAgc(fast);
    }
    return false;
}

bool RadioController::setExtBandwidth(uint32_t hz)
{
    return sendExtCommand(protocol::commandExtBandwidth(hz));
}

bool RadioController::setExtStep(uint32_t hz)
{
    if (!isSupportedExtStepHz(hz)) {
        return false;
    }
    return sendExtCommand(protocol::commandExtOpt("step", std::to_string(hz)));
}

bool RadioController::setExtMuteTune(bool no_mute)
{
    return sendExtCommand(protocol::commandExtOpt("mute_tune", no_mute ? "1" : "0"));
}

bool RadioController::setExtSsbAgc(bool fast)
{
    return sendExtCommand(protocol::commandExtOpt("ssb_agc", fast ? "fast" : "slow"));
}

bool RadioController::setExtSamSide(int side)
{
    const char* value = side == 1 ? "usb" : (side == 2 ? "lsb" : "both");
    return sendExtCommand(protocol::commandExtOpt("sam_side", value));
}

bool RadioController::setExtPolar(int mode)
{
    const char* value = mode == 1 ? "1" : (mode == 2 ? "mono" : "0");
    return sendExtCommand(protocol::commandExtOpt("polar", value));
}

bool RadioController::setExtFmsi(std::optional<bool> enabled)
{
    if (!enabled.has_value()) {
        return sendExtCommand(protocol::commandExtOpt("fmsi"));
    }
    return sendExtCommand(protocol::commandExtOpt("fmsi", *enabled ? "1" : "0"));
}

bool RadioController::setExtDecoder(const std::string& mode, int rtty_mode, bool reverse,
                                    int pitch_hz)
{
    return sendExtCommand(protocol::commandExtDecoder(mode, rtty_mode, reverse, pitch_hz));
}

bool RadioController::enterSigOff()
{
    return sendExtCommand(protocol::commandExtSigOff());
}

bool RadioController::enterSigDisc(protocol::DiscProfile profile)
{
    return sendExtCommand(protocol::commandExtSigDisc(profile));
}

bool RadioController::enterSigIf(std::optional<int> bw_khz)
{
    return sendExtCommand(protocol::commandExtSigIf(bw_khz));
}

bool RadioController::enterSigIq(const std::string& submode, std::optional<int> bw_khz)
{
    return sendExtCommand(protocol::commandExtSigIq(submode, bw_khz));
}

bool RadioController::requestExtIqRead(std::optional<int> pairs)
{
    const std::string cmd = protocol::commandExtIqRead(pairs);
    if (cmd.empty()) {
        return false;
    }
    const int req_pairs = pairs.value_or(dsp::kDspRingIqDefaultPairs);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        iq_assembler_.beginRequest(false, req_pairs, 0, nowMillis());
    }
    if (!sendExtCommand(cmd)) {
        std::lock_guard<std::mutex> lock(mutex_);
        iq_assembler_.cancelRequest();
        return false;
    }
    return true;
}

bool RadioController::requestExtIqStream(std::optional<int> blocks)
{
    const std::string cmd = protocol::commandExtIqStream(blocks);
    if (cmd.empty()) {
        return false;
    }
    const int req_blocks = blocks.value_or(dsp::kDspRingIqDefaultStreamBlocks);
    {
        std::lock_guard<std::mutex> lock(mutex_);
        iq_assembler_.beginRequest(true, dsp::kDspRingIqDefaultPairs, req_blocks, nowMillis());
    }
    if (!sendExtCommand(cmd)) {
        std::lock_guard<std::mutex> lock(mutex_);
        iq_assembler_.cancelRequest();
        return false;
    }
    return true;
}

bool RadioController::requestExtIqStop()
{
    return sendExtCommand(protocol::commandExtIqStop());
}

std::vector<dsp::DspRingIqBlock> RadioController::takeDspRingIqBlocks()
{
    std::lock_guard<std::mutex> lock(mutex_);
    return iq_assembler_.takeBlocks();
}

dsp::DspRingIqStatus RadioController::dspRingIqStatus() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return iq_assembler_.status();
}

bool RadioController::requestCapabilities()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        cap_probe_sent_ms_ = steadyMillis();
    }
    return sendCommand(protocol::commandExtCap());
}

bool RadioController::requestInfo()
{
    return sendExtCommand(protocol::commandExtInfo());
}

bool RadioController::requestDiag()
{
    return sendExtCommand(protocol::commandExtDiag());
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
    // In Extended mode request @INFO; in Standard XDR mode refresh via 'x'.
    // Never send 'M?'/'T?' which cause legacy firmware using atoi("?")==0 to switch to FM.
    if (isExtendedMode()) {
        return sendExtCommand(protocol::commandExtInfo());
    }
    return sendCommand("x");
}

} // namespace tefdeck::engine
