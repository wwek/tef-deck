#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

namespace tefdeck::dsp {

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
    // DSP Ring IQ display SNR relative to adaptive noise floor (same length as bins_db).
    std::vector<float> snr_bins_db;
    float noise_floor_db = -120.0f;
    float snr_min_db = 1.5f;
    float snr_max_db = 36.0f;
    std::vector<float> waterfall_db; // rows * bins, oldest row first
    // DSP Ring IQ waterfall display SNR rows (rows * bins, oldest first).
    std::vector<float> waterfall_snr_db;
    std::vector<uint64_t> waterfall_times_ms; // UTC epoch ms per row, oldest first
    int waterfall_rows = 0;
    int waterfall_cols = 0;
    uint64_t frames_analyzed = 0;
    float peak_db = 0.0f;
    float peak_freq_hz = 0.0f;
    float auto_min_db = -100.0f;
    float auto_max_db = -20.0f;
    // DSP Ring IQ block source metadata (false for audio/40 kHz IQ paths).
    bool dsp_ring_iq = false;
    double center_hz = 0.0;
    bool inverted = false;
    // One flag per waterfall row (oldest first): 1 = inter-block gap row.
    std::vector<uint8_t> waterfall_gap_flags;
    // DSP Ring IQ 512-point 4x zero-padded detail FFT (128 pairs input) and
    // ESP32-parity 501-point (+-20 kHz, 80 Hz step) normalized profile/waterfall.
    int fft_detail_size = 0;
    int fft_pairs = 0;
    int profile_points = 0;
    float profile_min_freq_hz = -20000.0f;
    float profile_max_freq_hz = 20000.0f;
    float display_peak_db = 7.6f;
    float peak_snr_db = 0.0f;
    std::vector<uint8_t> profile;         // profile_points normalized trace (0..255)
    std::vector<uint8_t> waterfall_norm;  // rows * profile_points (0..255), oldest first
};

struct OscilloscopeSnapshot {
    float sample_rate = 48000.0f;
    float window_ms = 20.0f;
    float gain = 1.0f;
    bool triggered = false;
    float peak_amplitude = 0.0f;
    float rms_amplitude = 0.0f;
    std::vector<float> samples;
};

struct WaterfallAutoScaleConfig {
    bool enabled = true;
    float fixed_min_db = -100.0f;
    float fixed_max_db = -20.0f;
    float min_span_db = 24.0f;
    float floor_margin_db = 3.0f;
    float ceil_margin_db = 4.0f;
    float alpha_expand = 0.25f;
    float alpha_decay = 0.06f;
    float hard_min_db = -130.0f;
    float hard_max_db = 10.0f;
};

// Asymmetric EMA waterfall dynamic-range tracker (fast attack, slow decay to
// prevent flicker) with instant switch back to manual fixed dB bounds.
class WaterfallAutoScale {
public:
    explicit WaterfallAutoScale(WaterfallAutoScaleConfig config = {});

    void configure(const WaterfallAutoScaleConfig& config);
    void setEnabled(bool enabled);
    bool enabled() const { return config_.enabled; }
    void setFixedRange(float min_db, float max_db);
    void reset();
    void update(const float* bins_db, size_t count);

    float minDb() const;
    float maxDb() const;
    bool initialized() const { return initialized_; }

private:
    WaterfallAutoScaleConfig config_;
    bool initialized_ = false;
    float smoothed_min_db_ = -100.0f;
    float smoothed_max_db_ = -20.0f;
    std::vector<float> scratch_;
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
    // spanning +/-Fs/2 (e.g. +/-24 kHz at 48 kHz sample rate).
    // dc_remove subtracts the window mean (0 Hz bin); off by default so near-DC
    // DSP memory IQ carriers remain visible in the waterfall.
    void processComplexIq(const float* stereo_interleaved, size_t frames,
                          bool swap_iq = false, bool dc_remove = false);
    // Feed demodulated mono audio into the oscilloscope ring buffer without running
    // mono FFT (used in 40 kHz IQ mode where FFT runs on complex IQ samples).
    void pushOscilloscopeAudio(const float* mono, size_t count);
    void clear();

    SpectrumSnapshot snapshot() const;
    // Thread-safe rising-edge zero-crossing triggered waveform snapshot sharing
    // the existing audio ring buffer (zero extra capture thread).
    OscilloscopeSnapshot oscilloscopeSnapshot(float window_ms = 20.0f, float gain = 1.0f,
                                              size_t max_points = 512) const;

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
    std::vector<float> scope_ring_;
    size_t scope_fill_ = 0;
    size_t scope_write_ = 0;
    WaterfallAutoScale auto_scale_;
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

} // namespace tefdeck::dsp
