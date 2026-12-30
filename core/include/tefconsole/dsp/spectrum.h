#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace tefconsole::dsp {

// Radix-2 in-place FFT. Size must be a power of two.
void fft(std::vector<std::complex<float>>& data, bool inverse = false);

struct SpectrumSnapshot {
    int fft_size = 0;
    float sample_rate = 48000.0f;
    bool iq_mode = false;
    float min_freq_hz = 0.0f;
    float max_freq_hz = 24000.0f;
    std::vector<float> frequencies_hz;
    std::vector<float> bins_db;
    std::vector<float> waterfall_db; // rows * bins, oldest row first
    std::vector<uint64_t> waterfall_times_ms; // UTC epoch ms per row, oldest first
    int waterfall_rows = 0;
    int waterfall_cols = 0;
    uint64_t frames_analyzed = 0;
    float peak_db = 0.0f;
    float peak_freq_hz = 0.0f;
};

struct SpectrumConfig {
    int fft_size = 2048;
    float sample_rate = 48000.0f;
    int waterfall_rows = 64;
    float min_db = -110.0f;
    float max_db = 0.0f;
};

// Mono spectrum analyzer + waterfall history. Safe to call process() from the
// audio thread and snapshot() from the UI thread.
class SpectrumAnalyzer {
public:
    explicit SpectrumAnalyzer(SpectrumConfig config = {});

    void configure(const SpectrumConfig& config);
    void setSampleRate(float sample_rate);
    void process(const float* mono, size_t count);
    // Process interleaved stereo IQ (Left=I, Right=Q) with complex FFT + Hann window + FFTShift
    // spanning +/-20 kHz (40 kHz total bandwidth at 48 kHz sample rate).
    void processComplexIq(const float* stereo_interleaved, size_t frames,
                          bool swap_iq = false, bool dc_remove = true);
    void clear();

    SpectrumSnapshot snapshot() const;

    static float rmsDbfs(const float* stereo_interleaved, size_t frames);
    static float rmsDbfsMono(const float* mono, size_t count);

private:
    mutable std::mutex mutex_;
    SpectrumConfig config_;
    bool iq_mode_ = false;
    float min_freq_hz_ = 0.0f;
    float max_freq_hz_ = 24000.0f;
    std::vector<float> input_ring_;
    std::vector<std::complex<float>> iq_ring_;
    size_t ring_fill_ = 0;
    size_t ring_write_ = 0;
    size_t hop_counter_ = 0;
    std::vector<std::complex<float>> work_;
    std::vector<float> window_;
    std::vector<float> frequencies_;
    std::vector<float> latest_bins_;
    std::deque<std::vector<float>> waterfall_;
    std::deque<uint64_t> waterfall_times_ms_;
    uint64_t frames_analyzed_ = 0;
    float peak_db_ = 0.0f;
    float peak_freq_hz_ = 0.0f;
    bool has_frame_ = false;

    void rebuildWindow();
    void rebuildFrequenciesLocked();
    void analyzeCurrentWindow();
    void analyzeCurrentIqWindow(bool dc_remove);
};

} // namespace tefconsole::dsp
