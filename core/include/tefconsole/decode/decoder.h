#pragma once

#include <cstddef>
#include <cstdint>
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

// Owns all available decoders and routes audio to the selected one.
class DecoderEngine {
public:
    DecoderEngine();

    void selectMode(DecoderMode mode);
    DecoderMode activeMode() const { return active_mode_; }
    void process(const float* mono, size_t count, uint32_t sample_rate);
    DecoderStatus status() const;
    std::string text() const;
    std::vector<std::string> takeLines();
    void clearText();
    void reset();

private:
    Decoder* activeDecoder();
    const Decoder* activeDecoder() const;

    DecoderMode active_mode_ = DecoderMode::Off;
    std::unique_ptr<CwDecoder> cw_;
    std::unique_ptr<RttyDecoder> rtty_;
    std::unique_ptr<Psk31Decoder> psk31_;
    std::unique_ptr<Decoder> placeholder_navtex_;
    std::unique_ptr<Decoder> placeholder_wspr_;
    std::unique_ptr<Decoder> placeholder_ft8_;
    std::unique_ptr<Decoder> placeholder_aprs_;
    std::unique_ptr<Decoder> placeholder_sstv_;
    std::unique_ptr<Decoder> placeholder_wefax_;
};

} // namespace tefconsole::decode
