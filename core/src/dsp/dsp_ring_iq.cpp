#include "tefdeck/dsp/dsp_ring_iq.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>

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

constexpr int kDetailBins = 512;
constexpr int kProfilePoints = 501;
constexpr int kProfilePitchHz = 80;
constexpr int kScopeSpanHz = 40000;

float clampf(float v, float lo, float hi)
{
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

int gridIdx(int32_t hz)
{
    return static_cast<int>((hz + (hz < 0 ? -kProfilePitchHz / 2 : kProfilePitchHz / 2)) /
                            kProfilePitchHz);
}

// 35% quantile of the half-dB spectrum within |f| in [start_hz, end_hz).
float floorAtSpec(const uint8_t* spec, float hz_per_bin, int start_hz, int end_hz)
{
    uint16_t hist[128] = {0};
    int n = 0;
    constexpr int half = kDetailBins / 2;
    for (int k = 0; k < kDetailBins; ++k) {
        const float hz = std::fabs(static_cast<float>(k - half)) * hz_per_bin;
        if (hz >= static_cast<float>(start_hz) && hz < static_cast<float>(end_hz)) {
            ++hist[spec[k] >> 1];
            ++n;
        }
    }
    if (n == 0) {
        return 0.0f;
    }
    float target = static_cast<float>(n) * 0.35f;
    for (int i = 0; i < 128; ++i) {
        if (target < static_cast<float>(hist[i]) && hist[i] > 0U) {
            return static_cast<float>(i) - 0.25f + target / static_cast<float>(hist[i]);
        }
        target -= static_cast<float>(hist[i]);
    }
    return 0.0f;
}

// Forward radix-2 complex FFT (unnormalized), bit-identical to iq_fft_complex.
void iqFftComplex(float* re, float* im, int n)
{
    for (int i = 1, j = 0; i < n; ++i) {
        int bit = n >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            std::swap(re[i], re[j]);
            std::swap(im[i], im[j]);
        }
    }
    for (int half = 1; half < n; half <<= 1) {
        const float angle = 3.14159265358979323846f / static_cast<float>(half);
        const float step_re = std::cos(angle);
        const float step_im = -std::sin(angle);
        float w_re = 1.0f;
        float w_im = 0.0f;
        for (int k = 0; k < half; ++k) {
            for (int a = k; a < n; a += 2 * half) {
                const int b = a + half;
                const float x = re[b] * w_re - im[b] * w_im;
                const float y = re[b] * w_im + im[b] * w_re;
                re[b] = re[a] - x;
                im[b] = im[a] - y;
                re[a] += x;
                im[a] += y;
            }
            const float next = w_re * step_re - w_im * step_im;
            w_im = w_re * step_im + w_im * step_re;
            w_re = next;
        }
    }
}

// 512-point 4x zero-padded FFT of 128 complex samples + 85% adaptive cosine
// projection / 15% Hann hybrid window, half-dB encoded (255.5 = 0 dBFS).
void iqSpectrumComputeDetail(float* re, float* im, const int16_t* iq, bool inverted,
                             uint8_t* out)
{
    constexpr int M = kDetailBins;
    constexpr int samples = 128;
    constexpr int stride = M / samples;
    for (int i = 0; i < M; ++i) {
        re[i] = (i < samples) ? static_cast<float>(iq[i * 2]) : 0.0f;
        im[i] = (i < samples) ? static_cast<float>(iq[i * 2 + 1]) : 0.0f;
    }
    iqFftComplex(re, im, M);

    const float scale = 32768.0f * static_cast<float>(samples);
    const float unit = 1.0f / (scale * scale);
    for (int k = 0; k < M; ++k) {
        const int left = (k + M - stride) & (M - 1);
        const int right = (k + stride) & (M - 1);
        const float a = re[left] + re[right];
        const float b = im[left] + im[right];
        const float denom = a * a + b * b;
        const float projection = (denom > 0.0f) ? (re[k] * a + im[k] * b) / denom : 0.0f;
        const float taper = clampf(projection, 0.0f, 0.5f);
        const float ir = re[k] - taper * a;
        const float qr = im[k] - taper * b;
        const float hi = re[k] - 0.5f * a;
        const float hq = im[k] - 0.5f * b;
        const float power =
            (0.85f * (ir * ir + qr * qr) + 0.15f * (hi * hi + hq * hq)) * unit;
        const int bin = ((inverted ? M - k : k) + M / 2) & (M - 1);
        if (power >= 1.0f) {
            out[bin] = 255U;
        } else if (power <= 1.9952623e-13f) {
            out[bin] = 1U;
        } else {
            out[bin] = static_cast<uint8_t>(255.5f + 20.0f * std::log10(power));
        }
    }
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
    waterfall_norm_.clear();
    rolloff_ = 0.0f;
    display_peak_db_ = 7.6f;
    peak_snr_db_ = 0.0f;
    has_scope_ = false;
    scope_origin_ = 0;
    scope_center_ = 0;
    scope_twice_rate_ = 0;
    scope_reverse_ = false;
    average_.fill(0.0f);
    levels_.fill(0);
    trail_.fill(0);
    profile_.fill(0);
    detail_bins_.fill(0);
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
                                       const std::vector<uint8_t>& norm_row,
                                       uint64_t time_ms, bool gap)
{
    waterfall_.push_back(row);
    waterfall_snr_.push_back(snr_row);
    waterfall_norm_.push_back(norm_row);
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
        if (!waterfall_norm_.empty()) waterfall_norm_.pop_front();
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
    if (actual < 1 || block.meta.pairs <= 0) {
        ++blocks_skipped_;
        return false;
    }

    // 1) 512-point 4x zero-padded complex FFT of the 128-pair hardware block.
    int16_t iq_raw[256] = {0};
    const int pairs = std::min(actual, 128);
    for (int i = 0; i < pairs; ++i) {
        int16_t vi = 0;
        int16_t vq = 0;
        if (i < static_cast<int>(block.raw.size())) {
            vi = block.raw[static_cast<size_t>(i)].real();
            vq = block.raw[static_cast<size_t>(i)].imag();
        } else {
            const std::complex<float> s = block.iq[static_cast<size_t>(i)];
            const float re_v = std::isfinite(s.real()) ? s.real() * 32768.0f : 0.0f;
            const float im_v = std::isfinite(s.imag()) ? s.imag() * 32768.0f : 0.0f;
            vi = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(re_v)), -32768, 32767));
            vq = static_cast<int16_t>(std::clamp(static_cast<int>(std::lround(im_v)), -32768, 32767));
        }
        iq_raw[i * 2] = vi;
        iq_raw[i * 2 + 1] = vq;
    }
    iqSpectrumComputeDetail(detail_re_.data(), detail_im_.data(), iq_raw,
                            block.meta.inverted, detail_bins_.data());
    uint8_t* spec = detail_bins_.data();

    const uint32_t twice_rate = static_cast<uint32_t>(block.meta.fs_hz) * 2U;
    const float hz_per_bin =
        static_cast<float>(twice_rate) / static_cast<float>(2U * kDetailBins);

    // 2) IF passband roll-off detection and quadratic lift compensation.
    const float mid = floorAtSpec(spec, hz_per_bin, 0, 9000);
    const float rim = floorAtSpec(spec, hz_per_bin, 14000, 19500);
    float depth = clampf((mid - rim) / 9.0f, 0.0f, 1.0f);
    const bool domain = !has_scope_ || scope_twice_rate_ != twice_rate ||
                        scope_reverse_ != block.meta.inverted;
    int32_t cdiff = block.meta.center_hz - scope_center_;
    if (cdiff < 0) cdiff = -cdiff;
    const bool reset = domain || cdiff >= kScopeSpanHz;
    depth = reset ? depth : (depth * 0.1f + rolloff_ * 0.9f);
    rolloff_ = depth;

    constexpr int half_bins = kDetailBins / 2;
    for (int i = 0; i < kDetailBins; ++i) {
        const float t = clampf(
            (std::fabs(static_cast<float>(i - half_bins)) * hz_per_bin - 7300.0f) / 12700.0f,
            0.0f, 1.0f);
        const int corr = static_cast<int>((8.0f * t + 21.0f * t * t) * depth + 0.5f);
        if (spec[i] != 1U) {
            spec[i] = static_cast<uint8_t>(clampf(static_cast<float>(spec[i] + corr), 1.0f, 255.0f));
        }
    }

    // 3) Noise floor over the flattened passband with +3.66 dB complex-Gaussian bias fix.
    const float floor_db = floorAtSpec(spec, hz_per_bin, 0, 17200) + 3.66f;
    floor_db_ = clampf(floor_db - 127.75f, -127.0f, 0.0f);
    has_floor_ = true;
    if (reset) {
        scope_origin_ = block.meta.center_hz;
        display_peak_db_ = 7.6f;
    }

    const int dx =
        reset ? 0
              : (gridIdx(block.meta.center_hz - scope_origin_) -
                 gridIdx(scope_center_ - scope_origin_));

    // Legacy 128-bin view for compatibility (span +-fs/2, ascending frequency).
    frequencies_.clear();
    latest_bins_.clear();
    frequencies_.reserve(static_cast<size_t>(n));
    latest_bins_.reserve(static_cast<size_t>(n));
    const float old_df = static_cast<float>(block.meta.fs_hz) / static_cast<float>(n);
    int best_bin = 0;
    for (int j = 1; j < kDetailBins; ++j) {
        if (spec[j] > spec[best_bin]) {
            best_bin = j;
        }
    }
    for (int k = 0; k < n; ++k) {
        const int j = (k * (kDetailBins / n)) & (kDetailBins - 1);
        const float db = static_cast<float>(spec[j]) * 0.5f - 127.75f;
        frequencies_.push_back(static_cast<float>(k - n / 2) * old_df);
        latest_bins_.push_back(std::clamp(db, config_.min_db, config_.max_db));
    }
    peak_db_ = static_cast<float>(spec[best_bin]) * 0.5f - 127.75f;
    peak_freq_hz_ = static_cast<float>(best_bin - half_bins) * hz_per_bin;
    auto_scale_.update(latest_bins_.data(), latest_bins_.size());

    // 4) 501-point (+-20 kHz, 80 Hz step) interpolation + asymmetric power EMA.
    float high = reset ? 11.0f : 7.6f;
    bool has_level = false;
    float max_level_db = 0.0f;
    for (int k = 0; k < kProfilePoints; ++k) {
        const int x = (dx < 0) ? (kProfilePoints - 1 - k) : k;
        const int prior = x + dx;
        const float bin = static_cast<float>(kDetailBins) * 0.5f +
                          (static_cast<float>(x - kProfilePoints / 2) *
                           static_cast<float>(kProfilePitchHz)) /
                              hz_per_bin;
        const int a = static_cast<int>(bin) & (kDetailBins - 1);
        const int b = (a + 1) & (kDetailBins - 1);
        const float db =
            (static_cast<float>(spec[a]) +
             static_cast<float>(spec[b] - spec[a]) * (bin - std::floor(bin))) *
                0.5f -
            floor_db;
        const float power = std::exp2(db * 0.33219281f);
        const float last =
            (reset || prior < 0 || prior >= kProfilePoints) ? 1.0f : average_[prior];
        const float attack = clampf((power - 12.0f) * 0.04f, 0.0f, 0.39f);
        const float rate = (power > last)    ? (0.078f + attack)
                           : (last > 6.0f)   ? 0.48f
                           : (last > 2.5f && power < 0.5f) ? 0.18f
                                                           : 0.078f;
        const float retained =
            (last > 10.0f * (1.0f + power)) ? (10.0f * (1.0f + power)) : last;
        const float next_power = retained + (power - retained) * rate;
        average_[x] = next_power;
        const float level = std::log2(next_power) * 3.0103f;
        if (!has_level || level > max_level_db) {
            max_level_db = level;
            has_level = true;
        }
        if (level + 1.3f > high) {
            high = level + 1.3f;
        }
        const float detail = clampf(db - level, -4.0f, 4.0f);
        const float mix = clampf((level - 2.4f) * 0.042f, 0.01f, 0.22f);
        profile_[x] = static_cast<uint8_t>(clampf((db + 3.0f) * 2.0f, 0.0f, 24.0f));
        levels_[x] = static_cast<int16_t>((level + mix * detail) * 16.0f);
    }

    peak_snr_db_ = max_level_db;
    display_peak_db_ = (high > display_peak_db_)
                           ? high
                           : (0.72f * display_peak_db_ + 0.28f * high);
    const float hot = clampf(display_peak_db_ * 0.41f, 7.75f, 10.0f);

    // 5) Normalized profile curve + high-sensitivity waterfall row (0..255).
    std::vector<uint8_t> norm_row(static_cast<size_t>(kProfilePoints), 0U);
    for (int k = 0; k < kProfilePoints; ++k) {
        const int x = (dx < 0) ? (kProfilePoints - 1 - k) : k;
        const int prior = x + dx;
        const float level = static_cast<float>(levels_[x]) * (1.0f / 16.0f);
        const float weak = clampf((level - 0.55f) * 0.22f, 0.0f, 1.0f);
        const float db = clampf(0.20f + 0.35f * level, 0.0f, 0.5f) +
                         clampf(level - 0.75f, 0.0f, 128.0f) + weak * 0.85f;
        const float linear = db / (display_peak_db_ + 0.4f);
        const float gain = clampf((display_peak_db_ - 6.5f) * 0.023f, 0.0f, 0.26f);
        const int grain = profile_[x];
        profile_[x] = static_cast<uint8_t>(
            clampf(255.0f * (linear + gain * (weak - linear)) + 0.5f, 0.0f, 255.0f));

        int flanks = 0;
        if (x >= 6 && x + 6 < kProfilePoints) {
            for (int j = -6; j <= 6; j += 3) {
                if (j != 0) {
                    const int v = levels_[x + j];
                    flanks += (v > 48) ? 48 : v;
                }
            }
        }
        const float support = clampf(static_cast<float>(flanks - 78) * (1.0f / 72.0f), 0.0f, 1.0f);
        const float local_level =
            level + support * clampf(0.55f + level * 0.65f, 0.0f, 2.4f);
        const float intensity =
            clampf((local_level - 0.68f) * 2.82f, 0.0f, 8.46f) +
            clampf(local_level - 3.68f, 0.0f, 128.0f) * 6.54f / (hot - 3.68f);
        int target = static_cast<int>(clampf(intensity * 16.0f + 0.5f, 0.0f, 240.0f));
        const int past =
            (reset || prior < 0 || prior >= kProfilePoints) ? 0 : trail_[prior];
        if (target > past + 32 && level < 9.0f) {
            target = past + 32;
        }
        const int decay = (past > 104) ? 2 : (past > 34) ? 6 : 4;
        trail_[x] = static_cast<uint8_t>(
            (target >= past) ? target : ((decay * past + (8 - decay) * target) >> 3));
        const int sparkle = (grain >= 8 && level > -1.0f) ? 1 : 0;
        const int code = (trail_[x] + 8) >> 4;
        int color = code ? code : sparkle;
        if (color > 15) color = 15;
        norm_row[static_cast<size_t>(x)] = static_cast<uint8_t>(color * 17);
    }

    scope_center_ = block.meta.center_hz;
    scope_twice_rate_ = twice_rate;
    scope_reverse_ = block.meta.inverted;
    has_scope_ = true;

    // Legacy 128-bin SNR for old consumers/tests (Q4 dB above noise floor).
    snr_bins_.assign(static_cast<size_t>(n), 0.0f);
    for (int k = 0; k < n; ++k) {
        const float f = static_cast<float>(k - n / 2) * old_df;
        int x = static_cast<int>(std::lround((f + 20000.0f) / static_cast<float>(kProfilePitchHz)));
        x = std::clamp(x, 0, kProfilePoints - 1);
        snr_bins_[static_cast<size_t>(k)] =
            std::clamp(static_cast<float>(levels_[x]) * (1.0f / 16.0f), -12.0f, 80.0f);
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
        const std::vector<uint8_t> gap_norm(static_cast<size_t>(kProfilePoints), 0U);
        for (int i = 0; i < pending_gap_rows; ++i) {
            pushRowLocked(gap_row, gap_snr, gap_norm, row_time_ms, true);
        }
    }
    pushRowLocked(latest_bins_, snr_bins_, norm_row, row_time_ms, false);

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
    out.fft_detail_size = kDetailBins;
    out.fft_pairs = 128;
    out.display_peak_db = display_peak_db_;
    out.peak_snr_db = peak_snr_db_;
    out.profile_points = has_frame_ ? kProfilePoints : 0;
    out.profile_min_freq_hz = -20000.0f;
    out.profile_max_freq_hz = 20000.0f;
    if (has_frame_) {
        out.profile.assign(profile_.begin(), profile_.end());
        out.waterfall_norm.reserve(static_cast<size_t>(waterfall_norm_.size()) *
                                   static_cast<size_t>(kProfilePoints));
        for (const auto& row : waterfall_norm_) {
            out.waterfall_norm.insert(out.waterfall_norm.end(), row.begin(), row.end());
        }
    }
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
