#include "tefconsole/audio/recorder.h"

#include <algorithm>
#include <cmath>
#include <cerrno>
#include <cstring>
#include <vector>

namespace tefconsole::audio {
namespace {

void putU16LE(uint8_t* dst, uint16_t value)
{
    dst[0] = static_cast<uint8_t>(value & 0xFFU);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
}

void putU32LE(uint8_t* dst, uint32_t value)
{
    dst[0] = static_cast<uint8_t>(value & 0xFFU);
    dst[1] = static_cast<uint8_t>((value >> 8) & 0xFFU);
    dst[2] = static_cast<uint8_t>((value >> 16) & 0xFFU);
    dst[3] = static_cast<uint8_t>((value >> 24) & 0xFFU);
}

} // namespace

WavRecorder::~WavRecorder()
{
    stop();
}

void WavRecorder::writeHeader(uint32_t data_bytes)
{
    uint8_t header[44] = {};
    std::memcpy(header + 0, "RIFF", 4);
    putU32LE(header + 4, 36U + data_bytes);
    std::memcpy(header + 8, "WAVE", 4);
    std::memcpy(header + 12, "fmt ", 4);
    putU32LE(header + 16, 16U);
    putU16LE(header + 20, 1U); // PCM
    putU16LE(header + 22, channels_);
    putU32LE(header + 24, sample_rate_);
    const uint32_t byte_rate = sample_rate_ * channels_ * 2U;
    putU32LE(header + 28, byte_rate);
    putU16LE(header + 32, static_cast<uint16_t>(channels_ * 2U));
    putU16LE(header + 34, 16U);
    std::memcpy(header + 36, "data", 4);
    putU32LE(header + 40, data_bytes);
    if (std::fseek(file_, 0, SEEK_SET) == 0) {
        (void)std::fwrite(header, 1, sizeof(header), file_);
    }
}

bool WavRecorder::flushHeader()
{
    if (file_ == nullptr) {
        return false;
    }
    if (data_bytes_ > 0xFFFFFFFFULL - 36ULL) {
        last_error_ = "recording exceeds WAV 4GB limit";
        return false;
    }
    writeHeader(static_cast<uint32_t>(data_bytes_));
    if (std::fflush(file_) != 0) {
        last_error_ = std::string("fflush failed: ") + std::strerror(errno);
        return false;
    }
    header_finalized_ = true;
    return true;
}

bool WavRecorder::start(const std::string& path, uint32_t sample_rate, uint16_t channels)
{
    stop();
    if (sample_rate < 8000 || channels == 0 || channels > 8) {
        last_error_ = "invalid WAV format";
        return false;
    }
    path_ = path;
    sample_rate_ = sample_rate;
    channels_ = channels;
    frames_written_ = 0;
    frames_skipped_ = 0;
    data_bytes_ = 0;
    header_finalized_ = false;
    gate_power_ = 0.0;
    gate_time_ms_ = 0.0;
    gate_hold_until_ms_ = 0.0;
    last_level_db_ = -120.0;
    gate_paused_ = false;
    file_ = std::fopen(path.c_str(), "w+b");
    if (file_ == nullptr) {
        last_error_ = std::string("open ") + path + " failed: " + std::strerror(errno);
        return false;
    }
    writeHeader(0);
    if (std::ferror(file_)) {
        last_error_ = "write WAV header failed";
        std::fclose(file_);
        file_ = nullptr;
        return false;
    }
    last_error_.clear();
    return true;
}

void WavRecorder::configureGate(bool enabled, double threshold_db, double hold_ms)
{
    gate_enabled_ = enabled;
    gate_threshold_db_ = std::clamp(threshold_db, -80.0, 0.0);
    gate_hold_ms_ = std::clamp(hold_ms, 0.0, 10000.0);
    gate_power_ = 0.0;
    gate_hold_until_ms_ = 0.0;
    gate_paused_ = false;
}

double WavRecorder::elapsedSeconds() const
{
    if (sample_rate_ == 0) {
        return 0.0;
    }
    return static_cast<double>(frames_written_) / static_cast<double>(sample_rate_);
}

bool WavRecorder::writeFrames(const float* interleaved, size_t frames)
{
    if (file_ == nullptr || interleaved == nullptr) {
        return file_ == nullptr ? false : true;
    }
    if (frames == 0) {
        return true;
    }
    const double block_ms =
        static_cast<double>(frames) * 1000.0 / static_cast<double>(sample_rate_);
    double sum = 0.0;
    const size_t sample_count = frames * static_cast<size_t>(channels_);
    for (size_t i = 0; i < sample_count; ++i) {
        const double v = static_cast<double>(interleaved[i]);
        sum += v * v;
    }
    const double power = sum / static_cast<double>(sample_count);
    if (gate_enabled_) {
        const double alpha = 1.0 - std::exp(-block_ms / 150.0);
        if (gate_power_ <= 0.0) {
            gate_power_ = power;
        } else {
            gate_power_ += (power - gate_power_) * alpha;
        }
        const double db = 10.0 * std::log10(std::max(gate_power_, 1e-18));
        last_level_db_ = db;
        const bool over = db >= gate_threshold_db_;
        if (over) {
            gate_hold_until_ms_ = gate_time_ms_ + block_ms + gate_hold_ms_;
        }
        const bool active = over || gate_time_ms_ < gate_hold_until_ms_;
        gate_time_ms_ += block_ms;
        if (!active) {
            gate_paused_ = true;
            frames_skipped_ += frames;
            return true;
        }
        gate_paused_ = false;
    } else {
        last_level_db_ = 10.0 * std::log10(std::max(power, 1e-18));
        gate_time_ms_ += block_ms;
        gate_paused_ = false;
    }

    std::vector<int16_t> pcm(sample_count);
    for (size_t i = 0; i < pcm.size(); ++i) {
        float v = std::clamp(interleaved[i], -1.0f, 1.0f);
        pcm[i] = static_cast<int16_t>(std::lrintf(v * 32767.0f));
    }
    const size_t bytes = pcm.size() * sizeof(int16_t);
    const size_t written = std::fwrite(pcm.data(), 1, bytes, file_);
    if (written != bytes) {
        last_error_ = std::string("write WAV data failed: ") + std::strerror(errno);
        return false;
    }
    frames_written_ += frames;
    data_bytes_ += bytes;
    return true;
}

bool WavRecorder::stop()
{
    if (file_ == nullptr) {
        return true;
    }
    bool ok = flushHeader();
    if (std::fclose(file_) != 0 && ok) {
        last_error_ = std::string("close WAV failed: ") + std::strerror(errno);
        ok = false;
    }
    file_ = nullptr;
    return ok;
}

} // namespace tefconsole::audio
