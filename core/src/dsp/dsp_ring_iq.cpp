#include "tefdeck/dsp/dsp_ring_iq.h"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace tefdeck::dsp {
namespace {

constexpr int kMaxPendingSeqs = 16;
constexpr size_t kMaxReadyBlocks = 128;

int hexNibble(char ch)
{
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return 10 + (ch - 'a');
    if (ch >= 'A' && ch <= 'F') return 10 + (ch - 'A');
    return -1;
}

uint64_t nowUtcMs()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

} // namespace

int decodeDspRingIqHex(const std::string& hex, int max_pairs,
                       std::vector<std::complex<int16_t>>* out, bool* ok)
{
    if (out != nullptr) {
        out->clear();
    }
    if (ok != nullptr) {
        *ok = true;
    }
    const size_t limit = max_pairs > 0 ? static_cast<size_t>(max_pairs) : 1024U;
    if (hex.empty()) {
        if (ok != nullptr) *ok = false;
        return 0;
    }
    int decoded = 0;
    size_t pos = 0;
    while (pos + 8U <= hex.size() && static_cast<size_t>(decoded) < limit) {
        int bytes[4] = {0, 0, 0, 0};
        bool valid = true;
        for (int b = 0; b < 4; ++b) {
            const int hi = hexNibble(hex[pos + static_cast<size_t>(b) * 2U]);
            const int lo = hexNibble(hex[pos + static_cast<size_t>(b) * 2U + 1U]);
            if (hi < 0 || lo < 0) {
                valid = false;
                break;
            }
            bytes[b] = (hi << 4) | lo;
        }
        if (!valid) {
            if (ok != nullptr) *ok = false;
            break;
        }
        const uint16_t ui = static_cast<uint16_t>(
            static_cast<uint16_t>(bytes[0]) | (static_cast<uint16_t>(bytes[1]) << 8));
        const uint16_t uq = static_cast<uint16_t>(
            static_cast<uint16_t>(bytes[2]) | (static_cast<uint16_t>(bytes[3]) << 8));
        const int16_t i = static_cast<int16_t>(ui);
        const int16_t q = static_cast<int16_t>(uq);
        if (out != nullptr) {
            out->emplace_back(i, q);
        }
        ++decoded;
        pos += 8U;
    }
    if (pos != hex.size()) {
        // Trailing partial pair / odd nibble means the line was short or malformed.
        if (ok != nullptr && pos < hex.size() && static_cast<size_t>(decoded) < limit) {
            *ok = false;
        }
    }
    return decoded;
}

DspRingIqAssembler::DspRingIqAssembler() = default;

void DspRingIqAssembler::reset()
{
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.clear();
    ready_.clear();
    status_ = DspRingIqStatus {};
}

void DspRingIqAssembler::beginRequest(bool stream, int pairs, int blocks, uint64_t now_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    pending_.clear();
    ready_.clear();
    status_ = DspRingIqStatus {};
    status_.request_pending = true;
    status_.stream_active = stream;
    status_.last_request_stream = stream;
    status_.requested_pairs = pairs;
    status_.requested_blocks = blocks;
    status_.last_update_ms = now_ms;
}

void DspRingIqAssembler::cancelRequest()
{
    std::lock_guard<std::mutex> lock(mutex_);
    status_.request_pending = false;
    status_.stream_active = false;
    pending_.clear();
}

bool DspRingIqAssembler::requestPending() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return status_.request_pending;
}

void DspRingIqAssembler::onMeta(const DspRingIqMeta& meta, uint64_t now_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pending_.find(meta.seq);
    if (it == pending_.end() && pending_.size() >= static_cast<size_t>(kMaxPendingSeqs)) {
        auto oldest = pending_.begin();
        status_.stats.chunks_dropped += oldest->second.chunks.size();
        pending_.erase(oldest);
    }
    PendingBlock& p = pending_[meta.seq];
    p.meta = meta;
    p.has_meta = true;
    if (p.first_ms == 0) {
        p.first_ms = now_ms;
    }
    status_.has_meta = true;
    status_.last_meta = meta;
    status_.last_update_ms = now_ms;
}

void DspRingIqAssembler::onData(uint32_t seq, int chunk_idx, const std::string& hex,
                                uint64_t now_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (chunk_idx < 0 || chunk_idx > 255) {
        ++status_.stats.chunks_dropped;
        status_.last_update_ms = now_ms;
        return;
    }
    auto it = pending_.find(seq);
    if (it == pending_.end()) {
        if (pending_.size() >= static_cast<size_t>(kMaxPendingSeqs)) {
            auto oldest = pending_.begin();
            status_.stats.chunks_dropped += oldest->second.chunks.size();
            pending_.erase(oldest);
        }
        PendingBlock fresh;
        fresh.first_ms = now_ms;
        it = pending_.emplace(seq, std::move(fresh)).first;
        // Data can arrive before its meta line; keep buffered until END.
        ++status_.stats.orphan_chunks;
    }
    PendingBlock& p = it->second;
    if (p.has_meta && p.meta.pairs > 0) {
        const int expected_chunks =
            (std::min(p.meta.pairs, kDspRingIqMaxPairs) + kDspRingIqPairsPerChunk - 1) /
            kDspRingIqPairsPerChunk;
        if (expected_chunks > 0 && chunk_idx >= expected_chunks) {
            ++status_.stats.chunks_dropped;
            status_.last_update_ms = now_ms;
            return;
        }
    }
    if (p.chunks.find(chunk_idx) != p.chunks.end()) {
        ++status_.stats.chunks_dropped;
        status_.last_update_ms = now_ms;
        return;
    }
    if (!p.chunks.empty() && chunk_idx < p.chunks.rbegin()->first) {
        ++status_.stats.out_of_order_chunks;
    }
    std::vector<std::complex<int16_t>> decoded;
    bool ok = false;
    const int count = decodeDspRingIqHex(hex, kDspRingIqPairsPerChunk, &decoded, &ok);
    if (!ok || count <= 0) {
        ++status_.stats.chunks_dropped;
        ++status_.stats.malformed_lines;
        status_.last_update_ms = now_ms;
        return;
    }
    p.chunks.emplace(chunk_idx, std::move(decoded));
    ++status_.stats.chunks_received;
    status_.last_update_ms = now_ms;
}

void DspRingIqAssembler::updateTimingLocked(const DspRingIqBlock& block, uint64_t now_ms)
{
    if (!block.complete) {
        return;
    }
    DspRingIqStats& st = status_.stats;
    const double sample_ms =
        (block.meta.pairs > 0 && block.meta.fs_hz > 0)
            ? 1000.0 * static_cast<double>(block.meta.pairs) /
                  static_cast<double>(block.meta.fs_hz)
            : 0.0;
    if (block.meta.stream) {
        if (st.has_last_t_ms) {
            const int delta = block.meta.t_ms - st.last_t_ms;
            if (delta >= 0) {
                const double period = static_cast<double>(delta);
                st.last_period_ms = period;
                ++st.period_samples;
                st.avg_period_ms +=
                    (period - st.avg_period_ms) / static_cast<double>(st.period_samples);
                const double gap = std::max(0.0, period - sample_ms);
                st.last_gap_ms = gap;
                st.last_sample_ms = sample_ms;
                st.avg_gap_ms +=
                    (gap - st.avg_gap_ms) / static_cast<double>(st.period_samples);
            }
        }
        st.last_t_ms = block.meta.t_ms;
        st.has_last_t_ms = true;
    }
    if (now_ms > 0) {
        if (st.has_last_arrival_ms && now_ms >= st.last_arrival_ms) {
            const double period = static_cast<double>(now_ms - st.last_arrival_ms);
            st.last_arrival_period_ms = period;
            ++st.arrival_samples;
            st.avg_arrival_period_ms +=
                (period - st.avg_arrival_period_ms) / static_cast<double>(st.arrival_samples);
        }
        st.last_arrival_ms = now_ms;
        st.has_last_arrival_ms = true;
    }
}

void DspRingIqAssembler::onEnd(uint32_t seq, uint64_t now_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = pending_.find(seq);
    if (it == pending_.end()) {
        ++status_.stats.chunks_dropped;
        status_.last_update_ms = now_ms;
        return;
    }
    PendingBlock p = std::move(it->second);
    pending_.erase(it);

    DspRingIqBlock block;
    block.meta = p.meta;
    block.arrival_ms = now_ms;
    block.expected_pairs = p.has_meta ? p.meta.pairs : 0;
    block.expected_chunks =
        block.expected_pairs > 0
            ? (std::min(block.expected_pairs, kDspRingIqMaxPairs) +
               kDspRingIqPairsPerChunk - 1) / kDspRingIqPairsPerChunk
            : 0;
    const int max_pairs =
        block.expected_pairs > 0 ? std::min(block.expected_pairs, kDspRingIqMaxPairs)
                                 : kDspRingIqMaxPairs;

    bool all_expected_present = p.has_meta && block.expected_chunks > 0;
    if (all_expected_present) {
        for (int ci = 0; ci < block.expected_chunks; ++ci) {
            if (p.chunks.find(ci) == p.chunks.end()) {
                all_expected_present = false;
                break;
            }
        }
        for (int ci = 0; ci < block.expected_chunks && static_cast<int>(block.raw.size()) < max_pairs;
             ++ci) {
            auto cit = p.chunks.find(ci);
            if (cit == p.chunks.end()) {
                continue;
            }
            for (const auto& sample : cit->second) {
                if (static_cast<int>(block.raw.size()) >= max_pairs) {
                    break;
                }
                block.raw.push_back(sample);
                block.iq.emplace_back(static_cast<float>(sample.real()) / 32768.0f,
                                      static_cast<float>(sample.imag()) / 32768.0f);
            }
        }
    } else if (!p.chunks.empty()) {
        for (const auto& entry : p.chunks) {
            for (const auto& sample : entry.second) {
                if (static_cast<int>(block.raw.size()) >= max_pairs) {
                    break;
                }
                block.raw.push_back(sample);
                block.iq.emplace_back(static_cast<float>(sample.real()) / 32768.0f,
                                      static_cast<float>(sample.imag()) / 32768.0f);
            }
            if (static_cast<int>(block.raw.size()) >= max_pairs) {
                break;
            }
        }
    }
    block.chunks_received = static_cast<int>(p.chunks.size());
    block.complete = p.has_meta && block.meta.valid() && block.expected_chunks > 0 &&
                     all_expected_present && block.chunks_received >= block.expected_chunks &&
                     static_cast<int>(block.raw.size()) == block.expected_pairs;
    block.short_block = !block.complete;

    if (!status_.stats.has_last_seq) {
        status_.stats.has_last_seq = true;
        status_.stats.last_seq = seq;
    } else if (seq > status_.stats.last_seq) {
        status_.stats.seq_gaps += static_cast<uint64_t>(seq - status_.stats.last_seq - 1);
        status_.stats.last_seq = seq;
    }

    if (block.complete) {
        ++status_.stats.blocks_completed;
    } else {
        ++status_.stats.blocks_short;
    }
    updateTimingLocked(block, now_ms);

    status_.has_meta = status_.has_meta || p.has_meta;
    if (p.has_meta) {
        status_.last_meta = block.meta;
    }
    status_.has_last_block = true;
    status_.last_block_meta = block.meta;
    status_.last_block_samples = static_cast<int>(block.raw.size());
    status_.last_block_chunks = block.chunks_received;
    status_.last_block_complete = block.complete;
    status_.last_update_ms = now_ms;

    ready_.push_back(std::move(block));
    while (ready_.size() > kMaxReadyBlocks) {
        ready_.pop_front();
        ++status_.stats.chunks_dropped;
    }
}

void DspRingIqAssembler::onStreamEnd(const DspRingIqStreamSummary& summary, uint64_t now_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    status_.last_summary = summary;
    status_.last_summary.valid = true;
    status_.has_summary = true;
    status_.request_pending = false;
    status_.stream_active = false;
    status_.last_update_ms = now_ms;
}

void DspRingIqAssembler::onError(const std::string& code, const std::string& detail,
                                 uint64_t now_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    status_.last_error_code = code;
    status_.last_error_detail = detail;
    status_.request_pending = false;
    status_.stream_active = false;
    pending_.clear();
    status_.last_update_ms = now_ms;
}

void DspRingIqAssembler::noteMalformedLine(uint64_t now_ms)
{
    std::lock_guard<std::mutex> lock(mutex_);
    ++status_.stats.malformed_lines;
    status_.last_update_ms = now_ms;
}

std::vector<DspRingIqBlock> DspRingIqAssembler::takeBlocks()
{
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<DspRingIqBlock> out;
    out.reserve(ready_.size());
    while (!ready_.empty()) {
        out.push_back(std::move(ready_.front()));
        ready_.pop_front();
    }
    return out;
}

DspRingIqStatus DspRingIqAssembler::status() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return status_;
}

DspRingIqSpectrum::DspRingIqSpectrum(DspRingIqSpectrumConfig config)
{
    configure(config);
}

void DspRingIqSpectrum::configure(const DspRingIqSpectrumConfig& config)
{
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = config;
    if (config_.waterfall_rows < 1) {
        config_.waterfall_rows = 1;
    }
    if (!std::isfinite(config_.min_db)) config_.min_db = -110.0f;
    if (!std::isfinite(config_.max_db)) config_.max_db = 0.0f;
    if (config_.max_db <= config_.min_db) config_.max_db = config_.min_db + 40.0f;
    if (!std::isfinite(config_.snr_min_db)) config_.snr_min_db = 1.5f;
    if (!std::isfinite(config_.snr_max_db)) config_.snr_max_db = 36.0f;
    if (config_.snr_max_db <= config_.snr_min_db + 6.0f) {
        config_.snr_max_db = config_.snr_min_db + 34.5f;
    }
    if (!std::isfinite(config_.display_alpha)) config_.display_alpha = 0.13f;
    if (!std::isfinite(config_.floor_alpha)) config_.floor_alpha = 0.06f;
    if (!std::isfinite(config_.floor_percentile)) config_.floor_percentile = 0.32f;
    config_.display_alpha = std::clamp(config_.display_alpha, 0.05f, 1.0f);
    config_.floor_alpha = std::clamp(config_.floor_alpha, 0.01f, 1.0f);
    config_.floor_percentile = std::clamp(config_.floor_percentile, 0.10f, 0.60f);
    WaterfallAutoScaleConfig acfg;
    acfg.enabled = true;
    acfg.fixed_min_db = config_.min_db;
    acfg.fixed_max_db = config_.max_db;
    auto_scale_.configure(acfg);
    auto_scale_.reset();
}

void DspRingIqSpectrum::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    has_frame_ = false;
    has_meta_ = false;
    meta_ = DspRingIqMeta {};
    frequencies_.clear();
    latest_bins_.clear();
    smoothed_power_.clear();
    snr_bins_.clear();
    waterfall_.clear();
    waterfall_snr_.clear();
    floor_db_ = -120.0f;
    has_floor_ = false;
    waterfall_times_ms_.clear();
    waterfall_gap_flags_.clear();
    auto_scale_.reset();
    blocks_analyzed_ = 0;
    blocks_skipped_ = 0;
    peak_db_ = 0.0f;
    peak_freq_hz_ = 0.0f;
    has_prev_block_ = false;
    prev_meta_ = DspRingIqMeta {};
    prev_arrival_ms_ = 0;
    prev_sample_ms_ = 0.0;
    last_period_ms_ = 0.0;
    avg_period_ms_ = 0.0;
    period_samples_ = 0;
    last_gap_ms_ = 0.0;
    avg_gap_ms_ = 0.0;
    gap_samples_ = 0;
    has_prev_arrival_ = false;
    last_arrival_period_ms_ = 0.0;
    avg_arrival_period_ms_ = 0.0;
    arrival_samples_ = 0;
    data_rows_ = 0;
    gap_rows_ = 0;
}

void DspRingIqSpectrum::pushRowLocked(const std::vector<float>& row,
                                       const std::vector<float>& snr_row,
                                       uint64_t time_ms, bool gap)
{
    waterfall_.push_back(row);
    waterfall_snr_.push_back(snr_row);
    waterfall_times_ms_.push_back(time_ms);
    waterfall_gap_flags_.push_back(gap ? 1 : 0);
    if (gap) {
        ++gap_rows_;
    } else {
        ++data_rows_;
    }
    trimWaterfallLocked();
}

void DspRingIqSpectrum::trimWaterfallLocked()
{
    while (static_cast<int>(waterfall_.size()) > config_.waterfall_rows) {
        if (!waterfall_gap_flags_.empty()) {
            if (waterfall_gap_flags_.front() != 0) {
                if (gap_rows_ > 0) --gap_rows_;
            } else {
                if (data_rows_ > 0) --data_rows_;
            }
        }
        waterfall_.pop_front();
        if (!waterfall_snr_.empty()) waterfall_snr_.pop_front();
        if (!waterfall_times_ms_.empty()) waterfall_times_ms_.pop_front();
        if (!waterfall_gap_flags_.empty()) waterfall_gap_flags_.pop_front();
    }
}

bool DspRingIqSpectrum::processBlock(const DspRingIqBlock& block, uint64_t arrival_ms)
{
    if (!block.complete || block.meta.pairs <= 0 || block.meta.fs_hz <= 0 || block.iq.empty()) {
        std::lock_guard<std::mutex> lock(mutex_);
        ++blocks_skipped_;
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const int n = kDspRingIqFftSize;
    const int actual = std::min(static_cast<int>(block.iq.size()), n);
    if (actual < 1) {
        ++blocks_skipped_;
        return false;
    }
    std::vector<std::complex<float>> work(static_cast<size_t>(n),
                                          std::complex<float>(0.0f, 0.0f));
    if (actual == 1) {
        work[0] = block.iq[0];
    } else {
        const float denom = static_cast<float>(actual - 1);
        for (int i = 0; i < actual; ++i) {
            const float w = 0.5f * (1.0f - std::cos(2.0f * 3.14159265358979323846f *
                                                    static_cast<float>(i) / denom));
            const std::complex<float> s = block.iq[static_cast<size_t>(i)];
            work[static_cast<size_t>(i)] =
                std::complex<float>(std::isfinite(s.real()) ? s.real() * w : 0.0f,
                                    std::isfinite(s.imag()) ? s.imag() * w : 0.0f);
        }
    }
    fft(work, false);

    const float norm = 2.0f / static_cast<float>(actual);
    const float df = static_cast<float>(block.meta.fs_hz) / static_cast<float>(n);
    frequencies_.clear();
    latest_bins_.clear();
    frequencies_.reserve(static_cast<size_t>(n));
    latest_bins_.reserve(static_cast<size_t>(n));
    float max_db = config_.min_db;
    float max_freq = 0.0f;
    for (int k = -n / 2; k < n / 2; ++k) {
        const int raw_k = block.meta.inverted ? -k : k;
        const int fft_idx = ((raw_k % n) + n) % n;
        const float mag = std::abs(work[static_cast<size_t>(fft_idx)]) * norm;
        const float db = 20.0f * std::log10(std::max(mag, 1e-7f));
        const float f = static_cast<float>(k) * df;
        frequencies_.push_back(f);
        latest_bins_.push_back(std::clamp(db, config_.min_db, config_.max_db));
        if (db > max_db) {
            max_db = db;
            max_freq = f;
        }
    }
    peak_db_ = max_db;
    peak_freq_hz_ = max_freq;
    auto_scale_.update(latest_bins_.data(), latest_bins_.size());

    // Adaptive noise floor: low percentile with slow EMA to resist strong carriers/jitter.
    {
        std::vector<float> sorted = latest_bins_;
        std::sort(sorted.begin(), sorted.end());
        const size_t n_bins = sorted.size();
        const float pos = config_.floor_percentile * static_cast<float>(n_bins - 1U);
        const size_t lo = static_cast<size_t>(pos);
        const size_t hi = std::min(n_bins - 1U, lo + 1U);
        const float frac = pos - static_cast<float>(lo);
        const float target_floor = sorted[lo] + (sorted[hi] - sorted[lo]) * frac;
        floor_db_ = has_floor_ ? (floor_db_ + config_.floor_alpha * (target_floor - floor_db_))
                               : target_floor;
        has_floor_ = true;
    }

    // Inter-frame power EMA smoothing: flatten short-window jitter while keeping carriers.
    const bool had_smoothed = smoothed_power_.size() == latest_bins_.size();
    if (!had_smoothed) {
        smoothed_power_.assign(latest_bins_.size(), 0.0f);
    }
    snr_bins_.assign(latest_bins_.size(), 0.0f);
    for (size_t i = 0; i < latest_bins_.size(); ++i) {
        const float raw_power = std::pow(10.0f, latest_bins_[i] / 10.0f);
        smoothed_power_[i] = had_smoothed
                                 ? (smoothed_power_[i] +
                                    config_.display_alpha * (raw_power - smoothed_power_[i]))
                                 : raw_power;
        const float smooth_db = 10.0f * std::log10(std::max(smoothed_power_[i], 1e-20f));
        snr_bins_[i] = std::clamp(smooth_db - floor_db_, -12.0f, 80.0f);
    }

    const double sample_ms =
        1000.0 * static_cast<double>(block.meta.pairs) / static_cast<double>(block.meta.fs_hz);
    int pending_gap_rows = 0;
    if (has_prev_block_ && block.meta.stream && prev_meta_.stream &&
        block.meta.t_ms > prev_meta_.t_ms) {
        const double period = static_cast<double>(block.meta.t_ms - prev_meta_.t_ms);
        last_period_ms_ = period;
        ++period_samples_;
        avg_period_ms_ +=
            (period - avg_period_ms_) / static_cast<double>(period_samples_);
        const double gap = std::max(0.0, period - sample_ms);
        last_gap_ms_ = gap;
        if (gap > 0.0 && sample_ms > 0.0) {
            ++gap_samples_;
            avg_gap_ms_ += (gap - avg_gap_ms_) / static_cast<double>(gap_samples_);
            pending_gap_rows =
                std::max(1, static_cast<int>(std::llround(gap / sample_ms)));
            if (config_.waterfall_rows > 1) {
                pending_gap_rows =
                    std::min(pending_gap_rows, config_.waterfall_rows - 1);
            } else {
                pending_gap_rows = 0;
            }
        }
    }
    if (arrival_ms > 0) {
        if (has_prev_arrival_ && arrival_ms >= prev_arrival_ms_) {
            const double period = static_cast<double>(arrival_ms - prev_arrival_ms_);
            last_arrival_period_ms_ = period;
            ++arrival_samples_;
            avg_arrival_period_ms_ +=
                (period - avg_arrival_period_ms_) / static_cast<double>(arrival_samples_);
        }
        prev_arrival_ms_ = arrival_ms;
        has_prev_arrival_ = true;
    }

    const uint64_t row_time_ms = arrival_ms > 0 ? arrival_ms : nowUtcMs();
    if (pending_gap_rows > 0) {
        const std::vector<float> gap_row(static_cast<size_t>(n), config_.min_db);
        const std::vector<float> gap_snr(static_cast<size_t>(n), -12.0f);
        for (int i = 0; i < pending_gap_rows; ++i) {
            pushRowLocked(gap_row, gap_snr, row_time_ms, true);
        }
    }
    pushRowLocked(latest_bins_, snr_bins_, row_time_ms, false);

    meta_ = block.meta;
    has_meta_ = true;
    has_frame_ = true;
    has_prev_block_ = true;
    prev_meta_ = block.meta;
    prev_sample_ms_ = sample_ms;
    ++blocks_analyzed_;
    return true;
}

SpectrumSnapshot DspRingIqSpectrum::buildSpectrumLocked() const
{
    SpectrumSnapshot out;
    out.fft_size = kDspRingIqFftSize;
    out.sample_rate = meta_.fs_hz > 0 ? static_cast<float>(meta_.fs_hz) : 48000.0f;
    out.iq_mode = has_frame_;
    out.dsp_ring_iq = true;
    out.center_hz = static_cast<double>(meta_.center_hz);
    out.inverted = meta_.inverted;
    out.frequencies_hz = frequencies_;
    out.bins_db = latest_bins_;
    out.snr_bins_db = snr_bins_;
    out.noise_floor_db = floor_db_;
    out.snr_min_db = config_.snr_min_db;
    out.snr_max_db = config_.snr_max_db;
    if (!frequencies_.empty()) {
        out.min_freq_hz = frequencies_.front();
        out.max_freq_hz = frequencies_.back();
    } else {
        const float half = out.sample_rate * 0.5f;
        out.min_freq_hz = -half;
        out.max_freq_hz = half;
    }
    out.waterfall_rows = static_cast<int>(waterfall_.size());
    out.waterfall_cols = has_frame_ ? kDspRingIqFftSize : 0;
    out.waterfall_db.reserve(static_cast<size_t>(out.waterfall_rows) *
                             static_cast<size_t>(out.waterfall_cols));
    for (const auto& row : waterfall_) {
        out.waterfall_db.insert(out.waterfall_db.end(), row.begin(), row.end());
    }
    out.waterfall_snr_db.reserve(static_cast<size_t>(waterfall_snr_.size()) *
                                 static_cast<size_t>(out.waterfall_cols));
    for (const auto& row : waterfall_snr_) {
        out.waterfall_snr_db.insert(out.waterfall_snr_db.end(), row.begin(), row.end());
    }
    out.waterfall_times_ms.assign(waterfall_times_ms_.begin(), waterfall_times_ms_.end());
    out.waterfall_gap_flags.assign(waterfall_gap_flags_.begin(), waterfall_gap_flags_.end());
    out.frames_analyzed = blocks_analyzed_;
    out.peak_db = peak_db_;
    out.peak_freq_hz = has_frame_ ? peak_freq_hz_ : 0.0f;
    out.auto_min_db = auto_scale_.minDb();
    out.auto_max_db = auto_scale_.maxDb();
    return out;
}

DspRingIqSpectrumSnapshot DspRingIqSpectrum::snapshot() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    DspRingIqSpectrumSnapshot out;
    out.spectrum = buildSpectrumLocked();
    out.meta = meta_;
    out.has_meta = has_meta_;
    out.has_block = has_frame_;
    out.data_rows = data_rows_;
    out.gap_rows = gap_rows_;
    out.sample_ms = (meta_.pairs > 0 && meta_.fs_hz > 0)
                        ? 1000.0 * static_cast<double>(meta_.pairs) /
                              static_cast<double>(meta_.fs_hz)
                        : prev_sample_ms_;
    out.last_period_ms = last_period_ms_;
    out.avg_period_ms = avg_period_ms_;
    out.last_gap_ms = last_gap_ms_;
    out.avg_gap_ms = avg_gap_ms_;
    out.last_arrival_period_ms = last_arrival_period_ms_;
    out.blocks_analyzed = blocks_analyzed_;
    out.blocks_skipped = blocks_skipped_;
    return out;
}

SpectrumSnapshot DspRingIqSpectrum::spectrumSnapshot() const
{
    return snapshot().spectrum;
}

} // namespace tefdeck::dsp
