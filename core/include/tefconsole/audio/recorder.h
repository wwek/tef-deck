#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace tefconsole::audio {

// Streaming PCM16 stereo WAV recorder. GUI-agnostic; usable from any platform.
class WavRecorder {
public:
    WavRecorder() = default;
    ~WavRecorder();

    WavRecorder(const WavRecorder&) = delete;
    WavRecorder& operator=(const WavRecorder&) = delete;

    bool start(const std::string& path, uint32_t sample_rate = 48000, uint16_t channels = 2);
    bool writeFrames(const float* interleaved, size_t frames);
    bool stop();
    bool isRecording() const { return file_ != nullptr; }
    uint64_t framesWritten() const { return frames_written_; }
    uint64_t bytesWritten() const { return data_bytes_; }
    const std::string& path() const { return path_; }
    const std::string& lastError() const { return last_error_; }

private:
    void writeHeader(uint32_t data_bytes);
    bool flushHeader();

    FILE* file_ = nullptr;
    std::string path_;
    std::string last_error_;
    uint32_t sample_rate_ = 48000;
    uint16_t channels_ = 2;
    uint64_t frames_written_ = 0;
    uint64_t data_bytes_ = 0;
    bool header_finalized_ = false;
};

} // namespace tefconsole::audio
