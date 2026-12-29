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
    data_bytes_ = 0;
    header_finalized_ = false;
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

bool WavRecorder::writeFrames(const float* interleaved, size_t frames)
{
    if (file_ == nullptr || interleaved == nullptr) {
        return file_ == nullptr ? false : true;
    }
    if (frames == 0) {
        return true;
    }
    std::vector<int16_t> pcm(frames * channels_);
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
