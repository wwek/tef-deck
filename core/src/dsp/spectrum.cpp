#include "tefconsole/dsp/spectrum.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace tefconsole::dsp {
namespace {

constexpr float kPi = 3.14159265358979323846f;

bool isPowerOfTwo(int n)
{
    return n > 0 && (n & (n - 1)) == 0;
}

} // namespace

void fft(std::vector<std::complex<float>>& data, bool inverse)
{
    const size_t n = data.size();
    if (n <= 1 || !isPowerOfTwo(static_cast<int>(n))) {
        return;
    }
    // Bit-reversal permutation.
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(data[i], data[j]);
        }
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const float angle = 2.0f * kPi / static_cast<float>(len) * (inverse ? 1.0f : -1.0f);
        const std::complex<float> wlen(std::cos(angle), std::sin(angle));
        for (size_t i = 0; i < n; i += len) {
            std::complex<float> w(1.0f, 0.0f);
            for (size_t j = 0; j < len / 2; ++j) {
                auto u = data[i + j];
                auto v = data[i + j + len / 2] * w;
                data[i + j] = u + v;
                data[i + j + len / 2] = u - v;
                w *= wlen;
            }
        }
    }
    if (inverse) {
        for (auto& value : data) {
            value /= static_cast<float>(n);
        }
    }
}

WaterfallAutoScale::WaterfallAutoScale(WaterfallAutoScaleConfig config)
{
    configure(config);
}

void WaterfallAutoScale::configure(const WaterfallAutoScaleConfig& config)
{
    config_ = config;
    if (!std::isfinite(config_.hard_min_db)) config_.hard_min_db = -130.0f;
    if (!std::isfinite(config_.hard_max_db)) config_.hard_max_db = 10.0f;
    if (!std::isfinite(config_.min_span_db)) config_.min_span_db = 24.0f;
    if (!std::isfinite(config_.alpha_expand)) config_.alpha_expand = 0.25f;
    if (!std::isfinite(config_.alpha_decay)) config_.alpha_decay = 0.06f;
    if (!std::isfinite(config_.floor_margin_db)) config_.floor_margin_db = 3.0f;
    if (!std::isfinite(config_.ceil_margin_db)) config_.ceil_margin_db = 4.0f;
    config_.hard_max_db = std::max(config_.hard_max_db, config_.hard_min_db + 12.0f);
    const float max_span_db = std::min(120.0f, config_.hard_max_db - config_.hard_min_db);
    config_.min_span_db = std::clamp(config_.min_span_db, 6.0f, max_span_db);
    config_.alpha_expand = std::clamp(config_.alpha_expand, 0.01f, 1.0f);
    config_.alpha_decay = std::clamp(config_.alpha_decay, 0.005f, 1.0f);
    setFixedRange(config_.fixed_min_db, config_.fixed_max_db);
    reset();
}

void WaterfallAutoScale::setEnabled(bool enabled)
{
    config_.enabled = enabled;
}

void WaterfallAutoScale::setFixedRange(float min_db, float max_db)
{
    if (!std::isfinite(min_db)) min_db = -100.0f;
    if (!std::isfinite(max_db)) max_db = -20.0f;
    config_.fixed_min_db = std::clamp(min_db, config_.hard_min_db, config_.hard_max_db - 6.0f);
    config_.fixed_max_db = std::clamp(max_db, config_.fixed_min_db + 6.0f, config_.hard_max_db);
}

void WaterfallAutoScale::reset()
{
    initialized_ = false;
    smoothed_min_db_ = config_.fixed_min_db;
    smoothed_max_db_ = config_.fixed_max_db;
}

void WaterfallAutoScale::update(const float* bins_db, size_t count)
{
    if (bins_db == nullptr || count == 0) {
        return;
    }
    scratch_.clear();
    scratch_.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        const float v = bins_db[i];
        if (std::isfinite(v)) {
            scratch_.push_back(std::clamp(v, config_.hard_min_db, config_.hard_max_db));
        }
    }
    if (scratch_.empty()) {
        return;
    }
    std::sort(scratch_.begin(), scratch_.end());
    const size_t n = scratch_.size();
    const size_t idx_floor = (n * 15U) / 100U; // 15th percentile noise floor
    const size_t idx_ceil = std::min(n - 1U, (n * 98U) / 100U); // 98th percentile signal ceiling
    float target_min = std::clamp(scratch_[idx_floor] - config_.floor_margin_db,
                                  config_.hard_min_db, config_.hard_max_db - config_.min_span_db);
    float target_max = std::clamp(scratch_[idx_ceil] + config_.ceil_margin_db,
                                  target_min + config_.min_span_db, config_.hard_max_db);
    if (target_max - target_min < config_.min_span_db) {
        target_min = std::max(config_.hard_min_db, target_max - config_.min_span_db);
    }

    if (!initialized_) {
        smoothed_min_db_ = target_min;
        smoothed_max_db_ = target_max;
        initialized_ = true;
        return;
    }
    // Asymmetric smoothing: expand rapidly to track bursts/drops, contract slowly to avoid flicker.
    const float alpha_lo = (target_min < smoothed_min_db_) ? config_.alpha_expand : config_.alpha_decay;
    const float alpha_hi = (target_max > smoothed_max_db_) ? config_.alpha_expand : config_.alpha_decay;
    smoothed_min_db_ += alpha_lo * (target_min - smoothed_min_db_);
    smoothed_max_db_ += alpha_hi * (target_max - smoothed_max_db_);
    if (smoothed_max_db_ - smoothed_min_db_ < config_.min_span_db) {
        smoothed_max_db_ = std::min(config_.hard_max_db, smoothed_min_db_ + config_.min_span_db);
    }
}

float WaterfallAutoScale::minDb() const
{
    if (!config_.enabled || !initialized_) {
        return config_.fixed_min_db;
    }
    return smoothed_min_db_;
}

float WaterfallAutoScale::maxDb() const
{
    if (!config_.enabled || !initialized_) {
        return config_.fixed_max_db;
    }
    return smoothed_max_db_;
}

SpectrumAnalyzer::SpectrumAnalyzer(SpectrumConfig config)
    : config_(config)
{
    configure(config_);
}

void SpectrumAnalyzer::configure(const SpectrumConfig& config)
{
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = config;
    if (!isPowerOfTwo(config_.fft_size) || config_.fft_size < 64) {
        config_.fft_size = 2048;
    }
    if (config_.sample_rate < 1000.0f) {
        config_.sample_rate = 48000.0f;
    }
    if (config_.waterfall_rows < 1) {
        config_.waterfall_rows = 1;
    }
    config_.max_db = std::max(config_.max_db, config_.min_db + 1.0f);
    rebuildWindow();
    input_ring_.assign(static_cast<size_t>(config_.fft_size), 0.0f);
    iq_ring_.assign(static_cast<size_t>(config_.fft_size), {});
    scope_ring_.assign(8192U, 0.0f);
    scope_fill_ = 0;
    scope_write_ = 0;
    auto_scale_.reset();
    work_.assign(static_cast<size_t>(config_.fft_size), {});
    ring_fill_ = 0;
    ring_write_ = 0;
    hop_counter_ = 0;
    iq_mode_ = false;
    rebuildFrequenciesLocked();
    latest_bins_.assign(frequencies_.size(), config_.min_db);
    waterfall_.clear();
    waterfall_times_ms_.clear();
    frames_analyzed_ = 0;
    has_frame_ = false;
    peak_db_ = 0.0f;
    peak_freq_hz_ = 0.0f;
}

void SpectrumAnalyzer::rebuildFrequenciesLocked()
{
    const int n = config_.fft_size;
    if (!iq_mode_) {
        frequencies_.resize(static_cast<size_t>(n / 2 + 1));
        for (int i = 0; i <= n / 2; ++i) {
            frequencies_[static_cast<size_t>(i)] =
                static_cast<float>(i) * config_.sample_rate / static_cast<float>(n);
        }
        min_freq_hz_ = 0.0f;
        max_freq_hz_ = config_.sample_rate * 0.5f;
        return;
    }

    // Complex FFTShift spanning the full complex Nyquist range +/-Fs/2
    // (e.g. +/-24 kHz at 48 kHz; +/-20 kHz for the legacy 40 kHz stream).
    const float span_half = config_.sample_rate * 0.5f;
    const float df = config_.sample_rate / static_cast<float>(n);
    frequencies_.clear();
    for (int k = -n / 2; k < n / 2; ++k) {
        const float f = static_cast<float>(k) * df;
        if (f >= -span_half - 1e-3f && f <= span_half + 1e-3f) {
            frequencies_.push_back(f);
        }
    }
    min_freq_hz_ = frequencies_.empty() ? -span_half : frequencies_.front();
    max_freq_hz_ = frequencies_.empty() ? span_half : frequencies_.back();
}

void SpectrumAnalyzer::rebuildWindow()
{
    const size_t size = static_cast<size_t>(config_.fft_size);
    window_.resize(size);
    for (size_t i = 0; i < size; ++i) {
        window_[i] = 0.5f * (1.0f - std::cos(2.0f * kPi * static_cast<float>(i) /
                                              static_cast<float>(size - 1)));
    }
}

void SpectrumAnalyzer::setSampleRate(float sample_rate)
{
    if (sample_rate < 1000.0f) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (std::fabs(config_.sample_rate - sample_rate) < 0.5f) {
        return;
    }
    config_.sample_rate = sample_rate;
    const size_t prev_bins = frequencies_.size();
    rebuildFrequenciesLocked();
    if (frequencies_.size() != prev_bins) {
        latest_bins_.assign(frequencies_.size(), config_.min_db);
        waterfall_.clear();
        waterfall_times_ms_.clear();
    }
}

void SpectrumAnalyzer::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::fill(input_ring_.begin(), input_ring_.end(), 0.0f);
    std::fill(iq_ring_.begin(), iq_ring_.end(), std::complex<float>(0.0f, 0.0f));
    std::fill(scope_ring_.begin(), scope_ring_.end(), 0.0f);
    scope_fill_ = 0;
    scope_write_ = 0;
    auto_scale_.reset();
    ring_fill_ = 0;
    ring_write_ = 0;
    hop_counter_ = 0;
    waterfall_.clear();
    waterfall_times_ms_.clear();
    frames_analyzed_ = 0;
    std::fill(latest_bins_.begin(), latest_bins_.end(), config_.min_db);
    has_frame_ = false;
    peak_db_ = config_.min_db;
    peak_freq_hz_ = 0.0f;
}

void SpectrumAnalyzer::process(const float* mono, size_t count)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (iq_mode_) {
        iq_mode_ = false;
        ring_fill_ = 0;
        ring_write_ = 0;
        hop_counter_ = 0;
        rebuildFrequenciesLocked();
        latest_bins_.assign(frequencies_.size(), config_.min_db);
        waterfall_.clear();
        waterfall_times_ms_.clear();
    }
    const size_t n = static_cast<size_t>(config_.fft_size);
    const size_t hop = std::max<size_t>(1, n / 2);
    const size_t scope_cap = scope_ring_.size();
    for (size_t i = 0; i < count; ++i) {
        const float s = std::isfinite(mono[i]) ? mono[i] : 0.0f;
        input_ring_[ring_write_] = s;
        ring_write_ = (ring_write_ + 1) % n;
        if (ring_fill_ < n) {
            ++ring_fill_;
        }
        if (scope_cap > 0) {
            scope_ring_[scope_write_] = s;
            scope_write_ = (scope_write_ + 1) % scope_cap;
            if (scope_fill_ < scope_cap) {
                ++scope_fill_;
            }
        }
        ++hop_counter_;
        if (ring_fill_ >= n && hop_counter_ >= hop) {
            hop_counter_ = 0;
            analyzeCurrentWindow();
        }
    }
}

void SpectrumAnalyzer::pushOscilloscopeAudio(const float* mono, size_t count)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const size_t scope_cap = scope_ring_.size();
    if (scope_cap == 0) {
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        const float s = std::isfinite(mono[i]) ? mono[i] : 0.0f;
        scope_ring_[scope_write_] = s;
        scope_write_ = (scope_write_ + 1) % scope_cap;
        if (scope_fill_ < scope_cap) {
            ++scope_fill_;
        }
    }
}

void SpectrumAnalyzer::processComplexIq(const float* stereo_interleaved, size_t frames,
                                        bool swap_iq, bool dc_remove)
{
    if (stereo_interleaved == nullptr || frames == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!iq_mode_) {
        iq_mode_ = true;
        ring_fill_ = 0;
        ring_write_ = 0;
        hop_counter_ = 0;
        rebuildFrequenciesLocked();
        latest_bins_.assign(frequencies_.size(), config_.min_db);
        waterfall_.clear();
        waterfall_times_ms_.clear();
    }
    const size_t n = static_cast<size_t>(config_.fft_size);
    const size_t hop = std::max<size_t>(1, n / 2);
    for (size_t i = 0; i < frames; ++i) {
        float re = stereo_interleaved[i * 2U];
        float im = stereo_interleaved[i * 2U + 1U];
        if (!std::isfinite(re)) re = 0.0f;
        if (!std::isfinite(im)) im = 0.0f;
        if (swap_iq) {
            std::swap(re, im);
        }
        iq_ring_[ring_write_] = std::complex<float>(re, im);
        ring_write_ = (ring_write_ + 1) % n;
        if (ring_fill_ < n) {
            ++ring_fill_;
        }
        ++hop_counter_;
        if (ring_fill_ >= n && hop_counter_ >= hop) {
            hop_counter_ = 0;
            analyzeCurrentIqWindow(dc_remove);
        }
    }
}

void SpectrumAnalyzer::analyzeCurrentIqWindow(bool dc_remove)
{
    const size_t n = static_cast<size_t>(config_.fft_size);
    std::complex<float> mean(0.0f, 0.0f);
    if (dc_remove) {
        for (size_t i = 0; i < n; ++i) {
            mean += iq_ring_[i];
        }
        mean /= static_cast<float>(n);
    }
    for (size_t i = 0; i < n; ++i) {
        const size_t idx = (ring_write_ + i) % n;
        work_[i] = (iq_ring_[idx] - mean) * window_[i];
    }
    fft(work_, false);

    // Hann coherent gain = 0.5 -> normalize complex FFT by 2 / N.
    const float norm = 2.0f / static_cast<float>(n);
    const int half = config_.fft_size / 2;
    const float span_half = config_.sample_rate * 0.5f;
    const float df = config_.sample_rate / static_cast<float>(n);

    latest_bins_.clear();
    latest_bins_.reserve(frequencies_.size());
    float max_db = config_.min_db;
    float max_freq = 0.0f;
    for (int k = -half; k < half; ++k) {
        const float f = static_cast<float>(k) * df;
        if (f < -span_half - 1e-3f || f > span_half + 1e-3f) {
            continue;
        }
        const size_t fft_idx = static_cast<size_t>((k + config_.fft_size) % config_.fft_size);
        const float mag = std::abs(work_[fft_idx]) * norm;
        const float db = 20.0f * std::log10(std::max(mag, 1e-7f));
        const float clamped = std::clamp(db, config_.min_db, config_.max_db);
        latest_bins_.push_back(clamped);
        if (db > max_db) {
            max_db = db;
            max_freq = f;
        }
    }
    peak_db_ = max_db;
    peak_freq_hz_ = max_freq;
    auto_scale_.update(latest_bins_.data(), latest_bins_.size());

    waterfall_.push_back(latest_bins_);
    while (static_cast<int>(waterfall_.size()) > config_.waterfall_rows) {
        waterfall_.pop_front();
    }
    const uint64_t now_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
    waterfall_times_ms_.push_back(now_ms);
    while (static_cast<int>(waterfall_times_ms_.size()) > config_.waterfall_rows) {
        waterfall_times_ms_.pop_front();
    }
    ++frames_analyzed_;
    has_frame_ = true;
}

void SpectrumAnalyzer::analyzeCurrentWindow()
{
    const size_t n = static_cast<size_t>(config_.fft_size);
    for (size_t i = 0; i < n; ++i) {
        const size_t idx = (ring_write_ + i) % n;
        work_[i] = std::complex<float>(input_ring_[idx] * window_[i], 0.0f);
    }
    fft(work_, false);

    const size_t bins = n / 2 + 1;
    const float norm = 2.0f / static_cast<float>(n);
    latest_bins_.resize(bins);
    float max_db = config_.min_db;
    float max_freq = 0.0f;
    for (size_t i = 0; i < bins; ++i) {
        float mag = std::abs(work_[i]) * norm;
        if (i == 0 || i == bins - 1) {
            mag *= 0.5f;
        }
        const float db = 20.0f * std::log10(std::max(mag, 1e-7f));
        latest_bins_[i] = std::clamp(db, config_.min_db, config_.max_db);
        if (db > max_db) {
            max_db = db;
            max_freq = frequencies_[i];
        }
    }
    peak_db_ = max_db;
    peak_freq_hz_ = max_freq;
    auto_scale_.update(latest_bins_.data(), latest_bins_.size());

    waterfall_.push_back(latest_bins_);
    while (static_cast<int>(waterfall_.size()) > config_.waterfall_rows) {
        waterfall_.pop_front();
    }
    const uint64_t now_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
    waterfall_times_ms_.push_back(now_ms);
    while (static_cast<int>(waterfall_times_ms_.size()) > config_.waterfall_rows) {
        waterfall_times_ms_.pop_front();
    }
    ++frames_analyzed_;
    has_frame_ = true;
}

SpectrumSnapshot SpectrumAnalyzer::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    SpectrumSnapshot out;
    out.fft_size = config_.fft_size;
    out.sample_rate = config_.sample_rate;
    out.iq_mode = iq_mode_;
    out.min_freq_hz = min_freq_hz_;
    out.max_freq_hz = max_freq_hz_;
    out.frequencies_hz = frequencies_;
    out.bins_db = latest_bins_;
    out.waterfall_rows = static_cast<int>(waterfall_.size());
    out.waterfall_cols = static_cast<int>(latest_bins_.size());
    out.waterfall_db.reserve(static_cast<size_t>(out.waterfall_rows) * static_cast<size_t>(out.waterfall_cols));
    for (const auto& row : waterfall_) {
        out.waterfall_db.insert(out.waterfall_db.end(), row.begin(), row.end());
    }
    out.waterfall_times_ms.assign(waterfall_times_ms_.begin(), waterfall_times_ms_.end());
    out.frames_analyzed = frames_analyzed_;
    out.peak_db = peak_db_;
    out.peak_freq_hz = has_frame_ ? peak_freq_hz_ : 0.0f;
    out.auto_min_db = auto_scale_.minDb();
    out.auto_max_db = auto_scale_.maxDb();
    return out;
}

OscilloscopeSnapshot SpectrumAnalyzer::oscilloscopeSnapshot(float window_ms, float gain,
                                                            size_t max_points) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    OscilloscopeSnapshot out;
    out.sample_rate = config_.sample_rate;
    out.window_ms = std::clamp(std::isfinite(window_ms) ? window_ms : 20.0f, 2.0f, 100.0f);
    out.gain = std::clamp(std::isfinite(gain) ? gain : 1.0f, 0.25f, 16.0f);
    const size_t clamped_pts = std::clamp<size_t>(max_points, 32U, 2048U);
    const size_t cap = scope_ring_.size();
    if (cap == 0 || scope_fill_ < 2U) {
        return out;
    }

    const size_t avail = std::min(scope_fill_, cap);
    const size_t start_oldest = (scope_write_ + cap - avail) % cap;
    auto sampleAt = [&](size_t idx) -> float {
        return scope_ring_[(start_oldest + idx) % cap];
    };

    const size_t desired_samples = std::max<size_t>(
        16U, static_cast<size_t>(std::llround(out.sample_rate * out.window_ms / 1000.0f)));
    const size_t win_samples = std::min(desired_samples, avail);

    // Search for the newest rising-edge zero-crossing with small hysteresis to keep
    // periodic waveforms visually locked without false-triggering on floor noise.
    size_t slice_start = avail - win_samples;
    constexpr float kTriggerHysteresis = 0.002f;
    if (avail > win_samples + 4U) {
        const size_t max_trig = avail - win_samples;
        const size_t min_trig =
            max_trig > win_samples ? (max_trig - win_samples) : 1U;
        for (size_t i = max_trig; i >= min_trig; --i) {
            const float prev = sampleAt(i - 1U);
            const float cur = sampleAt(i);
            if (prev <= 0.0f && cur > 0.0f) {
                float local_peak = cur;
                const size_t look_end = std::min(avail, i + 16U);
                for (size_t k = i + 1U; k < look_end; ++k) {
                    local_peak = std::max(local_peak, sampleAt(k));
                }
                if (local_peak >= kTriggerHysteresis) {
                    slice_start = i;
                    out.triggered = true;
                    break;
                }
            }
            if (i == min_trig) {
                break;
            }
        }
    }

    double sum_sq = 0.0;
    float peak = 0.0f;
    for (size_t i = 0; i < win_samples; ++i) {
        const float s = sampleAt(slice_start + i);
        sum_sq += static_cast<double>(s) * static_cast<double>(s);
        peak = std::max(peak, std::fabs(s));
    }
    out.peak_amplitude = peak;
    out.rms_amplitude = static_cast<float>(std::sqrt(sum_sq / static_cast<double>(win_samples)));

    const size_t out_n = std::min(win_samples, clamped_pts);
    out.samples.resize(out_n);
    if (out_n == win_samples) {
        for (size_t i = 0; i < out_n; ++i) {
            out.samples[i] = std::clamp(sampleAt(slice_start + i) * out.gain, -4.0f, 4.0f);
        }
    } else {
        const double step = static_cast<double>(win_samples - 1U) /
                            static_cast<double>(std::max<size_t>(1U, out_n - 1U));
        for (size_t i = 0; i < out_n; ++i) {
            const size_t src =
                std::min(win_samples - 1U, static_cast<size_t>(std::llround(step * static_cast<double>(i))));
            out.samples[i] = std::clamp(sampleAt(slice_start + src) * out.gain, -4.0f, 4.0f);
        }
    }
    return out;
}

float SpectrumAnalyzer::rmsDbfs(const float* stereo_interleaved, size_t frames)
{
    if (stereo_interleaved == nullptr || frames == 0) {
        return -120.0f;
    }
    double sum = 0.0;
    for (size_t i = 0; i < frames * 2; ++i) {
        const double v = stereo_interleaved[i];
        sum += v * v;
    }
    const double mean = sum / static_cast<double>(frames * 2);
    return static_cast<float>(10.0 * std::log10(std::max(mean, 1e-18)));
}

float SpectrumAnalyzer::rmsDbfsMono(const float* mono, size_t count)
{
    if (mono == nullptr || count == 0) {
        return -120.0f;
    }
    double sum = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const double v = mono[i];
        sum += v * v;
    }
    const double mean = sum / static_cast<double>(count);
    return static_cast<float>(10.0 * std::log10(std::max(mean, 1e-18)));
}

} // namespace tefconsole::dsp
