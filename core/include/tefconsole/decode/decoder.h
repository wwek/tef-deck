#pragma once

#include <complex>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace tefconsole::decode {

enum class DecoderMode {
    Off = 0,
    CW,
    RTTY,
    PSK31,
    NAVTEX,
    WSPR,
    FT8,
    APRS,
    SSTV,
    WEFAX,
    DRM,
};

const char* decoderModeName(DecoderMode mode);
const char* decoderModeId(DecoderMode mode);

struct DecoderStatus {
    DecoderMode mode = DecoderMode::Off;
    bool running = false;
    std::string status;
    double tone_hz = 0.0;
    double wpm = 0.0;
    double baud = 0.0;
    double shift_hz = 0.0;
    double snr_db = 0.0;
};

// GUI-agnostic audio decoder interface. Decoders consume mono float samples at
// the reported sample rate and append decoded text/lines.
class Decoder {
public:
    explicit Decoder(DecoderMode mode);
    virtual ~Decoder() = default;

    DecoderMode mode() const { return mode_; }

    virtual void reset() = 0;
    virtual void process(const float* mono, size_t count, uint32_t sample_rate) = 0;
    // Interleaved stereo input (L,R,L,R...). Default mixes to mono and calls
    // process(); stereo/IQ decoders (DRM) override this to keep both channels.
    virtual void processStereo(const float* interleaved, size_t frames, uint32_t sample_rate);
    virtual DecoderStatus status() const = 0;

    const std::string& text() const { return text_; }
    std::vector<std::string> takeLines();
    void clearText();
    bool running() const { return running_; }

protected:
    void appendChar(char ch);
    void appendText(const std::string& text);
    void completeLine();

    DecoderMode mode_;
    bool running_ = false;
    std::string text_;
    std::string current_line_;
    std::vector<std::string> pending_lines_;
};

class CwDecoder final : public Decoder {
public:
    CwDecoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    void setToneHz(double tone_hz);
    void setWpm(double wpm);

private:
    void processBlock(double now_ms);

    double sample_rate_ = 48000.0;
    double tone_hz_ = 700.0;
    double wpm_ = 20.0;
    double dit_ms_ = 60.0;
    std::vector<float> block_;
    size_t block_size_ = 480;
    size_t block_pos_ = 0;
    double envelope_peak_ = 0.0;
    double envelope_floor_ = 0.0;
    bool have_levels_ = false;
    bool prev_on_ = false;
    bool gap_active_ = false;
    bool word_gap_emitted_ = false;
    double last_edge_ms_ = 0.0;
    double now_ms_ = 0.0;
    std::string symbols_;
    int decoded_chars_ = 0;
    double goertzel_coeff_ = 0.0;
    double goertzel_s1_ = 0.0;
    double goertzel_s2_ = 0.0;
};

class RttyDecoder final : public Decoder {
public:
    RttyDecoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    void configure(double mark_hz, double space_hz, double baud, bool reverse_bits = false);

private:
    void endBit(bool bit);
    void processCharacter(uint8_t code);

    double sample_rate_ = 48000.0;
    double mark_hz_ = 2125.0;
    double space_hz_ = 2295.0;
    double baud_ = 45.45;
    bool reverse_bits_ = false;
    double phase_ = 0.0;
    double mark_i_ = 0.0;
    double mark_q_ = 0.0;
    double space_i_ = 0.0;
    double space_q_ = 0.0;
    double alpha_ = 0.0;
    bool prev_binary_ = true;
    bool rx_active_ = false;
    int bit_index_ = 0;
    double bit_sample_pos_ = 0.0;
    uint8_t current_code_ = 0;
    bool figures_ = false;
    int last_char_ = 0;
};

// PSK31: 31.25 baud BPSK with costas-like differential detection, automatic
// tone acquisition near 1000 Hz, AFC and varicode decoding.
class Psk31Decoder final : public Decoder {
public:
    Psk31Decoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    void setToneHz(double hz);
    void setAutoTone(bool enabled);
    void setAfc(bool enabled);
    void setInvert(bool invert);

private:
    void processSample(double x, double t, double dt);
    void processD(double d, double t, double dt);
    void feedBit(int bit);
    void autoDetectTone();
    void afcTrack();
    void updateNco();
    bool lookupVaricode(uint32_t code, int* out_index) const;

    double sample_rate_ = 48000.0;
    double center_hz_ = 1000.0;
    bool auto_tone_ = true;
    bool afc_ = true;
    bool invert_ = false;

    double nco_phase_ = 0.0;
    double nco_step_ = 0.0;
    double lp_alpha_ = 0.0;
    double broad_alpha_ = 0.0;
    double dc_ = 0.0;
    double broad_power_ = 0.0;
    double tone_purity_ = 0.0;
    bool signal_ok_ = false;
    double last_signal_time_ = -1000.0;
    double lp_i1_ = 0.0;
    double lp_i2_ = 0.0;
    double lp_q1_ = 0.0;
    double lp_q2_ = 0.0;

    std::vector<float> ring_i_;
    std::vector<float> ring_q_;
    size_t ring_pos_ = 0;
    uint64_t sample_count_ = 0;
    double time_ms_ = 0.0;

    double prev_d_ = 0.0;
    bool locked_ = false;
    double next_sample_time_ = 0.0;
    double last_trans_time_ = -1.0;
    double symbol_ms_ = 32.0;
    uint32_t varicode_ = 0;
    int zero_shift_ = 0;
    double snr_db_ = 0.0;

    // Tone acquisition buffers (8192-point FFT every ~24 blocks).
    std::vector<float> tone_ring_;
    size_t tone_ring_pos_ = 0;
    size_t tone_ring_fill_ = 0;
    int block_count_ = 0;
    size_t block_samples_ = 0;
    std::vector<float> hann_;
};

enum class NavtexPriority {
    Info = 0,
    Warning,
    Critical,
};

struct NavtexMessage {
    std::string station;
    char type = '?';
    std::string serial;
    std::string body;
    std::string type_title;
    NavtexPriority priority = NavtexPriority::Info;
    int repeats = 1;
};

// NAVTEX / SITOR-B: 100 baud FSK (mark 1615 / space 1785 Hz by default),
// 7-bit constant-ratio framing with soft-decision error correction,
// SITOR-B time diversity across 5 slots, ITA2 letters/figures and
// ZCZC ... NNNN message parsing with keyword based priority alerts.
class NavtexDecoder final : public Decoder {
public:
    NavtexDecoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    void setMarkHz(double hz);
    void setSpaceHz(double hz);
    void setAutoTone(bool enabled);
    void setInvert(bool invert);

    const std::vector<NavtexMessage>& messages() const { return messages_; }
    void clearMessages() { messages_.clear(); }
    double markHz() const { return mark_hz_; }
    double spaceHz() const { return space_hz_; }

private:
    struct Word {
        uint8_t code = 0;
        bool raw_valid = false;
    };

    void processSample(double x, double t, double dt);
    void processSoft(double soft, double t, double dt);
    void feedBit(int bit, double soft);
    bool decodeWord(const double* softs, size_t count, uint8_t* out_code, bool* out_valid) const;
    void slot(uint8_t code, bool raw_valid);
    void outputCode(uint8_t code);
    char translateCode(uint8_t code) const;
    void feedParser(char ch);
    void handleMessage(std::string raw);
    void autoDetectTone();

    double sample_rate_ = 48000.0;
    double mark_hz_ = 1615.0;
    double space_hz_ = 1785.0;
    bool auto_tone_ = true;
    bool invert_ = false;

    std::vector<uint32_t> freq_hist_;
    int hist_tick_ = 0;
    int hist_blocks_ = 0;

    double dc_ = 0.0;
    double amp_ = 0.01;
    int sign_ = 1;
    double prev_y_ = 0.0;
    double last_cross_time_ = -1.0;
    double freq_ = 700.0;
    double freq_smoothed_ = 700.0;
    double time_ms_ = 0.0;
    double bit_ms_ = 10.0;

    int prev_line_ = 1;
    double last_soft_ = 0.0;
    bool bit_locked_ = false;
    double next_bit_time_ = 0.0;
    double last_trans_time_ = -1.0;

    uint64_t total_bits_ = 0;
    uint8_t shift_ = 0;
    double softs_[7] = {0.0, 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};
    size_t soft_count_ = 0;
    int phase_runs_[7] = {0, 0, 0, 0, 0, 0, 0};
    int phase_locked_ = -1;

    std::vector<Word> history_;
    uint64_t slot_index_ = 0;
    uint32_t block_match_count_[10] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    int emit_phase_ = -1;
    bool fig_ = false;

    bool rx_active_ = false;
    std::string rx_buf_;
    std::vector<NavtexMessage> messages_;
    size_t block_samples_ = 0;
};

struct AprsWeather {
    bool has_gust_mph = false;
    int gust_mph = 0;
    bool has_temp_f = false;
    int temp_f = 0;
    bool has_rain_1h = false;
    int rain_1h = 0;
    bool has_rain_24h = false;
    int rain_24h = 0;
    bool has_rain_midnight = false;
    int rain_midnight = 0;
    bool has_humidity = false;
    int humidity = 0;
    bool has_pressure_hpa = false;
    double pressure_hpa = 0.0;
};

struct AprsPosition {
    double lat = 0.0;
    double lon = 0.0;
    bool compressed = false;
    char table = 0;
    char symbol = 0;
    std::string comment;
    std::string timestamp;
    bool has_weather = false;
    AprsWeather weather;
};

struct AprsMessage {
    std::string from;
    std::string to;
    std::string text;
    std::string msg_id;
    std::string kind = "msg";
};

struct AprsObject {
    std::string name;
    bool alive = true;
    AprsPosition position;
};

struct AprsTelemetry {
    std::vector<int> analog;
    std::string digital;
};

struct AprsPacket {
    std::string src;
    std::string dest;
    std::vector<std::string> path;
    std::string info;
    bool has_position = false;
    AprsPosition position;
    bool has_object = false;
    AprsObject object;
    bool has_message = false;
    AprsMessage message;
    bool has_telemetry = false;
    AprsTelemetry telemetry;
    bool has_status = false;
    std::string status_text;
};

struct AprsStation {
    std::string key;
    std::string name;
    std::string owner;
    bool object = false;
    bool has_position = false;
    AprsPosition position;
    bool has_weather = false;
    AprsWeather weather;
    int count = 0;
};

// APRS / AX.25 1200 baud Bell 202 AFSK: quadrature tone discriminator,
// NRZI bit clock recovery, HDLC framing/deframing, CRC-16 X.25, AX.25 UI
// parsing and APRS position/weather/object/message/telemetry parsers.
class AprsDecoder final : public Decoder {
public:
    AprsDecoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    uint64_t framesOk() const { return frames_ok_; }
    uint64_t crcErrors() const { return crc_errors_; }
    uint64_t droppedFrames() const { return dropped_frames_; }
    const AprsPacket& lastPacket() const { return last_packet_; }
    const std::vector<AprsMessage>& messages() const { return messages_; }
    const std::vector<AprsStation>& stations() const { return stations_; }

private:
    void processSample(double x, double t, double dt);
    void feedBit(int bit);
    void finishFrame(const std::vector<uint8_t>& bits);
    void handlePacket(const AprsPacket& packet, bool has_weather, const AprsWeather& weather);

    double sample_rate_ = 48000.0;
    double dc_ = 0.0;
    double nco_phase_ = 0.0;
    double alpha_ = 0.0;
    double lp_i1_ = 0.0;
    double lp_i2_ = 0.0;
    double lp_q1_ = 0.0;
    double lp_q2_ = 0.0;
    double prev_phase_ = 0.0;
    double freq_avg_ = 1700.0;
    double env_peak_ = 0.0001;
    double time_ms_ = 0.0;
    double bit_ms_ = 1000.0 / 1200.0;
    int tone_ = -1;
    int prev_sample_tone_ = 1;
    bool locked_ = false;
    double next_sample_time_ = 0.0;
    double last_trans_time_ = -1.0;

    uint8_t raw_shift_ = 0;
    bool in_frame_ = false;
    std::vector<uint8_t> frame_bits_;
    int ones_count_ = 0;

    uint64_t frames_ok_ = 0;
    uint64_t crc_errors_ = 0;
    uint64_t dropped_frames_ = 0;
    AprsPacket last_packet_;
    std::vector<AprsMessage> messages_;
    std::vector<AprsStation> stations_;
};

struct SstvImage {
    int width = 0;
    int height = 0;
    int rows = 0; // rows rendered so far
    std::vector<uint8_t> rgb; // width * height * 3, RGB888
    uint32_t id = 0;
    std::string mode;
    bool complete = false;
};

// SSTV: VIS detection and Martin M1/M2 + Scottie S1/S2 RGB line decoding
// into an image buffer. Completed frames are queued for a gallery hook.
class SstvDecoder final : public Decoder {
public:
    SstvDecoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    const SstvImage& image() const { return image_; }
    bool hasImage() const { return mode_ != nullptr; }
    bool imageComplete() const { return done_; }
    int rowsRendered() const { return rows_rendered_; }
    uint32_t imagesCompleted() const { return images_completed_; }
    const char* modeName() const { return mode_ != nullptr ? mode_->name : ""; }
    bool takeCompletedImage(SstvImage* out);

private:
    enum class VisPhase { Idle, Leader1, Break, Leader2, Start, Bits, Image };

    struct Mode {
        const char* key;
        const char* name;
        uint8_t vis;
        int width;
        int height;
        bool scottie;
        double sync;
        double porch;
        double sep;
        double scan;
    };

    struct ChannelRow {
        bool has_r = false;
        bool has_g = false;
        bool has_b = false;
        std::vector<double> r;
        std::vector<double> g;
        std::vector<double> b;
    };

    struct Segment {
        double start = 0.0;
        double end = 0.0;
        int width = 0;
        std::vector<double> sums;
        std::vector<uint32_t> counts;
        std::function<void(const std::vector<double>&)> on_done;
    };

    static const Mode* findVis(int code);

    void processSample(double x, double t, double dt);
    void tickVis(double t, double freq);
    void tickImage(double t, double freq_raw, double freq_smooth);
    void onSync(double sync_start);
    void scheduleSegment(double start, double duration, int width,
                         std::function<void(const std::vector<double>&)> cb);
    void processSegments(double t, double freq);
    void startImage(const Mode& mode);
    void storeRgb(int row, char ch, const std::vector<double>& vals);
    void renderRgbRow(int row, const std::vector<double>& r,
                      const std::vector<double>& g,
                      const std::vector<double>& b);

    double sample_rate_ = 48000.0;
    double dc_ = 0.0;
    double amp_ = 0.01;
    int sign_ = 1;
    double prev_y_ = 0.0;
    double last_cross_time_ = -1.0;
    double freq_ = 700.0;
    double freq_smoothed_ = 700.0;
    double time_ms_ = 0.0;

    VisPhase phase_ = VisPhase::Idle;
    double phase_start_ = 0.0;
    bool vis_start_valid_ = false;
    int vis_bits_[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    int vis_bit_index_ = 0;
    double vis_next_bit_time_ = 0.0;

    const Mode* mode_ = nullptr;
    int width_ = 0;
    int height_ = 0;
    SstvImage image_;
    std::vector<ChannelRow> rows_;
    std::vector<Segment> segments_;
    int line_index_ = 0;
    int rows_rendered_ = 0;
    bool done_ = false;
    bool scottie_preamble_done_ = false;
    bool has_pending_g_ = false;
    bool has_pending_b_ = false;
    std::vector<double> pending_g_;
    std::vector<double> pending_b_;
    bool syncing_ = false;
    double sync_candidate_start_ = -1.0;
    double sync_end_candidate_ = -1.0;
    uint32_t image_counter_ = 0;
    uint32_t images_completed_ = 0;
    bool has_completed_ = false;
    SstvImage completed_image_;
};

struct WefaxImage {
    int width = 0;       // pixels per line (1809 for IOC 576 at 120/240 LPM)
    int lines = 0;       // received lines
    int max_lines = 0;   // buffer capacity in lines
    int lpm = 120;
    double applied_slant_ppm = 0.0; // slant correction applied (ppm)
    std::vector<uint8_t> gray; // width * max_lines (tight width * lines when complete)
    uint32_t id = 0;
    bool complete = false;
};

// Estimate WEFAX clock slant error in PPM from line-to-line horizontal correlation.
double estimateWefaxSlantPpm(const WefaxImage& img);
// Resample a WEFAX image to correct horizontal slant (ppm) using bilinear interpolation.
bool applyWefaxSlantCorrection(const WefaxImage& src, double slant_ppm, WefaxImage* out);

// WEFAX / radiofax: 300 Hz start tone, 120/240 LPM (IOC 576, 1809 px/line),
// 1500 Hz black .. 2300 Hz white grayscale scan, 450 Hz stop tone,
// plus automatic and manual slant correction.
class WefaxDecoder final : public Decoder {
public:
    WefaxDecoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    void setLpm(int lpm);
    void setAutoSlant(bool enabled) { auto_slant_ = enabled; }
    bool autoSlant() const { return auto_slant_; }
    void setManualSlantPpm(double ppm);
    double manualSlantPpm() const { return manual_slant_ppm_; }
    double estimatedSlantPpm() const { return estimated_slant_ppm_; }
    int lpm() const { return lpm_; }
    int width() const { return width_; }
    int linesReceived() const { return used_lines_; }
    const WefaxImage& image() const { return image_; }
    bool imageComplete() const { return done_; }
    uint32_t imagesCompleted() const { return images_completed_; }
    static constexpr int ioc() { return 576; }
    bool takeCompletedImage(WefaxImage* out);

private:
    enum class Phase { WaitTone, WaitImage, Image, Done };

    void configureLayout();
    void beginImage(double t);
    void processSample(double x, double t, double dt);
    void tickImage(double t, double freq_raw, double freq_smooth);
    void finalizeLine(int line_idx);
    void finish();

    double sample_rate_ = 48000.0;
    double dc_ = 0.0;
    double amp_ = 0.01;
    int sign_ = 1;
    double prev_y_ = 0.0;
    double last_cross_time_ = -1.0;
    double freq_ = 700.0;
    double freq_smoothed_ = 700.0;
    double time_ms_ = 0.0;

    int lpm_ = 120;
    bool auto_slant_ = true;
    double manual_slant_ppm_ = 0.0;
    double estimated_slant_ppm_ = 0.0;
    int width_ = 1809;
    int max_lines_ = 2400;
    double line_duration_ms_ = 500.0;
    double pixel_duration_ms_ = 500.0 / 1809.0;

    Phase phase_ = Phase::WaitTone;
    double tone_start_ = 0.0;
    double stop_tone_start_ = 0.0;
    double image_start_ms_ = 0.0;
    int current_line_ = 0;
    int used_lines_ = 0;
    bool line_has_data_ = false;
    uint32_t line_samples_ = 0;
    bool done_ = false;
    std::vector<double> line_sums_;
    std::vector<uint32_t> line_counts_;
    WefaxImage image_;
    WefaxImage completed_image_;
    bool has_completed_ = false;
    uint32_t images_completed_ = 0;
    uint32_t image_counter_ = 0;
};

struct WsprResult {
    std::string callsign;
    std::string locator;
    int power_dbm = 0;
    double base_freq_hz = 0.0;
    int sync = 0;
    int parity_ok = 0;
    double snr_est_db = 0.0;
};

struct WsprDecodeOutput {
    std::vector<WsprResult> results;
    int peaks = 0;
    int tried = 0;
    int best_sync = 0;
    double best_freq_hz = 0.0;
    std::string error;
};

// WSPR: 162-symbol 4-FSK slot at 48000 Hz (110.592 s), 162-bit sync vector,
// convolutional K=32 decoding, callsign/locator/power unpack.
WsprDecodeOutput wsprDecodeSlot(const float* samples, size_t count, uint32_t sample_rate);
// UTC even-minute slot start (at second 1) for WSPR.
uint64_t wsprNextSlotStartMs(uint64_t now_ms);

// Streaming WSPR decoder: collects one 110.592 s slot at 48 kHz then decodes
// it into a decoded-message list.
class WsprDecoder final : public Decoder {
public:
    WsprDecoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    const std::vector<WsprResult>& results() const { return results_; }
    uint64_t slotsDecoded() const { return slots_decoded_; }
    size_t slotFill() const { return fill_; }
    static constexpr size_t slotSamples() { return 162U * 256U * 128U; }

private:
    void decodeCollectedSlot();

    std::vector<float> slot_buffer_;
    size_t fill_ = 0;
    uint64_t slots_decoded_ = 0;
    int last_slot_results_ = 0;
    std::vector<WsprResult> results_;
};

struct Ft8Message {
    std::string text;
    std::string type;    // CQ / REPORT / GRID / RRR / RR73 / 73 / FREETEXT / OTHER
    std::string from;
    std::string to;
    std::string grid;
    std::string report;
    std::string payload;
    float db = 0.0f;
    float dt = 0.0f;
    float df = 0.0f;
};

// UTC 15-second FT8 slot boundary (within 0.5 s tolerance).
uint64_t ft8NextSlotStartMs(uint64_t now_ms);

// FT8 decoder backed by vendored ft8_lib (MIT): resamples 48/24/12 kHz input
// to 12 kHz, builds a 14.88 s STFT waterfall via common/monitor.c, runs
// Costas sync candidate search + LDPC/CRC decode and unpacks messages.
class Ft8Decoder final : public Decoder {
public:
    Ft8Decoder();
    ~Ft8Decoder() override;
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    const std::vector<Ft8Message>& messages() const { return messages_; }
    uint64_t slotsDecoded() const { return slots_decoded_; }
    size_t slotBlocks() const { return blocks_processed_; }
    static constexpr int maxBlocks() { return 93; }

private:
    struct Impl;
    void decodeCurrentSlot();

    std::unique_ptr<Impl> impl_;
    size_t blocks_processed_ = 0;
    uint64_t slots_decoded_ = 0;
    int last_slot_messages_ = 0;
    std::vector<Ft8Message> messages_;
};

enum class DrmSourceMode {
    Auto = 0,
    LowIf12,
    IqStereo,
};

struct DrmFacInfo {
    bool valid = false;
    bool base_layer = true;
    int identity = 0;
    bool rm = false;
    int spectrum_occupancy = 0;
    bool short_interleaving = false;
    int msc_mode = 0;
    int sdc_mode = 0;
    int num_services_code = 0;
    int reconfig_index = 0;
    bool toggle = false;
    uint32_t service_id = 0;
    int short_id = 0;
    bool audio_ca = false;
    int language = 0;
    bool audio_data = false;
    int service_descriptor = 0;
    bool data_ca = false;
    uint64_t frames_decoded = 0;
    uint64_t crc_errors = 0;
};

struct DrmSdcEntity {
    int type = 0;
    bool version = false;
    int length = 0;
    std::vector<uint8_t> body_bits;
};

struct DrmSdcInfo {
    bool valid = false;
    int afs_index = 0;
    std::vector<uint8_t> data;
    std::vector<DrmSdcEntity> entities;
    std::vector<std::string> labels;
    bool has_multiplex_description = false;
    int protection_a = 0;
    int protection_b = 0;
    int part_a_bytes = 0;
    int part_b_bytes = 0;
    uint64_t blocks_decoded = 0;
    uint64_t crc_errors = 0;
};

struct DrmMscInfo {
    bool valid = false;
    size_t cells_per_frame = 0;
    uint64_t superframes_decoded = 0;
    std::vector<std::vector<std::complex<float>>> frames;
    std::vector<std::vector<uint8_t>> logical_bits;
    uint64_t logical_frames_decoded = 0;
    int protection_level = -1;
    int protection_a = -1;
    bool uep = false;
};

// DRM30 front-end on stereo/IQ input: auto-detects L=I/R=Q complex IQ vs
// 12 kHz low-IF real signal, downconverts low-IF to complex baseband, removes
// DC, low-pass filters, measures 10 kHz in-band vs adjacent noise SNR, and
// implements Mode B OFDM frame sync + FAC decoding. SDC/MSC + audio decoding
// is the next stage.
class DrmDecoder final : public Decoder {
public:
    DrmDecoder();
    void reset() override;
    void process(const float* mono, size_t count, uint32_t sample_rate) override;
    void processStereo(const float* interleaved, size_t frames, uint32_t sample_rate) override;
    DecoderStatus status() const override;

    void setSourceMode(DrmSourceMode mode);
    DrmSourceMode sourceMode() const { return source_mode_; }
    DrmSourceMode detectedSourceMode() const { return detected_mode_; }
    uint64_t iqSamples() const { return iq_samples_; }
    double inbandDb() const { return inband_db_; }
    double noiseDb() const { return noise_db_; }
    double estimatedSnrDb() const { return snr_db_; }
    double peakOffsetHz() const { return peak_offset_hz_; }
    bool ofdmLocked() const { return ofdm_locked_; }
    uint64_t ofdmSymbols() const { return ofdm_symbols_; }
    double ofdmSnrDb() const { return ofdm_snr_db_; }
    size_t ofdmCarriers() const { return ofdm_carriers_; }
    bool facValid() const { return fac_info_.valid; }
    const DrmFacInfo& facInfo() const { return fac_info_; }
    bool sdcValid() const { return sdc_info_.valid; }
    const DrmSdcInfo& sdcInfo() const { return sdc_info_; }
    bool mscValid() const { return msc_info_.valid; }
    const DrmMscInfo& mscInfo() const { return msc_info_; }
    static constexpr size_t mscModeBCellsPerFrame() { return 2337; }
    static constexpr size_t fftSize() { return 4096; }
    static constexpr size_t ofdmModeBFftSize() { return 256; }
    static constexpr size_t ofdmModeBGuardSamples() { return 64; }
    static constexpr size_t ofdmModeBSymbolSamples() { return 320; }

private:
    void processPair(double l, double r, uint32_t sample_rate);
    void analyzeSpectrum();
    void initOfdm();
    void feedOfdmSample(float i, float q);
    void correlateOfdmSymbol();
    void processOfdmSymbol(bool use_preloaded = false);
    void handleOfdmSymbol();
    void decodeFacFrame();
    void decodeSdcFrame();
    void finishMscFrame();
    void extractEqualizedCells(int symbol, const int* carriers, size_t count,
                               std::vector<std::complex<float>>* out);
    std::complex<float> ofdmAtAge(size_t age) const;

    double sample_rate_ = 48000.0;
    DrmSourceMode source_mode_ = DrmSourceMode::Auto;
    DrmSourceMode detected_mode_ = DrmSourceMode::Auto;
    bool detected_locked_ = false;
    uint64_t detect_frames_ = 0;
    double detect_total_ = 0.0;
    double detect_diff_ = 0.0;

    double dc_i_ = 0.0;
    double dc_q_ = 0.0;
    double nco_phase_ = 0.0;
    double lp_alpha_ = 0.0;
    double lp_i1_ = 0.0;
    double lp_i2_ = 0.0;
    double lp_q1_ = 0.0;
    double lp_q2_ = 0.0;
    std::vector<std::complex<float>> analysis_;
    size_t analysis_pos_ = 0;
    std::vector<std::complex<float>> work_;
    std::vector<float> window_;
    uint64_t iq_samples_ = 0;
    double inband_db_ = -120.0;
    double noise_db_ = -120.0;
    double snr_db_ = 0.0;
    double peak_offset_hz_ = 0.0;
    bool has_analysis_ = false;

    // DRM30 Mode B OFDM front-end (12 kHz decimated complex baseband).
    std::vector<float> ofdm_fir_;
    std::vector<std::complex<float>> ofdm_fir_history_;
    std::vector<std::complex<float>> ofdm_ring_;
    size_t ofdm_ring_pos_ = 0;
    size_t ofdm_ring_fill_ = 0;
    int ofdm_decim_phase_ = 0;
    int ofdm_decim_factor_ = 4;
    bool ofdm_locked_ = false;
    int ofdm_symbol_countdown_ = 0;
    uint64_t ofdm_symbols_ = 0;
    double ofdm_snr_db_ = 0.0;
    size_t ofdm_carriers_ = 0;
    std::vector<std::complex<float>> ofdm_fft_;
    std::vector<std::complex<float>> ofdm_candidate_;
    double ofdm_prev_metric_ = 0.0;
    double ofdm_best_metric_ = 0.0;
    bool ofdm_prev_valid_ = false;
    bool ofdm_candidate_valid_ = false;
    bool frame_synced_ = false;
    int frame_symbol_ = 0;
    std::vector<std::complex<float>> fac_cells_;
    std::vector<std::complex<float>> sdc_cells_;
    std::vector<std::complex<float>> frame_msc_cells_;
    std::vector<std::complex<float>> superframe_msc_cells_;
    int frame_identity_ = -1;
    DrmFacInfo fac_info_;
    DrmSdcInfo sdc_info_;
    DrmMscInfo msc_info_;
};

// Owns all available decoders and routes audio to the selected one.
class DecoderEngine {
public:
    DecoderEngine();

    void selectMode(DecoderMode mode);
    DecoderMode activeMode() const { return active_mode_; }
    void process(const float* mono, size_t count, uint32_t sample_rate);
    void processStereo(const float* interleaved, size_t frames, uint32_t sample_rate);
    DecoderStatus status() const;
    std::string text() const;
    std::vector<std::string> takeLines();
    void clearText();
    void reset();

    // Per-decoder configuration (GUI parameter panels).
    void configureCw(double tone_hz, double wpm);
    void configureRtty(double mark_hz, double space_hz, double baud, bool reverse_bits);
    void configurePsk31(double tone_hz, bool auto_tone, bool afc, bool invert);
    void configureNavtex(double mark_hz, double space_hz, bool auto_tone, bool invert);
    void configureWefaxLpm(int lpm);
    void configureWefaxSlant(bool auto_slant, double manual_slant_ppm);

    // Structured decoder accessors (for map ingestion, log export, and alerts).
    const Ft8Decoder& ft8() const { return *ft8_; }
    const WsprDecoder& wspr() const { return *wspr_; }
    const AprsDecoder& aprs() const { return *aprs_; }
    const NavtexDecoder& navtex() const { return *navtex_; }
    const WefaxDecoder& wefax() const { return *wefax_; }

    // Image access and completed-frame gallery hooks.
    const SstvImage& sstvImage() const;
    const WefaxImage& wefaxImage() const;
    bool takeCompletedSstvImage(SstvImage* out);
    bool takeCompletedWefaxImage(WefaxImage* out);

private:
    Decoder* activeDecoder();
    const Decoder* activeDecoder() const;

    DecoderMode active_mode_ = DecoderMode::Off;
    std::unique_ptr<CwDecoder> cw_;
    std::unique_ptr<RttyDecoder> rtty_;
    std::unique_ptr<Psk31Decoder> psk31_;
    std::unique_ptr<NavtexDecoder> navtex_;
    std::unique_ptr<WsprDecoder> wspr_;
    std::unique_ptr<Ft8Decoder> ft8_;
    std::unique_ptr<AprsDecoder> aprs_;
    std::unique_ptr<SstvDecoder> sstv_;
    std::unique_ptr<WefaxDecoder> wefax_;
    std::unique_ptr<DrmDecoder> drm_;
};

} // namespace tefconsole::decode
