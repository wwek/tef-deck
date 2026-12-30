#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace tefconsole::engine {

enum class DecodeExportFormat {
    Txt = 0,
    Csv = 1,
    Json = 2,
};

struct DecodeLogEntry {
    uint64_t id = 0;
    uint64_t utc_ms = 0;
    std::string utc_iso;     // "YYYY-MM-DDTHH:MM:SSZ"
    std::string mode;        // "CW", "RTTY", "PSK31", "NAVTEX", "WSPR", "FT8", "APRS", "SSTV", "WEFAX", "DRM"
    uint64_t freq_hz = 0;
    std::string callsign;
    std::string grid;
    std::string dxcc_entity; // Amateur radio DXCC Entity / Region
    std::string text;
    bool alert_hit = false;
    std::string alert_reason;
};

struct DecodeAlertConfig {
    std::string keywords_csv;        // comma-separated case-insensitive keywords
    bool navtex_urgent_alert = true; // highlight NAVTEX B2 A/B/D/L and distress keywords
    bool beep_on_alert = false;
};

struct AutoSaveConfig {
    bool enabled = false;
    int interval_sec = 300; // 0=off, 60=1m, 300=5m, 900=15m
    std::string path;
    DecodeExportFormat format = DecodeExportFormat::Json;
};

struct DecodeAlertMatch {
    bool matched = false;
    std::string reason;
};

std::string formatUtcIso8601(uint64_t utc_ms);

// RFC 4180 CSV field escaping + spreadsheet formula injection protection (=, +, -, @, \t, \r).
std::string escapeCsvFieldSafe(const std::string& raw);

// Evaluate user keyword list and NAVTEX urgent alert rules (B2 = A/B/D/L or emergency terms).
DecodeAlertMatch evaluateDecodeAlert(const std::string& mode, const std::string& text,
                                     char navtex_type, const DecodeAlertConfig& cfg);

// Serialize entries to TXT, CSV (RFC 4180 + formula-safe), or JSON.
std::string exportDecodeLogsTxt(const std::vector<DecodeLogEntry>& entries);
std::string exportDecodeLogsCsv(const std::vector<DecodeLogEntry>& entries);
std::string exportDecodeLogsJson(const std::vector<DecodeLogEntry>& entries);
std::string exportDecodeLogs(const std::vector<DecodeLogEntry>& entries,
                             DecodeExportFormat format);

// Atomic file write helper (temp file + fsync + rename on POSIX).
bool writeTextFileAtomic(const std::string& path, const std::string& content,
                         std::string* out_error = nullptr);

// Thread-safe structured decode log store with background non-blocking auto-save worker.
class DecodeLogStore {
public:
    DecodeLogStore();
    ~DecodeLogStore();

    DecodeLogStore(const DecodeLogStore&) = delete;
    DecodeLogStore& operator=(const DecodeLogStore&) = delete;

    void setAlertConfig(const DecodeAlertConfig& cfg);
    DecodeAlertConfig alertConfig() const;

    void setAutoSaveConfig(const AutoSaveConfig& cfg);
    AutoSaveConfig autoSaveConfig() const;

    // Record a new decoded line/event; evaluates keyword & NAVTEX alerts automatically.
    DecodeLogEntry addEntry(const std::string& mode, uint64_t freq_hz, const std::string& text,
                            const std::string& callsign = "", const std::string& grid = "",
                            char navtex_type = 0, uint64_t utc_ms = 0);

    // Enqueue a non-blocking background save if interval elapsed and new entries exist.
    bool pollAutoSave(uint64_t now_epoch_sec);

    // Trigger an immediate synchronous export (for explicit user Save action / tests).
    bool exportNow(const std::string& path, DecodeExportFormat format,
                   std::string* out_error = nullptr) const;

    // Trigger an immediate non-blocking background export.
    void enqueueExport(const std::string& path, DecodeExportFormat format);

    std::vector<DecodeLogEntry> entries() const;
    std::vector<DecodeLogEntry> alertEntries() const;
    size_t entryCount() const;
    uint64_t alertCount() const;
    std::string lastAlertSummary() const;
    std::string lastSaveStatus() const;
    void clear();

private:
    struct SaveJob {
        std::string path;
        DecodeExportFormat format = DecodeExportFormat::Json;
        std::string content;
    };

    void workerLoop();

    mutable std::mutex mutex_;
    DecodeAlertConfig alert_cfg_;
    AutoSaveConfig autosave_cfg_;
    std::vector<DecodeLogEntry> entries_;
    uint64_t next_id_ = 1;
    uint64_t alert_count_ = 0;
    uint64_t last_saved_id_ = 0;
    uint64_t last_save_epoch_sec_ = 0;
    std::string last_alert_summary_;
    std::string last_save_status_;

    std::mutex io_mutex_;
    std::condition_variable io_cv_;
    std::deque<SaveJob> save_queue_;
    bool stop_worker_ = false;
    std::thread worker_;
};

} // namespace tefconsole::engine
