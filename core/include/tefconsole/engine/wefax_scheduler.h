#pragma once

#include "tefconsole/decode/decoder.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace tefconsole::engine {

struct WefaxScheduleEntry {
    std::string id;
    std::string name;
    bool enabled = true;
    int start_hour_utc = 0;    // 0..23
    int start_minute_utc = 0;  // 0..59
    int duration_min = 15;     // 1..180
    uint64_t freq_hz = 7795000;
    int lpm = 120;             // 60, 120, 240
    bool auto_save_image = true;
    std::string save_dir;
};

enum class WefaxScheduleEventType {
    None = 0,
    Start,
    Stop,
};

struct WefaxScheduleEvent {
    WefaxScheduleEventType type = WefaxScheduleEventType::None;
    WefaxScheduleEntry entry;
};

// Pure UTC window matcher (handles midnight wraparound cleanly without overflow).
// Returns true if utc_epoch_sec lies inside [start, start + duration) and outputs the
// unique occurrence key (start_epoch_sec) of that active window.
bool isInWefaxUtcWindow(uint64_t utc_epoch_sec, int start_hour_utc, int start_minute_utc,
                        int duration_min, uint64_t* out_window_start_sec = nullptr);

// Save a WEFAX grayscale image as standard PGM (P5) or zero-dependency valid PNG.
bool saveWefaxImagePgm(const decode::WefaxImage& img, const std::string& path,
                       std::string* out_error = nullptr);
bool saveWefaxImagePng(const decode::WefaxImage& img, const std::string& path,
                       std::string* out_error = nullptr);

// Thread-safe UTC schedule manager for automated WEFAX reception windows.
class WefaxScheduler {
public:
    WefaxScheduler() = default;

    std::string addOrUpdate(const WefaxScheduleEntry& entry);
    bool remove(const std::string& id);
    std::vector<WefaxScheduleEntry> entries() const;
    void clear();

    bool isActive() const;
    std::string activeScheduleId() const;

    // Poll with current UTC epoch seconds. Emits Start once when entering a window
    // and Stop once when exiting it (or when the active schedule is disabled/removed).
    WefaxScheduleEvent tick(uint64_t utc_epoch_sec);

private:
    mutable std::mutex mutex_;
    std::vector<WefaxScheduleEntry> entries_;
    uint64_t next_id_ = 1;
    bool active_ = false;
    std::string active_id_;
    WefaxScheduleEntry active_entry_;
    uint64_t active_window_start_sec_ = 0;
    uint64_t last_completed_window_sec_ = 0;
    std::string last_completed_id_;
};

} // namespace tefconsole::engine
