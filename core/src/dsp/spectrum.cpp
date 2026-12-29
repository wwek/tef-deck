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
    work_.assign(static_cast<size_t>(config_.fft_size), {});
    ring_fill_ = 0;
    ring_write_ = 0;
    hop_counter_ = 0;
    frequencies_.resize(static_cast<size_t>(config_.fft_size / 2 + 1));
    for (int i = 0; i <= config_.fft_size / 2; ++i) {
        frequencies_[static_cast<size_t>(i)] =
            static_cast<float>(i) * config_.sample_rate / static_cast<float>(config_.fft_size);
    }
    latest_bins_.assign(static_cast<size_t>(config_.fft_size / 2 + 1), config_.min_db);
    waterfall_.clear();
    waterfall_times_ms_.clear();
    frames_analyzed_ = 0;
    has_frame_ = false;
    peak_db_ = 0.0f;
    peak_freq_hz_ = 0.0f;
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
    for (int i = 0; i <= config_.fft_size / 2; ++i) {
        frequencies_[static_cast<size_t>(i)] =
            static_cast<float>(i) * config_.sample_rate / static_cast<float>(config_.fft_size);
    }
}

void SpectrumAnalyzer::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::fill(input_ring_.begin(), input_ring_.end(), 0.0f);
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
    const size_t n = static_cast<size_t>(config_.fft_size);
    const size_t hop = std::max<size_t>(1, n / 2);
    for (size_t i = 0; i < count; ++i) {
        input_ring_[ring_write_] = mono[i];
        ring_write_ = (ring_write_ + 1) % n;
        if (ring_fill_ < n) {
            ++ring_fill_;
        }
        ++hop_counter_;
        if (ring_fill_ >= n && hop_counter_ >= hop) {
            hop_counter_ = 0;
            analyzeCurrentWindow();
        }
    }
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
