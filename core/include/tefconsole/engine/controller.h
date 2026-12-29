#pragma once

#include "tefconsole/io/transport.h"
#include "tefconsole/protocol/protocol.h"
#include "tefconsole/protocol/rds.h"

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace tefconsole::engine {

struct RdsState {
    int pi = -1;
    int pty = -1;
    bool tp = false;
    bool ta = false;
    bool ms = false;
    bool ps_ready = false;
    bool rt_ready = false;
    std::string ps;
    std::string rt;
    std::string pty_label;
    std::vector<uint8_t> af;
};

struct RadioState {
    bool connected = false;
    bool session_ready = false;
    protocol::TunerMode mode = protocol::TunerMode::FM;
    uint32_t freq_khz = 87500;
    uint32_t step_khz = 1;
    int fine_10hz = 0;

    // Applied settings echoed by the firmware.
    int volume = 75;
    int deemphasis = 0;
    int agc = 0;
    int bandwidth = 0;
    int squelch = 0;
    int output_mode = 0;
    int antenna = 0;
    bool eq_enabled = false;
    bool ims_enabled = false;
    bool nr_enabled = false;
    int ssb_agc = 0;
    int narrow_pitch_hz = 700;
    int calibration_ppm = 0;
    int quality_interval_ms = 0;
    int alignment = -1;

    // Latest signal quality frame.
    protocol::StereoState stereo = protocol::StereoState::Mono;
    double level_dbf = 0.0;
    bool has_level = false;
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
    bool connect(const std::string& path, int baud = 115200);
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
    bool setFine(int fine_10hz);
    bool setBandwidth(int value);
    bool setVolume(int volume);
    bool setDeemphasis(int value);
    bool setAgc(int agc);
    bool setOutputMode(int mode);
    bool setSquelch(int squelch);
    bool setAntenna(int antenna);
    bool setEqIms(bool eq, bool ims, std::optional<bool> nr = std::nullopt);
    bool setSsbAgc(bool fast);
    bool setNarrowPitch(int hz);
    bool setCalibrationPpm(int ppm);
    bool setQualityInterval(int ms);
    bool setScanMaxHold(bool enabled);

    bool startScan(uint32_t from_khz, uint32_t to_khz, uint32_t step_khz,
                   int bandwidth_hz, bool repeat);
    bool stopScan();
    bool tuneToScanPeak();
    bool requestStateDump();

private:
    void readLoop();
    void handleLineLocked(const std::string& line, bool* notify_log_rx);
    void syncRdsLocked();
    bool sendCommand(const std::string& command, bool log_tx = true);
    void pushLog(LogEntry::Kind kind, const std::string& text);
    void pushLogLocked(LogEntry::Kind kind, const std::string& text);
    void notify();

    mutable std::mutex mutex_;
    RadioState state_;
    protocol::RdsDecoder rds_decoder_;
    std::vector<LogEntry> logs_;
    EventCallback callback_;
    std::string last_error_;

    std::unique_ptr<io::Transport> transport_;
    std::thread reader_;
    std::atomic<bool> running_ {false};
    std::atomic<bool> connected_ {false};
    std::string rx_buffer_;
};

} // namespace tefconsole::engine
