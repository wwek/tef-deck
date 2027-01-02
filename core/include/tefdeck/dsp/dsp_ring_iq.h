#pragma once

#include "tefdeck/dsp/spectrum.h"

#include <array>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace tefdeck::dsp {

constexpr int kDspRingIqDefaultPairs = 128;
constexpr int kDspRingIqMinPairs = 1;
constexpr int kDspRingIqMaxPairs = 128;
constexpr int kDspRingIqDefaultStreamBlocks = 8;
constexpr int kDspRingIqMaxStreamBlocks = 64;
constexpr int kDspRingIqPairsPerChunk = 16;
constexpr int kDspRingIqFftSize = 128;

struct DspRingIqMeta {
    uint32_t seq = 0;
    std::string tap;
    std::string mode; // "snapshot" or "stream"
    bool stream = false;
    int block = -1;
    int blocks = -1;
    int t_ms = 0;
    int pairs = 0;
    int fs_hz = 0;
    int center_hz = 0;
    bool inverted = false;
    bool valid() const { return pairs > 0 && fs_hz > 0; }
};

struct DspRingIqBlock {
    DspRingIqMeta meta;
    std::vector<std::complex<float>> iq;    // normalized [-1, 1)
    std::vector<std::complex<int16_t>> raw; // little-endian int16 I/Q pairs
    int chunks_received = 0;
    int expected_chunks = 0;
    int expected_pairs = 0;
    bool complete = false;
    bool short_block = false;
    uint64_t arrival_ms = 0;
};

struct DspRingIqStreamSummary {
    bool valid = false;
    int ok = 0;
    int failed = 0;
    int elapsed_ms = 0;
    double avg_block_ms = 0.0;
    int blocks = 0;
};

struct DspRingIqStats {
    uint64_t blocks_completed = 0;
    uint64_t blocks_short = 0;
    uint64_t chunks_received = 0;
    uint64_t chunks_dropped = 0;
    uint64_t orphan_chunks = 0;
    uint64_t seq_gaps = 0;
    uint64_t out_of_order_chunks = 0;
    uint64_t malformed_lines = 0;
    bool has_last_seq = false;
    uint32_t last_seq = 0;
    bool has_last_t_ms = false;
    int last_t_ms = 0;
    double last_period_ms = 0.0;
    double avg_period_ms = 0.0;
    double last_gap_ms = 0.0;
    double avg_gap_ms = 0.0;
    double last_sample_ms = 0.0;
    uint64_t period_samples = 0;
    bool has_last_arrival_ms = false;
    uint64_t last_arrival_ms = 0;
    double last_arrival_period_ms = 0.0;
    double avg_arrival_period_ms = 0.0;
    uint64_t arrival_samples = 0;
};

struct DspRingIqStatus {
    bool request_pending = false;
    bool stream_active = false;
    bool last_request_stream = false;
    int requested_pairs = kDspRingIqDefaultPairs;
    int requested_blocks = kDspRingIqDefaultStreamBlocks;
    bool has_meta = false;
    DspRingIqMeta last_meta;
    bool has_last_block = false;
    DspRingIqMeta last_block_meta;
    int last_block_samples = 0;
    int last_block_chunks = 0;
    bool last_block_complete = false;
    bool has_summary = false;
    DspRingIqStreamSummary last_summary;
    DspRingIqStats stats;
    std::string last_error_code;
    std::string last_error_detail;
    uint64_t last_update_ms = 0;
};

// Decode one @IQ,data hex payload (int16 little-endian, I then Q interleaved).
// Returns decoded pair count; invalid hex stops decoding and sets ok=false.
int decodeDspRingIqHex(const std::string& hex, int max_pairs,
                       std::vector<std::complex<int16_t>>* out, bool* ok = nullptr);

// Reassembles @IQ,meta / @IQ,data / @IQ,END blocks by seq and chunk index and
// keeps stream summary/timing stats. Safe to call from the controller reader
// thread while the UI drains ready blocks from another thread.
class DspRingIqAssembler {
public:
    DspRingIqAssembler();

    void reset();
    void beginRequest(bool stream, int pairs, int blocks, uint64_t now_ms = 0);
    void cancelRequest();
    bool requestPending() const;
    void onMeta(const DspRingIqMeta& meta, uint64_t now_ms = 0);
    void onData(uint32_t seq, int chunk_idx, const std::string& hex, uint64_t now_ms = 0);
    void onEnd(uint32_t seq, uint64_t now_ms = 0);
    void onStreamEnd(const DspRingIqStreamSummary& summary, uint64_t now_ms = 0);
    void onError(const std::string& code, const std::string& detail, uint64_t now_ms = 0);
    void noteMalformedLine(uint64_t now_ms = 0);
    std::vector<DspRingIqBlock> takeBlocks();
    DspRingIqStatus status() const;

private:
    struct PendingBlock {
        DspRingIqMeta meta;
        bool has_meta = false;
        std::map<int, std::vector<std::complex<int16_t>>> chunks;
        uint64_t first_ms = 0;
    };

    void updateTimingLocked(const DspRingIqBlock& block, uint64_t now_ms);

    mutable std::mutex mutex_;
    std::map<uint32_t, PendingBlock> pending_;
    std::deque<DspRingIqBlock> ready_;
    DspRingIqStatus status_;
};

struct DspRingIqSpectrumConfig {
    int waterfall_rows = 64;
    float min_db = -110.0f;
    float max_db = 0.0f;
    // Display SNR range and smoothing parameters relative to adaptive noise floor.
    float snr_min_db = 1.5f;
    float snr_max_db = 36.0f;
    float display_alpha = 0.13f;
    float floor_alpha = 0.06f;
    float floor_percentile = 0.32f;
};

struct DspRingIqSpectrumSnapshot {
    SpectrumSnapshot spectrum;
    DspRingIqMeta meta;
    bool has_meta = false;
    bool has_block = false;
    int data_rows = 0;
    int gap_rows = 0;
    double sample_ms = 0.0;
    double last_period_ms = 0.0;
    double avg_period_ms = 0.0;
    double last_gap_ms = 0.0;
    double avg_gap_ms = 0.0;
    double last_arrival_period_ms = 0.0;
    uint64_t blocks_analyzed = 0;
    uint64_t blocks_skipped = 0;
};

// 128-point complex FFT + waterfall renderer for independent DSP Ring IQ blocks.
// Blocks are never concatenated as continuous samples; stream gaps insert dark
// waterfall rows and timing stats so discontinuities stay visible.
class DspRingIqSpectrum {
public:
    explicit DspRingIqSpectrum(DspRingIqSpectrumConfig config = {});

    void configure(const DspRingIqSpectrumConfig& config);
    void clear();
    bool processBlock(const DspRingIqBlock& block, uint64_t arrival_ms = 0);
    DspRingIqSpectrumSnapshot snapshot() const;
    SpectrumSnapshot spectrumSnapshot() const;

private:
    mutable std::mutex mutex_;
    DspRingIqSpectrumConfig config_;
    bool has_frame_ = false;
    bool has_meta_ = false;
    DspRingIqMeta meta_;
    std::vector<float> frequencies_;
    std::vector<float> latest_bins_;
    std::vector<float> smoothed_power_;
    std::vector<float> snr_bins_;
    std::deque<std::vector<float>> waterfall_;
    std::deque<std::vector<float>> waterfall_snr_;
    std::deque<std::vector<uint8_t>> waterfall_norm_;
    // ESP32 iq_spectrum.c parity state (501 points, +-20 kHz @ 80 Hz).
    std::array<float, 512> detail_re_ {};
    std::array<float, 512> detail_im_ {};
    std::array<uint8_t, 512> detail_bins_ {};
    std::array<float, 501> average_ {};
    std::array<int16_t, 501> levels_ {};
    std::array<uint8_t, 501> trail_ {};
    std::array<uint8_t, 501> profile_ {};
    float rolloff_ = 0.0f;
    float display_peak_db_ = 7.6f;
    float peak_snr_db_ = 0.0f;
    bool has_scope_ = false;
    int32_t scope_origin_ = 0;
    int32_t scope_center_ = 0;
    uint32_t scope_twice_rate_ = 0;
    bool scope_reverse_ = false;
    float floor_db_ = -120.0f;
    bool has_floor_ = false;
    std::deque<uint64_t> waterfall_times_ms_;
    std::deque<uint8_t> waterfall_gap_flags_;
    WaterfallAutoScale auto_scale_;
    uint64_t blocks_analyzed_ = 0;
    uint64_t blocks_skipped_ = 0;
    float peak_db_ = 0.0f;
    float peak_freq_hz_ = 0.0f;
    bool has_prev_block_ = false;
    DspRingIqMeta prev_meta_;
    uint64_t prev_arrival_ms_ = 0;
    double prev_sample_ms_ = 0.0;
    double last_period_ms_ = 0.0;
    double avg_period_ms_ = 0.0;
    uint64_t period_samples_ = 0;
    double last_gap_ms_ = 0.0;
    double avg_gap_ms_ = 0.0;
    uint64_t gap_samples_ = 0;
    bool has_prev_arrival_ = false;
    double last_arrival_period_ms_ = 0.0;
    double avg_arrival_period_ms_ = 0.0;
    uint64_t arrival_samples_ = 0;
    int data_rows_ = 0;
    int gap_rows_ = 0;

    void pushRowLocked(const std::vector<float>& row, const std::vector<float>& snr_row,
                       const std::vector<uint8_t>& norm_row, uint64_t time_ms, bool gap);
    void trimWaterfallLocked();
    SpectrumSnapshot buildSpectrumLocked() const;
};

} // namespace tefdeck::dsp
