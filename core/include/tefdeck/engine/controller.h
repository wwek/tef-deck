#pragma once

#include "tefdeck/dsp/dsp_ring_iq.h"
#include "tefdeck/io/transport.h"
#include "tefdeck/protocol/protocol.h"
#include "tefdeck/protocol/rds.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace tefdeck::io {
class TcpTransport;
}

namespace tefdeck::engine {

enum class TransportKind {
    None = 0,
    Serial,
    UsbQueue,
    XdrTcp,
};

enum class ConnectionPhase {
    Disconnected = 0,
    Connecting,
    Authenticating,
    Handshaking,
    Ready,
    Reconnecting,
    AuthFailed,
};

enum class AuthRole {
    Owner = 0,
    Guest,
};

const char* transportKindName(TransportKind kind);
const char* connectionPhaseName(ConnectionPhase phase);
const char* authRoleName(AuthRole role);

struct TcpConnectOptions {
    std::string host;
    uint16_t port = 7373;
    std::string password;
    bool guest_only = false;
    bool auto_reconnect = true;
    int connect_timeout_ms = 5000;
    int initial_reconnect_ms = 1000;
    int max_reconnect_ms = 30000;
    int stall_timeout_ms = 6000;
    std::string profile_id;
    std::string profile_name;
};

struct RdsState {
    int pi = -1;
    int pty = -1;
    int ecc = -1;
    bool tp = false;
    bool ta = false;
    bool ms = false;
    bool ps_ready = false;
    bool rt_ready = false;
    std::string ps;
    std::string rt;
    std::string pty_label;
    std::string ecc_entity;
    bool ct_valid = false;
    int ct_offset_min = 0;
    std::string ct_utc;
    std::string ct_local;
    bool rtplus_active = false;
    bool rtplus_running = false;
    std::string rtplus_title;
    std::string rtplus_artist;
    std::string rtplus_album;
    std::string rtplus_station;
    std::string rtplus_programme;
    std::vector<uint8_t> af;
    std::vector<std::string> history; // chronological PI/PS/RT/PTY/TP/TA/MS/AF/ECC/CT/RT+ changes
};

struct RadioState {
    bool connected = false;
    bool session_ready = false;
    TransportKind transport_kind = TransportKind::None;
    ConnectionPhase conn_phase = ConnectionPhase::Disconnected;
    AuthRole auth_role = AuthRole::Owner;
    std::string endpoint_label;
    std::string active_profile_id;
    int online_auth = 0;
    int online_guest = 0;
    int rtt_ms = -1;
    int last_rx_age_ms = -1;
    bool stream_stalled = false;
    bool auto_reconnect = false;
    int reconnect_attempt = 0;
    int reconnect_in_ms = 0;
    std::string last_error;
    std::string last_error_code;
    std::string last_error_detail;
    protocol::ProtocolMode protocol_mode = protocol::ProtocolMode::Probing;
    protocol::TunerMode mode = protocol::TunerMode::FM;
    protocol::Demod demod = protocol::Demod::WFM;
    protocol::Band band = protocol::Band::FM;
    protocol::RawMode raw_mode = protocol::RawMode::Off;
    protocol::DiscProfile disc_profile = protocol::DiscProfile::Off;
    uint32_t freq_khz = 87500;
    uint32_t freq_hz = 87500000;
    uint32_t step_khz = 1;
    uint32_t step_hz = 0;
    int fine_10hz = 0;

    // Applied settings echoed by the firmware.
    int volume = 75;
    int deemphasis = 0;
    int agc = 0;
    int bandwidth = 0;
    int bandwidth_hz = 0;
    int squelch = 0;
    int output_mode = 0;
    int antenna = 0;
    bool eq_enabled = false;
    bool ims_enabled = false;
    bool nr_enabled = false;
    int ssb_agc = 0;
    bool ssb_agc_fast = false;
    int narrow_pitch_hz = 700;
    int calibration_ppm = 0;
    int quality_interval_ms = 0;
    int alignment = -1;
    bool auto_squelch_enabled = false;
    bool dx_scan_enabled = false;
    int scan_sensitivity = 0;
    int scan_hold = 0;
    int filter_index = -1;

    // V3 extended/FMDX state (@ extension namespace).
    int am_filter = 0;
    int fm_custom_bw_khz = 0;
    bool no_mute_tuning = false;
    int sam_side = 0;       // 0 both, 1 usb, 2 lsb
    int polar_mode = 0;     // 0 off, 1 stereo, 2 mono
    bool fmsi_enabled = false;
    std::string decoder_mode = "off";
    std::string decoder_text;
    std::string iq_mode = "off";
    int iq_offset_hz = 0;
    int iq_bw_khz = 12;
    bool iq_experimental = false;
    bool iq_draft = false;
    bool seeking = false;

    // @CAP capability snapshot (supports both legacy single-line @CAP and
    // proto=1 multi-line segmented @CAP,<group>,... + @CAP,END).
    bool has_capabilities = false;
    int cap_proto_version = 0;
    std::map<std::string, std::string> capabilities;
    std::string firmware_version;
    std::string board_id;
    std::string rtc_chip;
    int chip_version = 0;
    std::string chip_model;
    bool cap_air = false;
    bool cap_oirt = false;
    bool cap_ssb = false;
    bool cap_cw = false;
    bool cap_sam = false;
    bool cap_nfm = false;
    bool cap_polar = false;
    bool cap_fmsi = false;
    bool cap_fmsi_unlocked = false;
    bool cap_mpx_spectrum = false;
    bool cap_decoder = false;
    bool cap_iq_supported = false;
    bool cap_iq_complex_supported = false;
    bool cap_iq_lowif12 = false;
    bool cap_iq_stereo_offset = false;
    bool cap_iq_zero_if = false;
    bool cap_iq_draft_q = false;
    // 独立能力位：@IQ 机内直采（DSP Ring，控制面 128 点快照，非 48 kHz 连续 IQ）。
    // cap_dsp_ring_iq_known=false 时表示旧固件未声明，由各端按传输/能力特征兼容判定。
    bool cap_dsp_ring_iq_known = false;
    bool cap_dsp_ring_iq = false;
    bool cap_disc_supported = false;
    protocol::TriState cap_has_i2s = protocol::TriState::Unknown;
    int cap_sig_fs_hz = 0;
    std::string cap_sig_paths;
    std::string cap_sig_iq_draft;
    std::string cap_sig_bw;
    std::vector<int> cap_sig_bw_options;
    int cap_am_filters = 0;
    int cap_fm_own_filters = 0;
    std::string cap_bands;
    std::string cap_demods;
    std::string cap_feats;
    std::string cap_iq_modes;
    std::vector<std::string> cap_iq_modes_list;
    std::string cap_disc_bw_options;
    std::vector<std::string> cap_disc_profiles;

    // @INFO runtime snapshot & @DIAG snapshot.
    bool has_info = false;
    int info_stage = -1;
    std::string last_diag;
    std::vector<std::pair<std::string, std::string>> diag_fields;

    // @CAP,net self-described companion network audio endpoints.
    bool cap_has_net = false;
    int cap_net_http_port = 0;
    std::string cap_net_audio_http;
    std::string cap_net_audio_ws;
    int cap_net_rtsp_port = 0;
    bool cap_net_rtp_push = false;
    int cap_net_rtp_port = 0;
    std::string cap_net_rtp_fmt;

    // Active baseband signal format echoed by @SIG.
    protocol::SignalFormat sig_format = protocol::SignalFormat::Unknown;
    std::string sig_tap; // @SIG 采样点（如 i2s_mem，非 IQ 模式时清空）
    int sig_fs_hz = 0;
    int sig_center_hz = 0;
    int sig_bw_hz = 0;
    bool sig_draft = false;

    // Latest signal quality frame.
    protocol::StereoState stereo = protocol::StereoState::Mono;
    double level_dbf = 0.0;
    bool has_level = false;
    double snr_db = 0.0;
    bool has_snr = false;
    int wam = 0;
    int usn = 0;
    int bw_khz = 0;

    RdsState rds;

    // Scan state.
    bool scan_active = false;
    bool scan_repeat = false;
    bool scan_max_hold = false;
    uint32_t scan_from_khz = 87500;
    uint32_t scan_to_khz = 108000;
    uint32_t scan_step_khz = 100;
    std::vector<protocol::ScanPoint> scan_points;
    bool scan_seek_done = false;
    int scan_round_points = 0;
    int scan_total_points = 0;
    uint32_t scan_last_freq_khz = 0;
    double scan_last_level = 0.0;
    protocol::ScanPoint scan_peak;
    bool has_scan_peak = false;
};

// Returns true if hz is a hardware-supported fine-step value for @OPT,step.
// Standard band steps (e.g. 5000/9000/100000 Hz) remain local to the host UI.
bool isSupportedExtStepHz(uint32_t hz);

// Snap a clicked scan-chart frequency to the tune step and clamp to range.
uint32_t snapScanFrequencyKhz(double raw_khz, uint32_t tune_step_khz,
                              uint32_t from_khz, uint32_t to_khz);
// Find the nearest scan point by frequency (nullptr-safe).
bool nearestScanPoint(const std::vector<protocol::ScanPoint>& points, double freq_khz,
                      protocol::ScanPoint* out);

// Bounded horizontal zoom & pan viewport for Band Scan plots.
struct ScanViewport {
    double full_from_khz = 87500.0;
    double full_to_khz = 108000.0;
    double view_from_khz = 87500.0;
    double view_to_khz = 108000.0;
    double min_span_khz = 150.0;

    void setFullRange(double from_khz, double to_khz, double step_khz);
    void clamp();
    void reset();
    void zoomBy(double factor, double anchor_ratio = 0.5);
    void panByNormalizedDelta(double delta_norm);
    double zoomRatio() const;
    double viewSpanKhz() const;
};

struct LogEntry {
    enum class Kind { Tx, Rx, System, Error };
    Kind kind = Kind::System;
    uint64_t timestamp_ms = 0;
    std::string text;
};

// GUI-agnostic radio session controller. One background reader thread parses
// protocol lines into a thread-safe RadioState snapshot; commands serialize
// outbound protocol lines onto the transport.
class RadioController {
public:
    using EventCallback = std::function<void()>;

    explicit RadioController(std::unique_ptr<io::Transport> transport = nullptr);
    ~RadioController();

    RadioController(const RadioController&) = delete;
    RadioController& operator=(const RadioController&) = delete;

    void setTransport(std::unique_ptr<io::Transport> transport);
    void setSharedTransport(std::shared_ptr<io::Transport> transport);
    bool connect(const std::string& path, int baud = 115200);
    bool connectTcp(const TcpConnectOptions& options);
    void reconnectNow();
    void cancelReconnect();
    // Non-blocking teardown trigger: sets stop flags and closes active transport
    // to wake poll()/read() without joining reader_ (safe from UI/onDestroy).
    void requestStop();
    void disconnect();
    bool isConnected() const;
    std::string lastError() const;

    RadioState snapshot() const;
    std::vector<LogEntry> logs() const;
    void clearLogs();
    void setEventCallback(EventCallback callback);

    bool sendRaw(const std::string& line);

    bool setMode(protocol::TunerMode mode);
    bool tune(uint32_t freq_khz, std::optional<int> fine_10hz = std::nullopt);
    bool setBandwidth(int value);
    bool setVolume(int volume);
    bool setDeemphasis(int value);
    bool setAgc(int agc);
    bool setOutputMode(int mode);
    bool setSquelch(int squelch);
    bool setAntenna(int antenna);
    bool setEqIms(bool eq, bool ims, std::optional<bool> nr = std::nullopt);
    bool setQualityInterval(int ms);
    bool setScanMaxHold(bool enabled);
    bool setExtMode(protocol::Demod demod);
    bool setExtBand(protocol::Band band);
    bool setExtTuneHz(uint32_t freq_hz);
    // Dual-mode negotiation helpers.
    bool hasCapabilities() const;
    bool isExtendedMode() const;
    bool isStandardXdrMode() const;
    protocol::ProtocolMode protocolMode() const;
    // Capability-aware smart helpers: emit Layer B @ commands in Extended mode,
    // or gracefully fall back to Layer A (T/M/W) in Standard XDR mode.
    bool tuneSmartHz(uint32_t freq_hz);
    bool tuneSmartKhz(uint32_t freq_khz);
    bool setBandSmart(protocol::Band band);
    bool setDemodSmart(protocol::Demod demod);
    bool setBandwidthSmart(int hz);
    bool setSsbAgcSmart(bool fast);
    bool setExtBandwidth(uint32_t hz);
    bool setExtStep(uint32_t hz);
    bool setExtMuteTune(bool no_mute);
    bool setExtSsbAgc(bool fast);
    bool setExtSamSide(int side);
    bool setExtPolar(int mode);
    bool setExtFmsi(std::optional<bool> enabled = std::nullopt);
    bool setExtDecoder(const std::string& mode, int rtty_mode = 0,
                       bool reverse = false, int pitch_hz = 700);
    bool enterSigOff();
    bool enterSigDisc(protocol::DiscProfile profile);
    bool enterSigIf(std::optional<int> bw_khz = std::nullopt);
    bool enterSigIq(const std::string& submode, std::optional<int> bw_khz = std::nullopt);
    // DSP Ring IQ direct-read (ESP32 @IQ,read / @IQ,stream / @IQ,stop).
    bool requestExtIqRead(std::optional<int> pairs = std::nullopt);
    bool requestExtIqStream(std::optional<int> blocks = std::nullopt);
    bool requestExtIqStop();
    std::vector<dsp::DspRingIqBlock> takeDspRingIqBlocks();
    dsp::DspRingIqStatus dspRingIqStatus() const;
    bool requestCapabilities();
    bool requestInfo();
    bool requestDiag();
    bool seek(int direction);
    bool setAutoSquelch(std::optional<bool> enabled = std::nullopt);
    bool setDxScan(std::optional<bool> enabled = std::nullopt);
    bool setScanHold(int hold);
    bool setScanFilter(int filter_code);
    bool setScanAntenna(int antenna);
    bool setFilterIndex(int index);
    bool setAlignmentDb(int db);

    bool startScan(uint32_t from_khz, uint32_t to_khz, uint32_t step_khz,
                   int bandwidth_hz, bool repeat);
    bool stopScan();
    void clearScanData();
    bool tuneToScanPeak();
    bool tuneToScanFrequency(uint32_t freq_khz);
    bool requestStateDump();

private:
    void readLoop(std::shared_ptr<io::Transport> transport);
    void tcpSessionLoop(TcpConnectOptions options, std::shared_ptr<io::TcpTransport> tcp);
    void disconnectLocked();
    std::shared_ptr<io::Transport> currentTransport() const;
    void replaceTransport(std::shared_ptr<io::Transport> transport);
    void handleLineLocked(const std::string& line, bool* notify_log_rx);
    void handleExtCapabilityLocked(const protocol::WireEvent& event);
    void checkCapProbeTimeoutLocked(uint64_t now_ms, bool* notify_needed);
    void resetCapabilitiesLocked();
    void clearScanStateLocked();
    void resetSessionStateLocked();
    void syncRdsLocked();
    bool sendCommand(const std::string& command, bool log_tx = true);
    bool sendExtCommand(const std::string& command);
    bool sendRawLineUnchecked(const std::string& line, bool log_tx);
    void pushLog(LogEntry::Kind kind, const std::string& text);
    void pushLogLocked(LogEntry::Kind kind, const std::string& text);
    void notify();

    mutable std::mutex lifecycle_mutex_;
    mutable std::mutex transport_mutex_;
    mutable std::mutex mutex_;
    RadioState state_;
    protocol::RdsDecoder rds_decoder_;
    dsp::DspRingIqAssembler iq_assembler_;
    std::vector<LogEntry> logs_;
    EventCallback callback_;
    std::string last_error_;

    std::shared_ptr<io::Transport> transport_;
    std::thread reader_;
    std::atomic<bool> running_ {false};
    std::atomic<bool> stop_requested_ {false};
    std::atomic<bool> reconnect_now_ {false};
    std::atomic<bool> connected_ {false};
    std::atomic<uint64_t> last_rx_steady_ms_ {0};
    bool capabilities_requested_ = false;
    bool cap_multipart_in_progress_ = false;
    bool info_requested_ = false;
    uint64_t cap_probe_sent_ms_ = 0;
    protocol::Band scan_ctx_band_ = protocol::Band::FM;
    uint32_t scan_ctx_from_khz_ = 0;
    uint32_t scan_ctx_to_khz_ = 0;
    uint32_t scan_ctx_step_khz_ = 0;
    std::string rx_buffer_;
};

} // namespace tefdeck::engine
