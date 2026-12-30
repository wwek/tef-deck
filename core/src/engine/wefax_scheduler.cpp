#include "tefconsole/engine/wefax_scheduler.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <vector>

namespace tefconsole::engine {
namespace {

uint32_t crc32Update(uint32_t crc, const uint8_t* data, size_t len)
{
    static const std::array<uint32_t, 256> table = []() {
        std::array<uint32_t, 256> t {};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1U) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();
    uint32_t c = crc ^ 0xFFFFFFFFU;
    for (size_t i = 0; i < len; ++i) {
        c = table[(c ^ data[i]) & 0xFFU] ^ (c >> 8);
    }
    return c ^ 0xFFFFFFFFU;
}

uint32_t adler32Calc(const uint8_t* data, size_t len)
{
    uint32_t s1 = 1;
    uint32_t s2 = 0;
    for (size_t i = 0; i < len; ++i) {
        s1 = (s1 + data[i]) % 65521U;
        s2 = (s2 + s1) % 65521U;
    }
    return (s2 << 16) | s1;
}

void putU32BE(std::vector<uint8_t>& out, uint32_t v)
{
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFFU));
    out.push_back(static_cast<uint8_t>(v & 0xFFU));
}

void appendPngChunk(std::vector<uint8_t>& out, const char type[4], const uint8_t* data, size_t len)
{
    putU32BE(out, static_cast<uint32_t>(len));
    const size_t type_pos = out.size();
    out.insert(out.end(), reinterpret_cast<const uint8_t*>(type),
               reinterpret_cast<const uint8_t*>(type) + 4);
    if (len > 0 && data != nullptr) {
        out.insert(out.end(), data, data + len);
    }
    const uint32_t crc = crc32Update(0, out.data() + type_pos, 4 + len);
    putU32BE(out, crc);
}

} // namespace

bool isInWefaxUtcWindow(uint64_t utc_epoch_sec, int start_hour_utc, int start_minute_utc,
                        int duration_min, uint64_t* out_window_start_sec)
{
    if (start_hour_utc < 0 || start_hour_utc > 23 || start_minute_utc < 0 ||
        start_minute_utc > 59 || duration_min <= 0 || duration_min > 180) {
        return false;
    }
    constexpr uint64_t kDaySec = 86400ULL;
    const uint64_t day_base = (utc_epoch_sec / kDaySec) * kDaySec;
    const uint64_t start_offset =
        static_cast<uint64_t>(start_hour_utc) * 3600ULL +
        static_cast<uint64_t>(start_minute_utc) * 60ULL;
    const uint64_t dur_sec = static_cast<uint64_t>(duration_min) * 60ULL;

    // Check today's window and yesterday's window (for windows crossing 00:00 UTC).
    const uint64_t today_start = day_base + start_offset;
    if (utc_epoch_sec >= today_start && utc_epoch_sec < today_start + dur_sec) {
        if (out_window_start_sec) *out_window_start_sec = today_start;
        return true;
    }
    if (day_base >= kDaySec) {
        const uint64_t yest_start = (day_base - kDaySec) + start_offset;
        if (utc_epoch_sec >= yest_start && utc_epoch_sec < yest_start + dur_sec) {
            if (out_window_start_sec) *out_window_start_sec = yest_start;
            return true;
        }
    }
    return false;
}

bool saveWefaxImagePgm(const decode::WefaxImage& img, const std::string& path,
                       std::string* out_error)
{
    if (img.width <= 0 || img.lines <= 0 ||
        img.gray.size() < static_cast<size_t>(img.width) * static_cast<size_t>(img.lines)) {
        if (out_error) *out_error = "empty WEFAX image";
        return false;
    }
    FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        if (out_error) *out_error = std::string("open failed: ") + std::strerror(errno);
        return false;
    }
    char hdr[64];
    const int n = std::snprintf(hdr, sizeof(hdr), "P5\n%d %d\n255\n", img.width, img.lines);
    const size_t data_bytes = static_cast<size_t>(img.width) * static_cast<size_t>(img.lines);
    const bool ok = (n > 0) &&
                    (std::fwrite(hdr, 1, static_cast<size_t>(n), f) == static_cast<size_t>(n)) &&
                    (std::fwrite(img.gray.data(), 1, data_bytes, f) == data_bytes);
    if (std::fclose(f) != 0 || !ok) {
        if (out_error) *out_error = "write PGM failed";
        return false;
    }
    return true;
}

bool saveWefaxImagePng(const decode::WefaxImage& img, const std::string& path,
                       std::string* out_error)
{
    if (img.width <= 0 || img.lines <= 0 ||
        img.gray.size() < static_cast<size_t>(img.width) * static_cast<size_t>(img.lines)) {
        if (out_error) *out_error = "empty WEFAX image";
        return false;
    }
    const size_t w = static_cast<size_t>(img.width);
    const size_t h = static_cast<size_t>(img.lines);

    // Raw PNG scanlines: filter byte 0 + grayscale row.
    std::vector<uint8_t> raw;
    raw.reserve(h * (w + 1));
    for (size_t y = 0; y < h; ++y) {
        raw.push_back(0);
        const uint8_t* row = img.gray.data() + y * w;
        raw.insert(raw.end(), row, row + w);
    }

    // Standard RFC 1950 zlib stream with uncompressed DEFLATE stored blocks (zero external deps).
    std::vector<uint8_t> zstream;
    zstream.reserve(raw.size() + (raw.size() / 65535 + 2) * 5 + 6);
    zstream.push_back(0x78); // CMF: deflate, 32K window
    zstream.push_back(0x01); // FLG: no dict, check bits valid (0x7801 % 31 == 0)
    size_t pos = 0;
    while (pos < raw.size()) {
        const size_t chunk = std::min<size_t>(65535U, raw.size() - pos);
        const bool last = (pos + chunk == raw.size());
        zstream.push_back(last ? 0x01 : 0x00);
        const uint16_t len = static_cast<uint16_t>(chunk);
        const uint16_t nlen = static_cast<uint16_t>(~len);
        zstream.push_back(static_cast<uint8_t>(len & 0xFFU));
        zstream.push_back(static_cast<uint8_t>((len >> 8) & 0xFFU));
        zstream.push_back(static_cast<uint8_t>(nlen & 0xFFU));
        zstream.push_back(static_cast<uint8_t>((nlen >> 8) & 0xFFU));
        zstream.insert(zstream.end(), raw.begin() + static_cast<long>(pos),
                       raw.begin() + static_cast<long>(pos + chunk));
        pos += chunk;
    }
    putU32BE(zstream, adler32Calc(raw.data(), raw.size()));

    std::vector<uint8_t> png;
    png.reserve(zstream.size() + 64);
    static const uint8_t kSig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    png.insert(png.end(), kSig, kSig + 8);

    std::vector<uint8_t> ihdr;
    putU32BE(ihdr, static_cast<uint32_t>(w));
    putU32BE(ihdr, static_cast<uint32_t>(h));
    ihdr.push_back(8); // bit depth
    ihdr.push_back(0); // color type: grayscale
    ihdr.push_back(0); // compression
    ihdr.push_back(0); // filter
    ihdr.push_back(0); // interlace
    appendPngChunk(png, "IHDR", ihdr.data(), ihdr.size());
    appendPngChunk(png, "IDAT", zstream.data(), zstream.size());
    appendPngChunk(png, "IEND", nullptr, 0);

    FILE* f = std::fopen(path.c_str(), "wb");
    if (f == nullptr) {
        if (out_error) *out_error = std::string("open failed: ") + std::strerror(errno);
        return false;
    }
    const bool ok = std::fwrite(png.data(), 1, png.size(), f) == png.size();
    if (std::fclose(f) != 0 || !ok) {
        if (out_error) *out_error = "write PNG failed";
        return false;
    }
    return true;
}

std::string WefaxScheduler::addOrUpdate(const WefaxScheduleEntry& raw)
{
    std::lock_guard<std::mutex> lock(mutex_);
    WefaxScheduleEntry e = raw;
    e.start_hour_utc = std::clamp(e.start_hour_utc, 0, 23);
    e.start_minute_utc = std::clamp(e.start_minute_utc, 0, 59);
    e.duration_min = std::clamp(e.duration_min, 1, 180);
    if (e.lpm != 60 && e.lpm != 120 && e.lpm != 240) {
        e.lpm = 120;
    }
    if (e.id.empty()) {
        e.id = "wefax-" + std::to_string(next_id_++);
    }
    for (auto& existing : entries_) {
        if (existing.id == e.id) {
            existing = e;
            return e.id;
        }
    }
    entries_.push_back(e);
    return e.id;
}

bool WefaxScheduler::remove(const std::string& id)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = std::remove_if(entries_.begin(), entries_.end(),
                             [&](const WefaxScheduleEntry& e) { return e.id == id; });
    if (it == entries_.end()) {
        return false;
    }
    entries_.erase(it, entries_.end());
    return true;
}

std::vector<WefaxScheduleEntry> WefaxScheduler::entries() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return entries_;
}

void WefaxScheduler::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    active_ = false;
    active_id_.clear();
    active_window_start_sec_ = 0;
}

bool WefaxScheduler::isActive() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return active_;
}

std::string WefaxScheduler::activeScheduleId() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return active_id_;
}

WefaxScheduleEvent WefaxScheduler::tick(uint64_t utc_epoch_sec)
{
    std::lock_guard<std::mutex> lock(mutex_);
    WefaxScheduleEvent ev;

    if (active_) {
        auto it = std::find_if(entries_.begin(), entries_.end(),
                               [&](const WefaxScheduleEntry& e) { return e.id == active_id_; });
        uint64_t win_start = 0;
        const bool still_in =
            (it != entries_.end()) && it->enabled &&
            isInWefaxUtcWindow(utc_epoch_sec, it->start_hour_utc, it->start_minute_utc,
                               it->duration_min, &win_start) &&
            (win_start == active_window_start_sec_);
        if (!still_in) {
            ev.type = WefaxScheduleEventType::Stop;
            if (it != entries_.end()) {
                ev.entry = *it;
            } else {
                ev.entry = active_entry_;
            }
            last_completed_id_ = active_id_;
            last_completed_window_sec_ = active_window_start_sec_;
            active_ = false;
            active_id_.clear();
            active_entry_ = WefaxScheduleEntry {};
            active_window_start_sec_ = 0;
            return ev;
        }
        return ev;
    }

    for (const auto& e : entries_) {
        if (!e.enabled) {
            continue;
        }
        uint64_t win_start = 0;
        if (isInWefaxUtcWindow(utc_epoch_sec, e.start_hour_utc, e.start_minute_utc, e.duration_min,
                               &win_start)) {
            if (last_completed_id_ == e.id && last_completed_window_sec_ == win_start) {
                continue;
            }
            active_ = true;
            active_id_ = e.id;
            active_entry_ = e;
            active_window_start_sec_ = win_start;
            ev.type = WefaxScheduleEventType::Start;
            ev.entry = e;
            return ev;
        }
    }
    return ev;
}

} // namespace tefconsole::engine
