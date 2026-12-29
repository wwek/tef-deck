#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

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
    uint64_t framesSkipped() const { return frames_skipped_; }
    uint64_t bytesWritten() const { return data_bytes_; }
    double elapsedSeconds() const;
    const std::string& path() const { return path_; }
    const std::string& lastError() const { return last_error_; }

    // Level gate (mute pause): skip writing frames while the smoothed block
    // level stays below threshold_db for longer than hold_ms. Smoothing uses a
    // 150 ms exponential time constant; timing is derived from audio samples.
    void configureGate(bool enabled, double threshold_db = -40.0, double hold_ms = 500.0);
    bool gateEnabled() const { return gate_enabled_; }
    double gateThresholdDb() const { return gate_threshold_db_; }
    double gateHoldMs() const { return gate_hold_ms_; }
    bool gatePaused() const { return gate_paused_; }
    double lastLevelDb() const { return last_level_db_; }

private:
    void writeHeader(uint32_t data_bytes);
    bool flushHeader();

    FILE* file_ = nullptr;
    std::string path_;
    std::string last_error_;
    uint32_t sample_rate_ = 48000;
    uint16_t channels_ = 2;
    uint64_t frames_written_ = 0;
    uint64_t frames_skipped_ = 0;
    uint64_t data_bytes_ = 0;
    bool header_finalized_ = false;

    // Gate (mute-pause) state.
    bool gate_enabled_ = false;
    double gate_threshold_db_ = -40.0;
    double gate_hold_ms_ = 500.0;
    double gate_power_ = 0.0;
    double gate_time_ms_ = 0.0;
    double gate_hold_until_ms_ = 0.0;
    double last_level_db_ = -120.0;
    bool gate_paused_ = false;
};

struct WavPcm {
    uint32_t sample_rate = 48000;
    uint16_t channels = 1;
    std::vector<float> samples; // interleaved, normalized to [-1, 1]
};

// Read a PCM16 RIFF/WAVE file (mono or stereo, any sample rate).
bool readWavFile(const std::string& path, WavPcm* out, std::string* error = nullptr);

} // namespace tefconsole::audio
