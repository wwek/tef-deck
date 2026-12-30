#include "tefconsole/engine/decode_log_exporter.h"

#include "tefconsole/engine/callsign_lookup.h"
#include "nlohmann/json.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace tefconsole::engine {
namespace {

using json = nlohmann::json;

uint64_t nowUtcMillis()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

std::string toUpperAscii(const std::string& s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char ch : s) {
        out.push_back(static_cast<char>(std::toupper(ch)));
    }
    return out;
}

std::string trimAscii(const std::string& s)
{
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

std::vector<std::string> parseKeywordsCsv(const std::string& csv)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= csv.size()) {
        size_t comma = csv.find(',', start);
        if (comma == std::string::npos) {
            comma = csv.size();
        }
        std::string kw = trimAscii(csv.substr(start, comma - start));
        if (!kw.empty()) {
            out.push_back(toUpperAscii(kw));
        }
        if (comma == csv.size()) {
            break;
        }
        start = comma + 1;
    }
    return out;
}

} // namespace

std::string formatUtcIso8601(uint64_t utc_ms)
{
    const std::time_t secs = static_cast<std::time_t>(utc_ms / 1000ULL);
    std::tm tm_utc {};
#ifdef _WIN32
    gmtime_s(&tm_utc, &secs);
#else
    gmtime_r(&secs, &tm_utc);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  tm_utc.tm_year + 1900, tm_utc.tm_mon + 1, tm_utc.tm_mday,
                  tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec);
    return buf;
}

std::string escapeCsvFieldSafe(const std::string& raw)
{
    // Strip NUL bytes and normalize CRLF / lone CR to LF before formula inspection
    // so leading \r\n= or \n= payloads can never bypass protection.
    std::string val;
    val.reserve(raw.size() + 2);
    for (size_t i = 0; i < raw.size(); ++i) {
        const char ch = raw[i];
        if (ch == '\0') {
            continue;
        }
        if (ch == '\r') {
            if (i + 1 < raw.size() && raw[i + 1] == '\n') {
                ++i;
            }
            val.push_back('\n');
        } else {
            val.push_back(ch);
        }
    }

    // Spreadsheet formula injection defense (OWASP): prefix leading =, +, -, @, \t, \r, \n
    // or any leading whitespace sequence followed by =, +, -, @ with a single quote.
    auto isDirectTrigger = [](char c) {
        return c == '=' || c == '+' || c == '-' || c == '@' || c == '\t' || c == '\r' || c == '\n';
    };
    auto isFormulaChar = [](char c) {
        return c == '=' || c == '+' || c == '-' || c == '@';
    };
    size_t first_non_ws = 0;
    while (first_non_ws < val.size() &&
           (val[first_non_ws] == ' ' || val[first_non_ws] == '\t' ||
            val[first_non_ws] == '\r' || val[first_non_ws] == '\n')) {
        ++first_non_ws;
    }
    if (!val.empty() &&
        (isDirectTrigger(val[0]) ||
         (first_non_ws < val.size() && isFormulaChar(val[first_non_ws])))) {
        val.insert(val.begin(), '\'');
    }

    bool need_quote = false;
    for (char ch : val) {
        if (ch == ',' || ch == '"' || ch == '\n' || ch == '\r') {
            need_quote = true;
            break;
        }
    }
    if (!need_quote) {
        return val;
    }
    std::string out;
    out.reserve(val.size() + 4);
    out.push_back('"');
    for (char ch : val) {
        if (ch == '"') {
            out.push_back('"');
            out.push_back('"');
        } else {
            out.push_back(ch);
        }
    }
    out.push_back('"');
    return out;
}

DecodeAlertMatch evaluateDecodeAlert(const std::string& mode, const std::string& text,
                                     char navtex_type, const DecodeAlertConfig& cfg)
{
    DecodeAlertMatch res;
    const std::string upper_text = toUpperAscii(text);
    const std::string upper_mode = toUpperAscii(mode);

    // 1. User-defined case-insensitive keywords.
    for (const auto& kw : parseKeywordsCsv(cfg.keywords_csv)) {
        if (upper_text.find(kw) != std::string::npos) {
            res.matched = true;
            res.reason = "keyword:" + kw;
            return res;
        }
    }

    // 2. NAVTEX urgent B2 category & maritime distress terms.
    if (cfg.navtex_urgent_alert && upper_mode == "NAVTEX") {
        char b2 = static_cast<char>(std::toupper(static_cast<unsigned char>(navtex_type)));
        if (b2 == 0) {
            // Also detect ZCZC B1B2B3B4 headers inside raw NAVTEX lines.
            const size_t pos = upper_text.find("ZCZC");
            if (pos != std::string::npos) {
                size_t p = pos + 4;
                while (p < upper_text.size() && upper_text[p] == ' ') ++p;
                if (p + 1 < upper_text.size() &&
                    std::isalpha(static_cast<unsigned char>(upper_text[p])) &&
                    std::isalpha(static_cast<unsigned char>(upper_text[p + 1]))) {
                    b2 = upper_text[p + 1];
                }
            }
        }
        if (b2 == 'A' || b2 == 'B' || b2 == 'D' || b2 == 'L') {
            res.matched = true;
            const char* label = b2 == 'A'   ? "Navigational warning"
                                : b2 == 'B' ? "Meteorological warning"
                                : b2 == 'D' ? "SAR / Distress / Tsunami"
                                            : "Additional navigational warning";
            res.reason = std::string("navtex:B2=") + b2 + " (" + label + ")";
            return res;
        }
        static const char* const kUrgentTerms[] = {
            "MAYDAY", "PAN PAN", "SECURITE", "DISTRESS", "TYPHOON", "TSUNAMI", "GALE WARNING",
        };
        for (const char* term : kUrgentTerms) {
            if (upper_text.find(term) != std::string::npos) {
                res.matched = true;
                res.reason = std::string("navtex:") + term;
                return res;
            }
        }
    }

    return res;
}

std::string exportDecodeLogsTxt(const std::vector<DecodeLogEntry>& entries)
{
    std::ostringstream oss;
    for (const auto& e : entries) {
        oss << "[" << e.utc_iso << "] [" << e.mode << "] ";
        if (e.freq_hz > 0) {
            char fbuf[32];
            std::snprintf(fbuf, sizeof(fbuf), "%.3f kHz ",
                          static_cast<double>(e.freq_hz) / 1000.0);
            oss << fbuf;
        }
        if (!e.callsign.empty()) {
            oss << e.callsign;
            if (!e.grid.empty()) oss << " (" << e.grid << ")";
            if (!e.dxcc_entity.empty()) oss << " [" << e.dxcc_entity << "]";
            oss << " | ";
        }
        if (e.alert_hit) {
            oss << "[ALERT " << e.alert_reason << "] ";
        }
        oss << e.text << "\n";
    }
    return oss.str();
}

std::string exportDecodeLogsCsv(const std::vector<DecodeLogEntry>& entries)
{
    std::ostringstream oss;
    oss << "id,utc,mode,freq_hz,callsign,grid,dxcc_entity,alert,alert_reason,text\n";
    for (const auto& e : entries) {
        oss << e.id << ","
            << escapeCsvFieldSafe(e.utc_iso) << ","
            << escapeCsvFieldSafe(e.mode) << ","
            << e.freq_hz << ","
            << escapeCsvFieldSafe(e.callsign) << ","
            << escapeCsvFieldSafe(e.grid) << ","
            << escapeCsvFieldSafe(e.dxcc_entity) << ","
            << (e.alert_hit ? "true" : "false") << ","
            << escapeCsvFieldSafe(e.alert_reason) << ","
            << escapeCsvFieldSafe(e.text) << "\n";
    }
    return oss.str();
}

std::string exportDecodeLogsJson(const std::vector<DecodeLogEntry>& entries)
{
    try {
        json arr = json::array();
        for (const auto& e : entries) {
            json obj;
            obj["id"] = e.id;
            obj["utc_ms"] = e.utc_ms;
            obj["utc"] = e.utc_iso;
            obj["mode"] = e.mode;
            obj["freq_hz"] = e.freq_hz;
            obj["callsign"] = e.callsign;
            obj["grid"] = e.grid;
            obj["dxcc_entity"] = e.dxcc_entity;
            obj["alert"] = e.alert_hit;
            obj["alert_reason"] = e.alert_reason;
            obj["text"] = e.text;
            arr.push_back(std::move(obj));
        }
        return arr.dump(2, ' ', false, json::error_handler_t::replace) + "\n";
    } catch (...) {
        return "[]\n";
    }
}

std::string exportDecodeLogs(const std::vector<DecodeLogEntry>& entries, DecodeExportFormat format)
{
    switch (format) {
    case DecodeExportFormat::Txt:
        return exportDecodeLogsTxt(entries);
    case DecodeExportFormat::Csv:
        return exportDecodeLogsCsv(entries);
    case DecodeExportFormat::Json:
    default:
        return exportDecodeLogsJson(entries);
    }
}

bool writeTextFileAtomic(const std::string& path, const std::string& content,
                         std::string* out_error)
{
    if (path.empty()) {
        if (out_error) *out_error = "empty output path";
        return false;
    }
    static std::atomic<uint64_t> tmp_seq {1};
    const std::string tmp = path + ".tmp." + std::to_string(tmp_seq.fetch_add(1));
#ifdef _WIN32
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out) {
            if (out_error) *out_error = "failed to open temp file: " + tmp;
            return false;
        }
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!out.good()) {
            if (out_error) *out_error = "failed to write temp file";
            return false;
        }
    }
    if (!MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::remove(tmp.c_str());
        if (out_error) *out_error = "MoveFileExA failed";
        return false;
    }
    return true;
#else
    const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        if (out_error) *out_error = std::string("open failed: ") + std::strerror(errno);
        return false;
    }
    size_t written = 0;
    while (written < content.size()) {
        const ssize_t n = ::write(fd, content.data() + written, content.size() - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (out_error) *out_error = std::string("write failed: ") + std::strerror(errno);
            ::close(fd);
            ::unlink(tmp.c_str());
            return false;
        }
        written += static_cast<size_t>(n);
    }
    if (::fsync(fd) != 0) {
        if (out_error) *out_error = std::string("fsync failed: ") + std::strerror(errno);
        ::close(fd);
        ::unlink(tmp.c_str());
        return false;
    }
    ::close(fd);
    if (::rename(tmp.c_str(), path.c_str()) != 0) {
        if (out_error) *out_error = std::string("rename failed: ") + std::strerror(errno);
        ::unlink(tmp.c_str());
        return false;
    }
    return true;
#endif
}

DecodeLogStore::DecodeLogStore()
    : worker_(&DecodeLogStore::workerLoop, this)
{
}

DecodeLogStore::~DecodeLogStore()
{
    {
        std::lock_guard<std::mutex> lock(io_mutex_);
        stop_worker_ = true;
    }
    io_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void DecodeLogStore::workerLoop()
{
    while (true) {
        SaveJob job;
        {
            std::unique_lock<std::mutex> lock(io_mutex_);
            io_cv_.wait(lock, [this]() { return stop_worker_ || !save_queue_.empty(); });
            if (stop_worker_ && save_queue_.empty()) {
                break;
            }
            job = std::move(save_queue_.front());
            save_queue_.pop_front();
        }
        std::string err;
        const bool ok = writeTextFileAtomic(job.path, job.content, &err);
        std::lock_guard<std::mutex> lock(mutex_);
        if (ok) {
            last_save_status_ = "Saved " + job.path;
        } else {
            last_save_status_ = "Save failed: " + err;
        }
    }
}

void DecodeLogStore::setAlertConfig(const DecodeAlertConfig& cfg)
{
    std::lock_guard<std::mutex> lock(mutex_);
    alert_cfg_ = cfg;
}

DecodeAlertConfig DecodeLogStore::alertConfig() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return alert_cfg_;
}

void DecodeLogStore::setAutoSaveConfig(const AutoSaveConfig& cfg)
{
    std::lock_guard<std::mutex> lock(mutex_);
    autosave_cfg_ = cfg;
    if (autosave_cfg_.interval_sec < 0) {
        autosave_cfg_.interval_sec = 0;
    }
}

AutoSaveConfig DecodeLogStore::autoSaveConfig() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return autosave_cfg_;
}

DecodeLogEntry DecodeLogStore::addEntry(const std::string& mode, uint64_t freq_hz,
                                        const std::string& text, const std::string& callsign,
                                        const std::string& grid, char navtex_type, uint64_t utc_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    DecodeLogEntry e;
    e.id = next_id_++;
    e.utc_ms = utc_ms > 0 ? utc_ms : nowUtcMillis();
    e.utc_iso = formatUtcIso8601(e.utc_ms);
    e.mode = mode;
    e.freq_hz = freq_hz;
    e.callsign = callsign;
    e.grid = grid;
    if (!callsign.empty()) {
        CallsignInfo ci;
        if (lookupCallsign(callsign, &ci)) {
            e.dxcc_entity = ci.entity;
        }
    }
    e.text = text;
    const DecodeAlertMatch m = evaluateDecodeAlert(mode, text, navtex_type, alert_cfg_);
    e.alert_hit = m.matched;
    e.alert_reason = m.reason;
    if (e.alert_hit) {
        ++alert_count_;
        last_alert_summary_ = "[" + e.mode + "] " + e.alert_reason + ": " + e.text.substr(0, 96);
    }
    entries_.push_back(e);
    constexpr size_t kMaxEntries = 4000;
    if (entries_.size() > kMaxEntries) {
        entries_.erase(entries_.begin(),
                       entries_.begin() + static_cast<long>(entries_.size() - kMaxEntries));
    }
    return e;
}

bool DecodeLogStore::pollAutoSave(uint64_t now_epoch_sec)
{
    SaveJob job;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!autosave_cfg_.enabled || autosave_cfg_.interval_sec <= 0 ||
            autosave_cfg_.path.empty() || entries_.empty()) {
            return false;
        }
        const uint64_t latest_id = entries_.back().id;
        if (latest_id <= last_saved_id_) {
            return false;
        }
        if (last_save_epoch_sec_ > 0 && now_epoch_sec >= last_save_epoch_sec_ &&
            (now_epoch_sec - last_save_epoch_sec_) <
                static_cast<uint64_t>(autosave_cfg_.interval_sec)) {
            return false;
        }
        last_saved_id_ = latest_id;
        last_save_epoch_sec_ = now_epoch_sec;
        job.path = autosave_cfg_.path;
        job.format = autosave_cfg_.format;
        job.content = exportDecodeLogs(entries_, autosave_cfg_.format);
    }
    {
        std::lock_guard<std::mutex> lock(io_mutex_);
        if (save_queue_.size() >= 4) {
            save_queue_.pop_front();
        }
        save_queue_.push_back(std::move(job));
    }
    io_cv_.notify_one();
    return true;
}

bool DecodeLogStore::exportNow(const std::string& path, DecodeExportFormat format,
                               std::string* out_error) const
{
    std::string content;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        content = exportDecodeLogs(entries_, format);
    }
    return writeTextFileAtomic(path, content, out_error);
}

void DecodeLogStore::enqueueExport(const std::string& path, DecodeExportFormat format)
{
    if (path.empty()) {
        return;
    }
    SaveJob job;
    job.path = path;
    job.format = format;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        job.content = exportDecodeLogs(entries_, format);
    }
    {
        std::lock_guard<std::mutex> lock(io_mutex_);
        if (save_queue_.size() >= 8) {
            save_queue_.pop_front();
        }
        save_queue_.push_back(std::move(job));
    }
    io_cv_.notify_one();
}

std::vector<DecodeLogEntry> DecodeLogStore::entries() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_;
}

std::vector<DecodeLogEntry> DecodeLogStore::alertEntries() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<DecodeLogEntry> out;
    for (const auto& e : entries_) {
        if (e.alert_hit) {
            out.push_back(e);
        }
    }
    return out;
}

size_t DecodeLogStore::entryCount() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_.size();
}

uint64_t DecodeLogStore::alertCount() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return alert_count_;
}

std::string DecodeLogStore::lastAlertSummary() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return last_alert_summary_;
}

std::string DecodeLogStore::lastSaveStatus() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return last_save_status_;
}

void DecodeLogStore::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    alert_count_ = 0;
    last_alert_summary_.clear();
}

} // namespace tefconsole::engine
