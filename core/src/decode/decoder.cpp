#include "tefconsole/decode/decoder.h"

#include "tefconsole/dsp/spectrum.h"

#include <common/monitor.h>
#include <ft8/constants.h>
#include <ft8/decode.h>
#include <ft8/message.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstring>
#include <limits>
#include <mutex>

namespace tefconsole::decode {
namespace {

constexpr double kPi = 3.14159265358979323846;

class PlaceholderDecoder final : public Decoder {
public:
    PlaceholderDecoder(DecoderMode mode, const char* label)
        : Decoder(mode), label_(label)
    {
    }

    void reset() override { running_ = false; }
    void process(const float* mono, size_t count, uint32_t sample_rate) override
    {
        (void)mono;
        (void)count;
        (void)sample_rate;
    }
    DecoderStatus status() const override
    {
        DecoderStatus st;
        st.mode = mode_;
        st.running = running_;
        st.status = label_;
        return st;
    }

private:
    const char* label_;
};

const char* const kMorseTable[26] = {
    ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..",
    ".---", "-.-", ".-..", "--", "-.", "---", ".--.", "--.-", ".-.",
    "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--..",
};

char morseToChar(const std::string& code)
{
    for (int i = 0; i < 26; ++i) {
        if (code == kMorseTable[i]) {
            return static_cast<char>('A' + i);
        }
    }
    struct DigitMorse {
        const char* code;
        char ch;
    };
    static const DigitMorse digits[] = {
        {"-----", '0'}, {".----", '1'}, {"..---", '2'}, {"...--", '3'}, {"....-", '4'},
        {".....", '5'}, {"-....", '6'}, {"--...", '7'}, {"---..", '8'}, {"----.", '9'},
        {".-.-.-", '.'}, {"--..--", ','}, {"..--..", '?'}, {".----.", '\''},
        {"-.-.--", '!'}, {"-..-.", '/'}, {"-.--.", '('}, {"-.--.-", ')'},
        {".-...", '&'}, {"---...", ':'}, {"-.-.-.", ';'}, {"-...-", '='},
        {".-.-.", '+'}, {"-....-", '-'}, {"..--.-", '_'}, {".-..-.", '"'},
        {"...-..-", '$'}, {".--.-.", '@'},
    };
    for (const auto& entry : digits) {
        if (code == entry.code) {
            return entry.ch;
        }
    }
    return '?';
}

const char* const kBaudotLetters[32] = {
    "\0", "E", "\n", "A", " ", "S", "I", "U", // NUL, E, LF, A, SPACE, S, I, U
    "\n", "D", "R", "J", "N", "F", "C", "K",
    "T", "Z", "L", "W", "H", "Y", "P", "Q",
    "O", "B", "G", "", "M", "X", "V", "",
};

const char* const kBaudotFigures[32] = {
    "\0", "3", "\n", "-", " ", "'", "8", "7",
    "\r", "$", "4", "\a", ",", "!", ":", "(",
    "5", "\"", ")", "2", "#", "6", "0", "1",
    "9", "?", "&", "", ".", "/", ";", "",
};

} // namespace

const char* decoderModeName(DecoderMode mode)
{
    switch (mode) {
    case DecoderMode::CW: return "CW";
    case DecoderMode::RTTY: return "RTTY";
    case DecoderMode::PSK31: return "PSK31";
    case DecoderMode::NAVTEX: return "NAVTEX";
    case DecoderMode::WSPR: return "WSPR";
    case DecoderMode::FT8: return "FT8";
    case DecoderMode::APRS: return "APRS";
    case DecoderMode::SSTV: return "SSTV";
    case DecoderMode::WEFAX: return "WEFAX";
    case DecoderMode::DRM: return "DRM30";
    case DecoderMode::Off:
    default: return "Off";
    }
}

const char* decoderModeId(DecoderMode mode)
{
    switch (mode) {
    case DecoderMode::CW: return "cw";
    case DecoderMode::RTTY: return "rtty";
    case DecoderMode::PSK31: return "psk31";
    case DecoderMode::NAVTEX: return "navtex";
    case DecoderMode::WSPR: return "wspr";
    case DecoderMode::FT8: return "ft8";
    case DecoderMode::APRS: return "aprs";
    case DecoderMode::SSTV: return "sstv";
    case DecoderMode::WEFAX: return "wefax";
    case DecoderMode::DRM: return "drm";
    case DecoderMode::Off:
    default: return "off";
    }
}

Decoder::Decoder(DecoderMode mode)
    : mode_(mode)
{
}

void Decoder::processStereo(const float* interleaved, size_t frames, uint32_t sample_rate)
{
    if (interleaved == nullptr || frames == 0) {
        return;
    }
    std::vector<float> mono(frames);
    for (size_t i = 0; i < frames; ++i) {
        mono[i] = 0.5f * (interleaved[i * 2] + interleaved[i * 2 + 1]);
    }
    process(mono.data(), mono.size(), sample_rate);
}

std::vector<std::string> Decoder::takeLines()
{
    std::vector<std::string> out;
    out.swap(pending_lines_);
    return out;
}

void Decoder::clearText()
{
    text_.clear();
    current_line_.clear();
    pending_lines_.clear();
}

void Decoder::appendChar(char ch)
{
    text_.push_back(ch);
    if (ch == '\n') {
        pending_lines_.push_back(current_line_);
        current_line_.clear();
    } else if (ch != '\r') {
        current_line_.push_back(ch);
    }
    if (text_.size() > 256 * 1024) {
        text_.erase(0, text_.size() - 128 * 1024);
    }
}

void Decoder::appendText(const std::string& text)
{
    for (char ch : text) {
        appendChar(ch);
    }
}

void Decoder::completeLine()
{
    if (!current_line_.empty()) {
        pending_lines_.push_back(current_line_);
        current_line_.clear();
    }
    text_.push_back('\n');
}

// --- CW ---

CwDecoder::CwDecoder()
    : Decoder(DecoderMode::CW)
{
    reset();
}

void CwDecoder::reset()
{
    running_ = false;
    if (block_size_ == 0) {
        block_size_ = std::max<size_t>(64, static_cast<size_t>(sample_rate_ * 0.01));
    }
    block_.assign(block_size_, 0.0f);
    goertzel_coeff_ = 2.0 * std::cos(2.0 * kPi * tone_hz_ / sample_rate_);
    block_pos_ = 0;
    envelope_peak_ = 0.0;
    envelope_floor_ = 0.0;
    have_levels_ = false;
    prev_on_ = false;
    gap_active_ = false;
    word_gap_emitted_ = false;
    last_edge_ms_ = 0.0;
    now_ms_ = 0.0;
    symbols_.clear();
    decoded_chars_ = 0;
    goertzel_s1_ = 0.0;
    goertzel_s2_ = 0.0;
}

void CwDecoder::setToneHz(double tone_hz)
{
    tone_hz_ = std::clamp(tone_hz, 200.0, 3000.0);
    goertzel_coeff_ = 2.0 * std::cos(2.0 * kPi * tone_hz_ / sample_rate_);
    goertzel_s1_ = 0.0;
    goertzel_s2_ = 0.0;
}

void CwDecoder::setWpm(double wpm)
{
    wpm_ = std::clamp(wpm, 5.0, 60.0);
    dit_ms_ = 1200.0 / wpm_;
}

void CwDecoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_) || block_size_ == 0) {
        sample_rate_ = static_cast<double>(sample_rate);
        block_size_ = std::max<size_t>(64, static_cast<size_t>(sample_rate_ * 0.01));
        block_.assign(block_size_, 0.0f);
        block_pos_ = 0;
        goertzel_coeff_ = 2.0 * std::cos(2.0 * kPi * tone_hz_ / sample_rate_);
        goertzel_s1_ = 0.0;
        goertzel_s2_ = 0.0;
    }
    running_ = true;
    for (size_t i = 0; i < count; ++i) {
        block_[block_pos_++] = mono[i];
        if (block_pos_ >= block_size_) {
            now_ms_ += static_cast<double>(block_size_) * 1000.0 / sample_rate_;
            processBlock(now_ms_);
            block_pos_ = 0;
        }
    }
}

void CwDecoder::processBlock(double now_ms)
{
    const double coeff = goertzel_coeff_;
    double s1 = 0.0;
    double s2 = 0.0;
    for (float sample : block_) {
        const double s0 = static_cast<double>(sample) + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    const double power = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    const double env = 2.0 * std::sqrt(std::max(power, 0.0)) / static_cast<double>(block_size_);

    if (!have_levels_) {
        envelope_peak_ = env;
        envelope_floor_ = env;
        have_levels_ = true;
    } else {
        if (env > envelope_peak_) {
            envelope_peak_ = env;
        } else {
            envelope_peak_ *= 0.9995;
        }
        if (env < envelope_floor_) {
            envelope_floor_ = env;
        } else {
            envelope_floor_ *= 0.9999;
        }
        envelope_peak_ = std::max(envelope_peak_, envelope_floor_ + 1e-6);
    }

    const double span = std::max(envelope_peak_ - envelope_floor_, 1e-5);
    const double high = envelope_floor_ + span * 0.45;
    const double low = envelope_floor_ + span * 0.22;
    bool on = prev_on_;
    if (env > high) {
        on = true;
    } else if (env < low) {
        on = false;
    }

    if (on && !prev_on_) {
        if (gap_active_) {
            const double gap_ms = now_ms - last_edge_ms_;
            if (gap_ms >= dit_ms_ * 1.8) {
                if (!symbols_.empty()) {
                    const char ch = morseToChar(symbols_);
                    appendChar(ch);
                    ++decoded_chars_;
                    symbols_.clear();
                }
                if (gap_ms >= dit_ms_ * 5.0 && !word_gap_emitted_) {
                    appendChar(' ');
                    word_gap_emitted_ = true;
                }
            }
            gap_active_ = false;
        }
        last_edge_ms_ = now_ms;
    } else if (!on && prev_on_) {
        const double mark_ms = now_ms - last_edge_ms_;
        if (mark_ms >= dit_ms_ * 0.35) {
            if (mark_ms < dit_ms_ * 1.6) {
                const double target = std::clamp(mark_ms, 25.0, 180.0);
                dit_ms_ = dit_ms_ * 0.9 + target * 0.1;
            } else if (mark_ms < dit_ms_ * 4.2) {
                const double target = std::clamp(mark_ms / 3.0, 25.0, 180.0);
                dit_ms_ = dit_ms_ * 0.9 + target * 0.1;
            }
            wpm_ = 1200.0 / std::max(10.0, dit_ms_);
            symbols_.push_back(mark_ms >= dit_ms_ * 2.4 ? '-' : '.');
            if (symbols_.size() > 8) {
                symbols_.erase(symbols_.begin());
            }
        }
        last_edge_ms_ = now_ms;
        gap_active_ = true;
        word_gap_emitted_ = false;
    } else if (!on && gap_active_) {
        const double gap_ms = now_ms - last_edge_ms_;
        if (gap_ms >= dit_ms_ * 5.0 && !word_gap_emitted_) {
            if (!symbols_.empty()) {
                const char ch = morseToChar(symbols_);
                appendChar(ch);
                ++decoded_chars_;
                symbols_.clear();
            }
            appendChar(' ');
            word_gap_emitted_ = true;
        }
    }
    prev_on_ = on;
}

DecoderStatus CwDecoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::CW;
    st.running = running_;
    st.tone_hz = tone_hz_;
    st.wpm = wpm_;
    st.status = running_ ? "decoding" : "idle";
    return st;
}

// --- RTTY ---

RttyDecoder::RttyDecoder()
    : Decoder(DecoderMode::RTTY)
{
    reset();
}

void RttyDecoder::configure(double mark_hz, double space_hz, double baud, bool reverse_bits)
{
    mark_hz_ = std::clamp(mark_hz, 200.0, 4000.0);
    space_hz_ = std::clamp(space_hz, 200.0, 4000.0);
    baud_ = std::clamp(baud, 10.0, 300.0);
    reverse_bits_ = reverse_bits;
}

void RttyDecoder::reset()
{
    running_ = false;
    phase_ = 0.0;
    mark_i_ = mark_q_ = space_i_ = space_q_ = 0.0;
    alpha_ = 1.0 - std::exp(-1.0 / (0.008 * sample_rate_));
    prev_binary_ = true;
    rx_active_ = false;
    bit_index_ = 0;
    bit_sample_pos_ = 0.0;
    current_code_ = 0;
    figures_ = false;
    last_char_ = 0;
}

void RttyDecoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_)) {
        sample_rate_ = static_cast<double>(sample_rate);
        reset();
    }
    running_ = true;
    const double inv_sr = 1.0 / sample_rate_;
    const double bit_samples = sample_rate_ / baud_;
    const double wm = 2.0 * kPi * mark_hz_ * inv_sr;
    const double ws = 2.0 * kPi * space_hz_ * inv_sr;
    const double alpha = std::clamp(alpha_, 0.001, 0.5);

    for (size_t i = 0; i < count; ++i) {
        const double x = static_cast<double>(mono[i]);
        const double cm = std::cos(wm * phase_);
        const double sm = std::sin(wm * phase_);
        const double cs = std::cos(ws * phase_);
        const double ss = std::sin(ws * phase_);
        mark_i_ += alpha * (x * cm - mark_i_);
        mark_q_ += alpha * (x * sm - mark_q_);
        space_i_ += alpha * (x * cs - space_i_);
        space_q_ += alpha * (x * ss - space_q_);
        phase_ += 1.0;
        if (phase_ > sample_rate_ * 1000.0) {
            phase_ = 0.0;
        }
        const double mark_env = mark_i_ * mark_i_ + mark_q_ * mark_q_;
        const double space_env = space_i_ * space_i_ + space_q_ * space_q_;
        const bool binary = mark_env >= space_env;

        if (!rx_active_) {
            if (prev_binary_ && !binary) {
                // Idle mark to start-bit space edge.
                rx_active_ = true;
                bit_index_ = 0;
                current_code_ = 0;
                bit_sample_pos_ = 0.5 * bit_samples;
            }
        } else {
            if (bit_sample_pos_ <= 0.0) {
                endBit(binary);
                bit_sample_pos_ += bit_samples;
            }
            bit_sample_pos_ -= 1.0;
        }
        prev_binary_ = binary;
    }
    last_char_ += 0;
}

void RttyDecoder::endBit(bool bit)
{
    if (bit_index_ == 0) {
        if (bit) {
            // False start (line was still mark).
            rx_active_ = false;
            return;
        }
        ++bit_index_;
        return;
    }
    if (bit_index_ >= 1 && bit_index_ <= 5) {
        const int data_index = bit_index_ - 1;
        int bit_pos = reverse_bits_ ? (4 - data_index) : data_index;
        if (bit) {
            current_code_ = static_cast<uint8_t>(current_code_ | (1U << bit_pos));
        }
        ++bit_index_;
        return;
    }
    if (bit_index_ == 6) {
        // Stop bit (mark expected).
        if (bit) {
            processCharacter(current_code_);
        }
        rx_active_ = false;
        bit_index_ = 0;
        current_code_ = 0;
    }
}

void RttyDecoder::processCharacter(uint8_t code)
{
    const uint8_t idx = code & 0x1FU;
    if (idx == 31) {
        figures_ = false;
        return;
    }
    if (idx == 27) {
        figures_ = true;
        return;
    }
    const char* ch = figures_ ? kBaudotFigures[idx] : kBaudotLetters[idx];
    if (ch == nullptr || ch[0] == '\0') {
        return;
    }
    if (figures_ && idx == 4) {
        // Figures space is a normal space.
    }
    if (ch[0] == '\r') {
        return;
    }
    appendChar(ch[0]);
}

DecoderStatus RttyDecoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::RTTY;
    st.running = running_;
    st.baud = baud_;
    st.shift_hz = std::fabs(space_hz_ - mark_hz_);
    st.tone_hz = 0.5 * (mark_hz_ + space_hz_);
    st.status = running_ ? "decoding" : "idle";
    return st;
}

// --- PSK31 ---

namespace {

const uint32_t kPskVaricode[128] = {
    0x2AB, 0x2DB, 0x2ED, 0x377, 0x2EB, 0x35F, 0x2EF, 0x2FD,
    0x2FF, 0xEF, 0x1D, 0x36F, 0x2DD, 0x1F, 0x375, 0x3AB,
    0x2F7, 0x2F5, 0x3AD, 0x3AF, 0x35B, 0x36B, 0x36D, 0x357,
    0x37B, 0x37D, 0x3D7, 0x355, 0x35D, 0x3BB, 0x2FB, 0x37F,
    0x1, 0x1FF, 0x15F, 0x1F5, 0x1DB, 0x2D5, 0x2BB, 0x17F,
    0xFB, 0xF7, 0x16F, 0x1DF, 0x75, 0x35, 0x57, 0x1AF,
    0xB7, 0xBD, 0xED, 0xFF, 0x177, 0x15B, 0x16B, 0x1AD,
    0x1AB, 0x1B7, 0xF5, 0x1BD, 0x1ED, 0x55, 0x1D7, 0x2AF,
    0x2BD, 0x7D, 0xEB, 0xAD, 0xB5, 0x77, 0xDB, 0xFD,
    0x155, 0x7F, 0x1FD, 0x17D, 0xD7, 0xBB, 0xDD, 0xAB,
    0xD5, 0x1DD, 0xAF, 0x6F, 0x6D, 0x157, 0x1B5, 0x15D,
    0x175, 0x17B, 0x2AD, 0x1F7, 0x1EF, 0x1FB, 0x2BF, 0x16D,
    0x2DF, 0xB, 0x5F, 0x2F, 0x2D, 0x3, 0x3D, 0x5B,
    0x2B, 0xD, 0x1EB, 0xBF, 0x1B, 0x3B, 0xF, 0x7,
    0x3F, 0x1BF, 0x15, 0x17, 0x5, 0x37, 0x7B, 0x6B,
    0xDF, 0x5D, 0x1D5, 0x2B7, 0x1BB, 0x2B5, 0x2D7, 0x3B5,
};

constexpr size_t kPskRingSize = 4096;
constexpr size_t kPskToneFftSize = 8192;
constexpr double kPskBaud = 31.25;

} // namespace

Psk31Decoder::Psk31Decoder()
    : Decoder(DecoderMode::PSK31)
{
    reset();
}

void Psk31Decoder::reset()
{
    running_ = false;
    nco_phase_ = 0.0;
    dc_ = 0.0;
    broad_power_ = 0.0;
    tone_purity_ = 0.0;
    signal_ok_ = false;
    last_signal_time_ = -1000.0;
    lp_i1_ = lp_i2_ = lp_q1_ = lp_q2_ = 0.0;
    ring_i_.assign(kPskRingSize, 0.0f);
    ring_q_.assign(kPskRingSize, 0.0f);
    ring_pos_ = 0;
    sample_count_ = 0;
    time_ms_ = 0.0;
    prev_d_ = 0.0;
    locked_ = false;
    next_sample_time_ = 0.0;
    last_trans_time_ = -1.0;
    symbol_ms_ = 1000.0 / kPskBaud;
    varicode_ = 0;
    zero_shift_ = 0;
    snr_db_ = 0.0;
    tone_ring_.assign(kPskToneFftSize, 0.0f);
    tone_ring_pos_ = 0;
    tone_ring_fill_ = 0;
    block_count_ = 0;
    block_samples_ = 0;
    hann_.resize(kPskToneFftSize);
    for (size_t i = 0; i < kPskToneFftSize; ++i) {
        hann_[i] = static_cast<float>(0.5 * (1.0 - std::cos(
            2.0 * kPi * static_cast<double>(i) / static_cast<double>(kPskToneFftSize - 1))));
    }
    lp_alpha_ = 1.0 - std::exp(-2.0 * kPi * 80.0 / sample_rate_);
    broad_alpha_ = 1.0 - std::exp(-2.0 * kPi * 10.0 / sample_rate_);
    updateNco();
}

void Psk31Decoder::updateNco()
{
    nco_step_ = 2.0 * kPi * center_hz_ / sample_rate_;
}

void Psk31Decoder::setToneHz(double hz)
{
    center_hz_ = std::clamp(hz, 200.0, 4000.0);
    updateNco();
}

void Psk31Decoder::setAutoTone(bool enabled)
{
    auto_tone_ = enabled;
}

void Psk31Decoder::setAfc(bool enabled)
{
    afc_ = enabled;
}

void Psk31Decoder::setInvert(bool invert)
{
    invert_ = invert;
}

bool Psk31Decoder::lookupVaricode(uint32_t code, int* out_index) const
{
    for (int i = 0; i < 128; ++i) {
        if (kPskVaricode[i] == code) {
            *out_index = i;
            return true;
        }
    }
    return false;
}

void Psk31Decoder::feedBit(int bit)
{
    if (bit) {
        if (zero_shift_) {
            varicode_ <<= 1;
            zero_shift_ = 0;
        }
        varicode_ = (varicode_ << 1) | 1U;
        if (varicode_ > 0x3FFFFU) {
            varicode_ = 0;
        }
        return;
    }
    if (varicode_ == 0) {
        return;
    }
    ++zero_shift_;
    if (zero_shift_ != 2) {
        return;
    }
    int code = -1;
    const bool found = lookupVaricode(varicode_, &code);
    varicode_ = 0;
    zero_shift_ = 0;
    if (!found) {
        return;
    }
    if (code == 10 || code == 13) {
        if (text_.empty() || text_.back() != '\n') {
            appendChar('\n');
        }
    } else if (code == 8 || code == 127) {
        if (!text_.empty()) {
            text_.pop_back();
        }
        if (!current_line_.empty()) {
            current_line_.pop_back();
        }
    } else if (code >= 32 && code < 127) {
        appendChar(static_cast<char>(code));
    }
}

void Psk31Decoder::processD(double d, double t, double dt)
{
    const double T = symbol_ms_;
    if (prev_d_ != 0.0 && d != 0.0 && ((prev_d_ > 0.0) != (d > 0.0))) {
        const double frac = prev_d_ / (prev_d_ - d);
        const double tc = (t - dt) + frac * dt;
        if (!locked_) {
            locked_ = true;
            next_sample_time_ = tc + T * 0.5;
            last_trans_time_ = tc;
        } else if (tc - last_trans_time_ > T * 0.5) {
            const double boundary_base = next_sample_time_ - T * 0.5;
            const long long k = std::llround((tc - boundary_base) / T);
            const double expected = boundary_base + static_cast<double>(k) * T;
            double err = tc - expected;
            err = std::clamp(err, -T * 0.4, T * 0.4);
            next_sample_time_ += err * 0.25;
            last_trans_time_ = tc;
        }
    }
    prev_d_ = d;
    if (!locked_) {
        return;
    }
    int guard = 0;
    while (t >= next_sample_time_ && guard++ < 4) {
        const int raw_bit = d > 0.0 ? 1 : 0;
        feedBit(raw_bit ^ (invert_ ? 1 : 0));
        next_sample_time_ += T;
    }
}

void Psk31Decoder::processSample(double x, double t, double dt)
{
    dc_ += (x - dc_) * 0.0005;
    const double xa = x - dc_;
    broad_power_ += (xa * xa - broad_power_) * broad_alpha_;

    const double c = std::cos(nco_phase_);
    const double s = std::sin(nco_phase_);
    nco_phase_ += nco_step_;
    if (nco_phase_ >= 2.0 * kPi) {
        nco_phase_ -= 2.0 * kPi;
    }

    const double a = lp_alpha_;
    lp_i1_ += (xa * c - lp_i1_) * a;
    lp_i2_ += (lp_i1_ - lp_i2_) * a;
    lp_q1_ += (-xa * s - lp_q1_) * a;
    lp_q2_ += (lp_q1_ - lp_q2_) * a;
    const double i = lp_i2_;
    const double q = lp_q2_;

    ring_i_[ring_pos_] = static_cast<float>(i);
    ring_q_[ring_pos_] = static_cast<float>(q);
    ring_pos_ = (ring_pos_ + 1) % kPskRingSize;
    ++sample_count_;

    const double mag = std::hypot(i, q);
    const double rms = std::sqrt(std::max(broad_power_, 1e-12));
    const double purity = mag / rms;
    tone_purity_ = purity;
    const bool signal_ok = purity >= 0.2 && mag > 0.0005;
    if (signal_ok) {
        signal_ok_ = true;
        last_signal_time_ = t;
        // Relative to the 0.2 purity squelch threshold; positive means locked signal.
        const double inst_snr = 20.0 * std::log10(std::max(purity / 0.2, 1e-6));
        snr_db_ = std::max(inst_snr, snr_db_ - 0.02);
    } else if (!(signal_ok_ && (t - last_signal_time_) < 35.0)) {
        if (signal_ok_ || locked_) {
            locked_ = false;
            varicode_ = 0;
            zero_shift_ = 0;
            prev_d_ = 0.0;
        }
        signal_ok_ = false;
        return;
    }

    const double delay = sample_rate_ / kPskBaud;
    if (static_cast<double>(sample_count_) > delay + 2.0) {
        const double idx = static_cast<double>(sample_count_ - 1) - delay;
        const long long i0 = static_cast<long long>(std::floor(idx));
        const double frac = idx - static_cast<double>(i0);
        auto ring_index = [](long long value) -> size_t {
            long long m = value % static_cast<long long>(kPskRingSize);
            if (m < 0) {
                m += static_cast<long long>(kPskRingSize);
            }
            return static_cast<size_t>(m);
        };
        const size_t a0 = ring_index(i0);
        const size_t a1 = ring_index(i0 + 1);
        const double id = ring_i_[a0] * (1.0 - frac) + ring_i_[a1] * frac;
        const double qd = ring_q_[a0] * (1.0 - frac) + ring_q_[a1] * frac;
        const double d = i * id + q * qd;
        processD(d, t, dt);
    }
}

void Psk31Decoder::autoDetectTone()
{
    if (tone_ring_fill_ < kPskToneFftSize) {
        return;
    }
    constexpr size_t N = kPskToneFftSize;
    std::vector<std::complex<float>> buf(N);
    const size_t start = tone_ring_pos_;
    for (size_t i = 0; i < N; ++i) {
        const float sample = tone_ring_[(start + i) % N] * hann_[i];
        buf[i] = std::complex<float>(sample, 0.0f);
    }
    dsp::fft(buf, false);
    const double bin_hz = sample_rate_ / static_cast<double>(N);
    const int i0 = std::max(1, static_cast<int>(300.0 / bin_hz));
    const int i1 = std::min(static_cast<int>(N / 2 - 3), static_cast<int>(2600.0 / bin_hz));
    if (i1 <= i0 + 3) {
        return;
    }
    double sum = 0.0;
    for (int i = i0; i <= i1; ++i) {
        sum += std::norm(buf[static_cast<size_t>(i)]);
    }
    const double avg = sum / static_cast<double>(i1 - i0 + 1);
    int best_i = -1;
    double best_p = 0.0;
    for (int i = i0 + 2; i < i1; ++i) {
        const double p = std::norm(buf[static_cast<size_t>(i)]);
        const double prev = std::norm(buf[static_cast<size_t>(i - 1)]);
        const double next = std::norm(buf[static_cast<size_t>(i + 1)]);
        if (p > best_p && p >= prev && p >= next) {
            best_p = p;
            best_i = i;
        }
    }
    if (best_i < 0 || best_p < avg * 10.0) {
        return;
    }
    const double pl = std::log(std::max(static_cast<double>(std::norm(buf[static_cast<size_t>(best_i - 1)])), 1e-20));
    const double pc = std::log(std::max(static_cast<double>(std::norm(buf[static_cast<size_t>(best_i)])), 1e-20));
    const double pr = std::log(std::max(static_cast<double>(std::norm(buf[static_cast<size_t>(best_i + 1)])), 1e-20));
    const double denom = pl - 2.0 * pc + pr;
    double delta = std::fabs(denom) > 1e-12 ? 0.5 * (pl - pr) / denom : 0.0;
    delta = std::clamp(delta, -0.5, 0.5);
    const double detected = (static_cast<double>(best_i) + delta) * bin_hz;
    double next = std::fabs(detected - center_hz_) > 80.0
                      ? detected
                      : center_hz_ + (detected - center_hz_) * 0.5;
    next = std::clamp(next, 200.0, 4000.0);
    if (std::fabs(next - center_hz_) >= 0.05) {
        center_hz_ = next;
        updateNco();
    }
}

void Psk31Decoder::afcTrack()
{
    if (tone_ring_fill_ < kPskToneFftSize) {
        return;
    }
    constexpr size_t N = kPskToneFftSize;
    std::vector<std::complex<float>> buf(N);
    const size_t start = tone_ring_pos_;
    for (size_t i = 0; i < N; ++i) {
        const float sample = tone_ring_[(start + i) % N] * hann_[i];
        buf[i] = std::complex<float>(sample, 0.0f);
    }
    dsp::fft(buf, false);
    const double bin_hz = sample_rate_ / static_cast<double>(N);
    const int lo = std::max(2, static_cast<int>((center_hz_ - 60.0) / bin_hz));
    const int hi = std::min(static_cast<int>(N / 2 - 3),
                            static_cast<int>((center_hz_ + 60.0) / bin_hz) + 1);
    if (hi - lo < 3) {
        return;
    }
    int best_i = -1;
    double best_p = 0.0;
    double sum = 0.0;
    int count = 0;
    for (int i = lo; i <= hi; ++i) {
        const double p = std::norm(buf[static_cast<size_t>(i)]);
        sum += p;
        ++count;
        if (p > best_p &&
            p >= std::norm(buf[static_cast<size_t>(i - 1)]) &&
            p >= std::norm(buf[static_cast<size_t>(i + 1)])) {
            best_p = p;
            best_i = i;
        }
    }
    if (best_i < 0 || best_p < (sum / std::max(1, count)) * 6.0) {
        return;
    }
    const double pl = std::log(std::max(static_cast<double>(std::norm(buf[static_cast<size_t>(best_i - 1)])), 1e-20));
    const double pc = std::log(std::max(static_cast<double>(std::norm(buf[static_cast<size_t>(best_i)])), 1e-20));
    const double pr = std::log(std::max(static_cast<double>(std::norm(buf[static_cast<size_t>(best_i + 1)])), 1e-20));
    const double denom = pl - 2.0 * pc + pr;
    double delta = std::fabs(denom) > 1e-12 ? 0.5 * (pl - pr) / denom : 0.0;
    delta = std::clamp(delta, -0.5, 0.5);
    const double detected = (static_cast<double>(best_i) + delta) * bin_hz;
    const double diff = detected - center_hz_;
    if (!std::isfinite(detected) || std::fabs(diff) > 15.0 || std::fabs(diff) < 0.1) {
        return;
    }
    center_hz_ = std::clamp(center_hz_ + diff * 0.35, 200.0, 4000.0);
    updateNco();
}

void Psk31Decoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_)) {
        sample_rate_ = static_cast<double>(sample_rate);
        reset();
    }
    running_ = true;
    const double dt = 1000.0 / sample_rate_;
    for (size_t i = 0; i < count; ++i) {
        tone_ring_[tone_ring_pos_] = mono[i];
        tone_ring_pos_ = (tone_ring_pos_ + 1) % kPskToneFftSize;
        if (tone_ring_fill_ < kPskToneFftSize) {
            ++tone_ring_fill_;
        }
        time_ms_ += dt;
        processSample(static_cast<double>(mono[i]), time_ms_, dt);
        ++block_samples_;
        if (block_samples_ >= 1024) {
            block_samples_ = 0;
            ++block_count_;
            if (auto_tone_ && (block_count_ % 24) == 0) {
                autoDetectTone();
            }
            if (afc_ && (block_count_ % 12) == 0) {
                afcTrack();
            }
        }
    }
}

DecoderStatus Psk31Decoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::PSK31;
    st.running = running_;
    st.tone_hz = center_hz_;
    st.baud = kPskBaud;
    st.snr_db = snr_db_;
    if (!running_) {
        st.status = "idle";
    } else if (locked_) {
        st.status = auto_tone_ ? "decoding (locked, auto tone)" : "decoding (locked)";
    } else {
        st.status = auto_tone_ ? "searching (auto tone)" : "searching";
    }
    return st;
}

// --- NAVTEX / SITOR-B ---

namespace {

struct NavtexCodeChar {
    uint8_t code;
    char ch;
};

const NavtexCodeChar kNavtexLtrs[] = {
    {0x47, 'A'}, {0x72, 'B'}, {0x1D, 'C'}, {0x53, 'D'}, {0x56, 'E'}, {0x1B, 'F'},
    {0x35, 'G'}, {0x69, 'H'}, {0x4D, 'I'}, {0x17, 'J'}, {0x1E, 'K'}, {0x65, 'L'},
    {0x39, 'M'}, {0x59, 'N'}, {0x71, 'O'}, {0x2D, 'P'}, {0x2E, 'Q'}, {0x55, 'R'},
    {0x4B, 'S'}, {0x74, 'T'}, {0x4E, 'U'}, {0x3C, 'V'}, {0x27, 'W'}, {0x3A, 'X'},
    {0x2B, 'Y'}, {0x63, 'Z'}, {0x78, '\n'}, {0x6C, '\n'}, {0x5C, ' '},
};

const NavtexCodeChar kNavtexFigs[] = {
    {0x2D, '0'}, {0x2E, '1'}, {0x27, '2'}, {0x56, '3'}, {0x55, '4'}, {0x74, '5'},
    {0x2B, '6'}, {0x4E, '7'}, {0x4D, '8'}, {0x71, '9'}, {0x17, '\''}, {0x1B, '!'},
    {0x1D, ':'}, {0x1E, '('}, {0x35, '&'}, {0x39, '.'}, {0x3A, '/'}, {0x3C, '='},
    {0x47, '-'}, {0x53, '$'}, {0x59, ','}, {0x63, '+'}, {0x65, ')'}, {0x69, '#'},
    {0x72, '?'}, {0x78, '\n'}, {0x6C, '\n'}, {0x5C, ' '},
};

int navtexPopcount7(uint8_t v)
{
    int c = 0;
    uint8_t x = static_cast<uint8_t>(v & 0x7FU);
    while (x != 0) {
        c += x & 1;
        x >>= 1;
    }
    return c;
}

const char* navtexTypeTitle(char type)
{
    switch (type) {
    case 'A': return "Navigational warning";
    case 'B': return "Meteorological warning";
    case 'C': return "Ice report";
    case 'D': return "Search and rescue";
    case 'E': return "Meteorological forecast";
    case 'F': return "Pilot service";
    case 'G': return "AIS service";
    case 'H': return "LORAN-C";
    case 'J': return "SATNAV";
    case 'K': return "Other navigational";
    default: return "Other message";
    }
}

NavtexPriority navtexTypePriority(char type)
{
    if (type == 'D') {
        return NavtexPriority::Critical;
    }
    if (type == 'A' || type == 'B' || type == 'K') {
        return NavtexPriority::Warning;
    }
    return NavtexPriority::Info;
}

std::string navtexUpper(std::string text)
{
    for (char& c : text) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return text;
}

bool navtexHasWord(const std::string& upper, const char* word)
{
    const std::string w(word);
    size_t pos = 0;
    while ((pos = upper.find(w, pos)) != std::string::npos) {
        const bool left_ok = pos == 0 ||
            !std::isalnum(static_cast<unsigned char>(upper[pos - 1]));
        const size_t end = pos + w.size();
        const bool right_ok = end >= upper.size() ||
            !std::isalnum(static_cast<unsigned char>(upper[end]));
        if (left_ok && right_ok) {
            return true;
        }
        pos = end;
    }
    return false;
}

void navtexTrimRight(std::string& s)
{
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) {
        s.pop_back();
    }
}

std::string navtexNormalizeBody(const std::string& body)
{
    std::vector<std::string> lines;
    std::string cur;
    for (char c : body) {
        if (c == '\n') {
            navtexTrimRight(cur);
            lines.push_back(cur);
            cur.clear();
        } else if (c != '\r') {
            cur.push_back(c);
        }
    }
    navtexTrimRight(cur);
    lines.push_back(cur);

    std::string out;
    int empty_run = 0;
    for (const std::string& line : lines) {
        if (line.empty()) {
            ++empty_run;
            if (empty_run > 1) {
                continue;
            }
        } else {
            empty_run = 0;
        }
        if (!out.empty()) {
            out.push_back('\n');
        }
        out += line;
    }
    while (!out.empty() && out.back() == '\n') {
        out.pop_back();
    }
    return out;
}

} // namespace

NavtexDecoder::NavtexDecoder()
    : Decoder(DecoderMode::NAVTEX)
{
    freq_hist_.assign(640, 0);
    reset();
}

void NavtexDecoder::reset()
{
    running_ = false;
    std::fill(freq_hist_.begin(), freq_hist_.end(), 0);
    hist_tick_ = 0;
    hist_blocks_ = 0;
    dc_ = 0.0;
    amp_ = 0.01;
    sign_ = 1;
    prev_y_ = 0.0;
    last_cross_time_ = -1.0;
    freq_ = 700.0;
    freq_smoothed_ = 700.0;
    time_ms_ = 0.0;
    bit_ms_ = 10.0;
    prev_line_ = 1;
    last_soft_ = 0.0;
    bit_locked_ = false;
    next_bit_time_ = 0.0;
    last_trans_time_ = -1.0;
    total_bits_ = 0;
    shift_ = 0;
    std::fill(std::begin(softs_), std::end(softs_), 0.0);
    soft_count_ = 0;
    std::fill(std::begin(phase_runs_), std::end(phase_runs_), 0);
    phase_locked_ = -1;
    history_.clear();
    slot_index_ = 0;
    std::fill(std::begin(block_match_count_), std::end(block_match_count_), 0);
    emit_phase_ = -1;
    fig_ = false;
    rx_active_ = false;
    rx_buf_.clear();
    block_samples_ = 0;
}

void NavtexDecoder::setMarkHz(double hz)
{
    mark_hz_ = std::clamp(hz, 200.0, 5000.0);
}

void NavtexDecoder::setSpaceHz(double hz)
{
    space_hz_ = std::clamp(hz, 200.0, 5000.0);
}

void NavtexDecoder::setAutoTone(bool enabled)
{
    auto_tone_ = enabled;
}

void NavtexDecoder::setInvert(bool invert)
{
    invert_ = invert;
}

bool NavtexDecoder::decodeWord(const double* softs, size_t count, uint8_t* out_code, bool* out_valid) const
{
    if (count < 7) {
        return false;
    }
    int bits[7];
    int ones = 0;
    for (int i = 0; i < 7; ++i) {
        bits[i] = softs[i] >= 0.0 ? 1 : 0;
        ones += bits[i];
    }
    bool raw_valid = false;
    if (ones == 4) {
        raw_valid = true;
    } else if (ones == 3) {
        int idx = -1;
        double best = -1e300;
        for (int i = 0; i < 7; ++i) {
            if (bits[i] == 0 && softs[i] > best) {
                best = softs[i];
                idx = i;
            }
        }
        if (idx < 0) {
            return false;
        }
        bits[idx] = 1;
    } else if (ones == 5) {
        int idx = -1;
        double best = 1e300;
        for (int i = 0; i < 7; ++i) {
            if (bits[i] == 1 && softs[i] < best) {
                best = softs[i];
                idx = i;
            }
        }
        if (idx < 0) {
            return false;
        }
        bits[idx] = 0;
    } else {
        return false;
    }
    uint8_t code = 0;
    for (int i = 0; i < 7; ++i) {
        code = static_cast<uint8_t>((code << 1) | bits[i]);
    }
    *out_code = static_cast<uint8_t>(code & 0x7FU);
    *out_valid = raw_valid;
    return true;
}

void NavtexDecoder::slot(uint8_t code, bool raw_valid)
{
    // SITOR-B sends every character twice: blocks of five characters are
    // followed by their five repeats, so matches with the word 5 slots back
    // are dense during the repeat half (5 consecutive residues mod 10) and
    // only accidental during the first half. Lock onto the repeat half and
    // emit each character exactly once.
    bool match = false;
    if (history_.size() >= 5) {
        const Word& prev = history_[0];
        if (prev.code == code && (prev.raw_valid || raw_valid)) {
            match = true;
        }
    }
    const uint64_t k = slot_index_;
    if (match) {
        ++block_match_count_[k % 10];
    }
    if (emit_phase_ < 0 && k + 1 >= 20) {
        int best_p = -1;
        uint32_t best_sum = 0;
        for (int p = 0; p < 10; ++p) {
            uint32_t sum = 0;
            for (int i = 0; i < 5; ++i) {
                sum += block_match_count_[(p + i) % 10];
            }
            if (sum > best_sum) {
                best_sum = sum;
                best_p = p;
            }
        }
        if (best_p >= 0 && best_sum >= 10) {
            emit_phase_ = best_p;
        }
    }
    if (match && emit_phase_ >= 0) {
        const uint64_t offset = (k % 10 + 10 - static_cast<uint64_t>(emit_phase_)) % 10;
        if (offset < 5) {
            outputCode(code);
        }
    }
    history_.push_back(Word{code, raw_valid});
    if (history_.size() > 5) {
        history_.erase(history_.begin());
    }
    ++slot_index_;
}

char NavtexDecoder::translateCode(uint8_t code) const
{
    const NavtexCodeChar* table = fig_ ? kNavtexFigs : kNavtexLtrs;
    const size_t count = fig_ ? (sizeof(kNavtexFigs) / sizeof(kNavtexFigs[0]))
                              : (sizeof(kNavtexLtrs) / sizeof(kNavtexLtrs[0]));
    for (size_t i = 0; i < count; ++i) {
        if (table[i].code == code) {
            return table[i].ch;
        }
    }
    return '\0';
}

void NavtexDecoder::outputCode(uint8_t code)
{
    if (code == 0x5A) {
        fig_ = false;
        return;
    }
    if (code == 0x36) {
        fig_ = true;
        return;
    }
    if (code == 0x0F || code == 0x33 || code == 0x66) {
        return;
    }
    const char ch = translateCode(code);
    if (ch == '\0') {
        return;
    }
    appendChar(ch);
    feedParser(ch);
}

void NavtexDecoder::feedParser(char ch)
{
    const char up = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    if (!rx_active_) {
        rx_buf_.push_back(up);
        if (rx_buf_.size() > 16) {
            rx_buf_.erase(0, rx_buf_.size() - 16);
        }
        const size_t idx = rx_buf_.find("ZCZC");
        if (idx != std::string::npos) {
            rx_active_ = true;
            rx_buf_ = rx_buf_.substr(idx + 4);
        }
        return;
    }
    rx_buf_.push_back(up);
    if (rx_buf_.size() > 6000) {
        rx_active_ = false;
        rx_buf_.clear();
        return;
    }
    const size_t restart = rx_buf_.find("ZCZC");
    if (restart != std::string::npos) {
        rx_buf_ = rx_buf_.substr(restart + 4);
        return;
    }
    const size_t end = rx_buf_.find("NNNN");
    if (end != std::string::npos) {
        const std::string raw = rx_buf_.substr(0, end);
        rx_active_ = false;
        rx_buf_.clear();
        handleMessage(raw);
    }
}

void NavtexDecoder::handleMessage(std::string raw)
{
    raw.erase(std::remove(raw.begin(), raw.end(), '\r'), raw.end());
    size_t first = 0;
    while (first < raw.size() &&
           std::isspace(static_cast<unsigned char>(raw[first]))) {
        ++first;
    }
    const std::string s = first < raw.size() ? raw.substr(first) : std::string();

    std::string station = "?";
    char type = '?';
    std::string serial;
    std::string body = s;
    bool parsed = false;
    size_t i = 0;
    if (i < s.size() && std::isupper(static_cast<unsigned char>(s[i]))) {
        station.assign(1, s[i]);
        ++i;
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
            ++i;
        }
        if (i < s.size() && std::isupper(static_cast<unsigned char>(s[i]))) {
            type = s[i];
            ++i;
            while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) {
                ++i;
            }
            if (i + 1 < s.size() &&
                std::isdigit(static_cast<unsigned char>(s[i])) &&
                std::isdigit(static_cast<unsigned char>(s[i + 1]))) {
                serial = s.substr(i, 2);
                i += 2;
                body = s.substr(i);
                parsed = true;
            }
        }
    }
    if (!parsed) {
        std::string compact;
        for (char c : s) {
            if (std::isalnum(static_cast<unsigned char>(c))) {
                compact.push_back(static_cast<char>(
                    std::toupper(static_cast<unsigned char>(c))));
            }
        }
        if (compact.size() >= 4 && std::isupper(static_cast<unsigned char>(compact[0])) &&
            std::isupper(static_cast<unsigned char>(compact[1])) &&
            std::isdigit(static_cast<unsigned char>(compact[2])) &&
            std::isdigit(static_cast<unsigned char>(compact[3]))) {
            station.assign(1, compact[0]);
            type = compact[1];
            serial = compact.substr(2, 2);
            const size_t pos = s.find(serial);
            body = pos != std::string::npos ? s.substr(pos + serial.size()) : s;
        }
    }

    size_t b0 = 0;
    while (b0 < body.size() && (body[b0] == ' ' || body[b0] == '\t' || body[b0] == '\n')) {
        ++b0;
    }
    body = b0 < body.size() ? body.substr(b0) : std::string();
    body = navtexNormalizeBody(body);
    if (body.empty()) {
        body = "(no body)";
    }

    NavtexPriority priority = navtexTypePriority(type);
    const std::string upper_body = navtexUpper(body);
    if (upper_body.find("MAYDAY") != std::string::npos ||
        upper_body.find("DISTRESS") != std::string::npos ||
        upper_body.find("SEARCH AND RESCUE") != std::string::npos ||
        upper_body.find("PAN PAN") != std::string::npos ||
        upper_body.find("TSUNAMI") != std::string::npos ||
        upper_body.find("URGENT") != std::string::npos ||
        navtexHasWord(upper_body, "SAR")) {
        priority = NavtexPriority::Critical;
    } else if (priority != NavtexPriority::Critical &&
               (navtexHasWord(upper_body, "GALE") ||
                navtexHasWord(upper_body, "STORM") ||
                navtexHasWord(upper_body, "HURRICANE") ||
                navtexHasWord(upper_body, "TYPHOON") ||
                navtexHasWord(upper_body, "CYCLONE") ||
                navtexHasWord(upper_body, "WARNING"))) {
        priority = NavtexPriority::Warning;
    }

    for (NavtexMessage& existing : messages_) {
        if (existing.station == station && existing.type == type &&
            existing.serial == serial && existing.body == body) {
            ++existing.repeats;
            return;
        }
    }
    NavtexMessage msg;
    msg.station = station;
    msg.type = type;
    msg.serial = serial;
    msg.body = body;
    msg.type_title = navtexTypeTitle(type);
    msg.priority = priority;
    msg.repeats = 1;
    messages_.push_back(msg);
    if (messages_.size() > 100) {
        messages_.erase(messages_.begin());
    }
}

void NavtexDecoder::feedBit(int bit, double soft)
{
    ++total_bits_;
    for (int i = 0; i < 6; ++i) {
        softs_[i] = softs_[i + 1];
    }
    softs_[6] = soft;
    if (soft_count_ < 7) {
        ++soft_count_;
    }
    shift_ = static_cast<uint8_t>(((shift_ << 1) | (bit ? 1 : 0)) & 0x7F);
    if (total_bits_ < 7) {
        return;
    }
    const int phase = static_cast<int>(total_bits_ % 7);
    const int weight = navtexPopcount7(shift_);
    if (phase_locked_ < 0) {
        if (weight == 4) {
            ++phase_runs_[phase];
        } else {
            phase_runs_[phase] = 0;
        }
        if (phase_runs_[phase] >= 8) {
            phase_locked_ = phase;
            uint8_t code = 0;
            bool valid = false;
            if (decodeWord(softs_, 7, &code, &valid)) {
                slot(code, valid);
            }
        }
    } else if (phase == phase_locked_) {
        uint8_t code = 0;
        bool valid = false;
        if (decodeWord(softs_, 7, &code, &valid)) {
            slot(code, valid);
        }
    }
}

void NavtexDecoder::processSoft(double soft, double t, double dt)
{
    const int bit = soft >= 0.0 ? 1 : 0;
    if (prev_line_ != bit) {
        const double tc = t - dt * 0.5;
        if (!bit_locked_) {
            bit_locked_ = true;
            next_bit_time_ = tc + bit_ms_ * 0.5;
            last_trans_time_ = tc;
        } else if (tc - last_trans_time_ > bit_ms_ * 0.4) {
            const double base = next_bit_time_ - bit_ms_ * 0.5;
            const double k = std::llround((tc - base) / bit_ms_);
            const double expected = base + k * bit_ms_;
            double err = tc - expected;
            err = std::clamp(err, -bit_ms_ * 0.4, bit_ms_ * 0.4);
            next_bit_time_ += err * 0.3;
            last_trans_time_ = tc;
        }
    }
    prev_line_ = bit;
    if (!bit_locked_) {
        return;
    }
    int guard = 0;
    while (t >= next_bit_time_ && guard++ < 4) {
        feedBit(bit, soft);
        next_bit_time_ += bit_ms_;
    }
}

void NavtexDecoder::processSample(double x, double t, double dt)
{
    dc_ += (x - dc_) * 0.0005;
    const double y = x - dc_;
    const double a = std::fabs(y);
    if (a > amp_) {
        amp_ = a;
    } else {
        amp_ *= 0.99995;
    }
    const double thr = std::max(amp_ * 0.25, 0.003);

    if (sign_ < 0) {
        if (y > thr) {
            const double prev = prev_y_;
            const double denom = y - prev;
            const double t_cross = std::fabs(denom) > 1e-12
                                       ? t - dt * y / denom
                                       : t;
            if (last_cross_time_ >= 0.0) {
                const double period = t_cross - last_cross_time_;
                if (period > 0.15 && period < 6.0) {
                    const double f = 1000.0 / period;
                    freq_ = f;
                    freq_smoothed_ += (f - freq_smoothed_) * 0.45;
                }
            }
            last_cross_time_ = t_cross;
            sign_ = 1;
        }
    } else if (y < -thr) {
        sign_ = -1;
    }
    prev_y_ = y;

    const bool valid = last_cross_time_ >= 0.0 && (t - last_cross_time_) < 8.0 &&
                       amp_ > 0.003;
    if (auto_tone_ && valid) {
        ++hist_tick_;
        if (hist_tick_ >= 64) {
            hist_tick_ = 0;
            const double fh = freq_smoothed_;
            if (fh >= 300.0 && fh < 3500.0) {
                const size_t idx = static_cast<size_t>((fh - 300.0) / 5.0);
                if (idx < freq_hist_.size()) {
                    ++freq_hist_[idx];
                }
            }
        }
    }
    double soft = last_soft_;
    if (valid) {
        const double f = freq_smoothed_;
        const double d_mark = std::fabs(f - mark_hz_);
        const double d_space = std::fabs(f - space_hz_);
        const double shift = std::fabs(space_hz_ - mark_hz_);
        if (std::min(d_mark, d_space) <= std::max(shift, 250.0)) {
            soft = (d_space - d_mark) / std::max(shift, 1.0);
            soft = std::clamp(soft, -1.0, 1.0);
            if (invert_) {
                soft = -soft;
            }
            last_soft_ = soft;
        }
    }
    processSoft(soft, t, dt);
}

void NavtexDecoder::autoDetectTone()
{
    if (!auto_tone_) {
        return;
    }
    constexpr double kBinHz = 5.0;
    const size_t n = freq_hist_.size();
    std::vector<double> sm(n, 0.0);
    double total = 0.0;
    for (size_t i = 0; i < n; ++i) {
        const double v = static_cast<double>(freq_hist_[i]) +
                         (i > 0 ? freq_hist_[i - 1] : 0) +
                         (i + 1 < n ? freq_hist_[i + 1] : 0);
        sm[i] = v;
        total += static_cast<double>(freq_hist_[i]);
    }
    std::fill(freq_hist_.begin(), freq_hist_.end(), 0);
    if (total < 24.0) {
        return;
    }
    size_t best_i = 0;
    double best_v = 0.0;
    for (size_t i = 2; i + 2 < n; ++i) {
        if (sm[i] > best_v) {
            best_v = sm[i];
            best_i = i;
        }
    }
    if (best_v < total * 0.12) {
        return;
    }
    const size_t min_d = std::max<size_t>(2, static_cast<size_t>(std::llround(110.0 / kBinHz)));
    const size_t max_d = static_cast<size_t>(std::llround(240.0 / kBinHz));
    size_t second_i = 0;
    double second_v = 0.0;
    bool found_second = false;
    for (size_t d = min_d; d <= max_d; ++d) {
        for (long long sign : {-1LL, 1LL}) {
            long long j = static_cast<long long>(best_i) + sign * static_cast<long long>(d);
            if (j < 2 || static_cast<size_t>(j) + 2 >= n) {
                continue;
            }
            if (sm[static_cast<size_t>(j)] > second_v) {
                second_v = sm[static_cast<size_t>(j)];
                second_i = static_cast<size_t>(j);
                found_second = true;
            }
        }
    }
    if (!found_second || second_v < total * 0.08) {
        return;
    }
    auto centroid = [&](size_t idx) {
        double sw = 0.0;
        double sf = 0.0;
        const size_t lo = idx > 3 ? idx - 3 : 0;
        const size_t hi = std::min(n - 1, idx + 3);
        for (size_t k = lo; k <= hi; ++k) {
            sw += static_cast<double>(freq_hist_[k]);
            sf += static_cast<double>(freq_hist_[k]) * static_cast<double>(k);
        }
        return (sw > 0.0 ? sf / sw : static_cast<double>(idx)) * kBinHz + 300.0;
    };
    const double f1 = centroid(best_i);
    const double f2 = centroid(second_i);
    const double lo = std::min(f1, f2);
    const double hi = std::max(f1, f2);
    if (hi - lo < 110.0 || hi - lo > 340.0) {
        return;
    }
    const double mark = mark_hz_ <= space_hz_ ? lo : hi;
    const double space = mark_hz_ <= space_hz_ ? hi : lo;
    mark_hz_ = std::clamp(std::round(mark), 200.0, 5000.0);
    space_hz_ = std::clamp(std::round(space), 200.0, 5000.0);
}

void NavtexDecoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_)) {
        sample_rate_ = static_cast<double>(sample_rate);
        reset();
    }
    running_ = true;
    const double dt = 1000.0 / sample_rate_;
    for (size_t i = 0; i < count; ++i) {
        time_ms_ += dt;
        processSample(static_cast<double>(mono[i]), time_ms_, dt);
        ++block_samples_;
        if (block_samples_ >= 1024) {
            block_samples_ = 0;
            ++hist_blocks_;
            if (auto_tone_ && (hist_blocks_ % 48) == 0) {
                autoDetectTone();
            }
        }
    }
}

DecoderStatus NavtexDecoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::NAVTEX;
    st.running = running_;
    st.tone_hz = 0.5 * (mark_hz_ + space_hz_);
    st.baud = 100.0;
    st.shift_hz = std::fabs(space_hz_ - mark_hz_);
    if (!running_) {
        st.status = "idle";
    } else if (phase_locked_ < 0) {
        st.status = "searching";
    } else {
        st.status = "decoding (framed)";
    }
    return st;
}

// --- APRS / AX.25 1200 baud AFSK ---

namespace {

std::string aprsTrim(const std::string& s)
{
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return s.substr(b, e - b);
}

bool aprsDigits(const std::string& s, size_t pos, size_t count)
{
    if (pos + count > s.size()) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!std::isdigit(static_cast<unsigned char>(s[pos + i]))) {
            return false;
        }
    }
    return true;
}

uint16_t aprsCrc16(const uint8_t* bytes, size_t len)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(bytes[i] & 0xFF);
        for (int j = 0; j < 8; ++j) {
            if ((crc & 1U) != 0) {
                crc = static_cast<uint16_t>((crc >> 1) ^ 0x8408U);
            } else {
                crc = static_cast<uint16_t>(crc >> 1);
            }
        }
    }
    return static_cast<uint16_t>(~crc & 0xFFFFU);
}

bool aprsBitsToBytes(const std::vector<uint8_t>& bits, std::vector<uint8_t>* out)
{
    if (bits.size() < 8 || (bits.size() & 7U) != 0) {
        return false;
    }
    out->assign(bits.size() / 8, 0);
    for (size_t i = 0; i < out->size(); ++i) {
        uint8_t v = 0;
        for (int j = 0; j < 8; ++j) {
            v = static_cast<uint8_t>(v | ((bits[i * 8 + static_cast<size_t>(j)] & 1U) << j));
        }
        (*out)[i] = v;
    }
    return true;
}

bool aprsParseWeather(const std::string& text, bool force, AprsWeather* out)
{
    if (text.empty()) {
        return false;
    }
    AprsWeather w;
    int count = 0;
    size_t i = 0;
    while (i < text.size()) {
        const char key = text[i];
        const bool is_key = key == 'g' || key == 't' || key == 'r' || key == 'p' ||
                            key == 'P' || key == 'h' || key == 'b';
        if (is_key) {
            size_t j = i + 1;
            bool neg = false;
            if (j < text.size() && text[j] == '-') {
                neg = true;
                ++j;
            }
            const size_t digits_start = j;
            while (j < text.size() &&
                   std::isdigit(static_cast<unsigned char>(text[j])) &&
                   j - digits_start < 5) {
                ++j;
            }
            const size_t dlen = j - digits_start;
            if (dlen >= 2) {
                int val = 0;
                for (size_t k = digits_start; k < j; ++k) {
                    val = val * 10 + (text[k] - '0');
                }
                if (neg) {
                    val = -val;
                }
                bool used = false;
                if (key == 'g' && val >= 0 && val <= 999) {
                    w.has_gust_mph = true;
                    w.gust_mph = val;
                    used = true;
                } else if (key == 't' && val >= -100 && val <= 150) {
                    w.has_temp_f = true;
                    w.temp_f = val;
                    used = true;
                } else if (key == 'r' && val >= 0 && val <= 999) {
                    w.has_rain_1h = true;
                    w.rain_1h = val;
                    used = true;
                } else if (key == 'p' && val >= 0 && val <= 999) {
                    w.has_rain_24h = true;
                    w.rain_24h = val;
                    used = true;
                } else if (key == 'P' && val >= 0 && val <= 999) {
                    w.has_rain_midnight = true;
                    w.rain_midnight = val;
                    used = true;
                } else if (key == 'h' && val >= 0 && val <= 100) {
                    w.has_humidity = true;
                    w.humidity = val;
                    used = true;
                } else if (key == 'b' && dlen >= 4) {
                    w.has_pressure_hpa = true;
                    w.pressure_hpa = dlen >= 5 ? static_cast<double>(val) / 10.0
                                               : static_cast<double>(val);
                    used = true;
                }
                if (used) {
                    ++count;
                    i = j;
                    continue;
                }
            }
        }
        ++i;
    }
    if (count == 0 || (!force && count < 2)) {
        return false;
    }
    *out = w;
    return true;
}

std::string aprsWeatherSummary(const AprsWeather& w)
{
    std::string out;
    auto add = [&out](const std::string& part) {
        if (!out.empty()) {
            out += " ";
        }
        out += part;
    };
    char buf[64];
    if (w.has_temp_f) {
        const double c = (static_cast<double>(w.temp_f) - 32.0) * 5.0 / 9.0;
        std::snprintf(buf, sizeof(buf), "%.1fC/%dF", c, w.temp_f);
        add(buf);
    }
    if (w.has_humidity) {
        std::snprintf(buf, sizeof(buf), "hum=%d%%", w.humidity);
        add(buf);
    }
    if (w.has_pressure_hpa) {
        std::snprintf(buf, sizeof(buf), "%.1fhPa", w.pressure_hpa);
        add(buf);
    }
    if (w.has_gust_mph) {
        std::snprintf(buf, sizeof(buf), "gust=%dmph", w.gust_mph);
        add(buf);
    }
    if (w.has_rain_1h) {
        std::snprintf(buf, sizeof(buf), "r1h=%.2fin", static_cast<double>(w.rain_1h) / 100.0);
        add(buf);
    }
    if (w.has_rain_24h) {
        std::snprintf(buf, sizeof(buf), "r24h=%.2fin", static_cast<double>(w.rain_24h) / 100.0);
        add(buf);
    }
    if (w.has_rain_midnight) {
        std::snprintf(buf, sizeof(buf), "rmid=%.2fin",
                      static_cast<double>(w.rain_midnight) / 100.0);
        add(buf);
    }
    return out;
}

bool aprsParsePosition(const std::string& info, AprsPosition* out)
{
    if (info.empty()) {
        return false;
    }
    const char type = info[0];
    if (type != '!' && type != '=' && type != '/' && type != '@') {
        return false;
    }
    std::string s = info.substr(1);
    std::string timestamp;
    if (type == '/' || type == '@') {
        if (s.size() < 7) {
            return false;
        }
        timestamp = s.substr(0, 7);
        s = s.substr(7);
    }
    if (s.size() >= 19 && aprsDigits(s, 0, 2) && aprsDigits(s, 2, 2) && s[4] == '.' &&
        aprsDigits(s, 5, 2) && (s[7] == 'N' || s[7] == 'S') &&
        aprsDigits(s, 9, 3) && aprsDigits(s, 12, 2) && s[14] == '.' &&
        aprsDigits(s, 15, 2) && (s[17] == 'E' || s[17] == 'W')) {
        double lat = static_cast<double>(std::stoi(s.substr(0, 2))) +
                     std::stod(s.substr(2, 5)) / 60.0;
        double lon = static_cast<double>(std::stoi(s.substr(9, 3))) +
                     std::stod(s.substr(12, 5)) / 60.0;
        if (s[7] == 'S') {
            lat = -lat;
        }
        if (s[17] == 'W') {
            lon = -lon;
        }
        AprsPosition pos;
        pos.lat = lat;
        pos.lon = lon;
        pos.compressed = false;
        pos.table = s[8];
        pos.symbol = s[18];
        pos.comment = s.substr(19);
        pos.timestamp = timestamp;
        pos.has_weather = aprsParseWeather(pos.comment, pos.symbol == '_', &pos.weather);
        *out = pos;
        return true;
    }
    // APRS compressed position: table + 4 base-91 lat + 4 base-91 lon + symbol.
    if (s.size() >= 10) {
        bool ok = true;
        for (size_t i = 1; i <= 8; ++i) {
            const unsigned char code = static_cast<unsigned char>(s[i]);
            if (code < 33 || code > 123) {
                ok = false;
                break;
            }
        }
        if (ok) {
            long long latv = 0;
            long long lonv = 0;
            for (int i = 0; i < 4; ++i) {
                latv = latv * 91 +
                       (static_cast<unsigned char>(s[1 + static_cast<size_t>(i)]) - 33);
                lonv = lonv * 91 +
                       (static_cast<unsigned char>(s[5 + static_cast<size_t>(i)]) - 33);
            }
            const double lat = 90.0 - static_cast<double>(latv) / 380926.0;
            const double lon = -180.0 + static_cast<double>(lonv) / 190463.0;
            if (lat >= -90.0 && lat <= 90.0 && lon >= -180.0 && lon <= 180.0) {
                AprsPosition pos;
                pos.lat = lat;
                pos.lon = lon;
                pos.compressed = true;
                pos.table = s[0];
                pos.symbol = s[9];
                pos.comment = s.substr(10);
                pos.timestamp = timestamp;
                pos.has_weather = aprsParseWeather(pos.comment, pos.symbol == '_', &pos.weather);
                *out = pos;
                return true;
            }
        }
    }
    return false;
}

bool aprsParseMessage(const std::string& info, AprsMessage* out)
{
    if (info.size() < 11 || info[0] != ':' || info[10] != ':') {
        return false;
    }
    const std::string to = aprsTrim(info.substr(1, 9));
    if (to.empty()) {
        return false;
    }
    std::string text = info.substr(11);
    std::string msg_id;
    const size_t brace = text.rfind('{');
    if (brace != std::string::npos) {
        msg_id = aprsTrim(text.substr(brace + 1));
        text = text.substr(0, brace);
    }
    text = aprsTrim(text);
    std::string kind = "msg";
    auto startsWithNoCase = [&text](const char* prefix) {
        const size_t n = std::strlen(prefix);
        if (text.size() < n) {
            return false;
        }
        for (size_t i = 0; i < n; ++i) {
            if (std::tolower(static_cast<unsigned char>(text[i])) != prefix[i]) {
                return false;
            }
        }
        return true;
    };
    if (startsWithNoCase("ack")) {
        kind = "ack";
    } else if (startsWithNoCase("rej")) {
        kind = "rej";
    }
    out->to = to;
    out->text = text;
    out->msg_id = msg_id;
    out->kind = kind;
    return true;
}

bool aprsParseObject(const std::string& info, AprsObject* out)
{
    if (info.empty()) {
        return false;
    }
    if (info[0] == ';') {
        if (info.size() < 18) {
            return false;
        }
        const std::string name = aprsTrim(info.substr(1, 9));
        if (name.empty()) {
            return false;
        }
        AprsPosition pos;
        if (!aprsParsePosition("!" + info.substr(18), &pos)) {
            return false;
        }
        out->name = name;
        out->alive = info[10];
        out->position = pos;
        return true;
    }
    if (info[0] == ')') {
        size_t end = std::string::npos;
        for (size_t i = 1; i < info.size(); ++i) {
            if (info[i] == '!' || info[i] == '_') {
                end = i;
                break;
            }
        }
        if (end == std::string::npos || end <= 1) {
            return false;
        }
        const std::string name = aprsTrim(info.substr(1, end - 1));
        if (name.empty()) {
            return false;
        }
        AprsPosition pos;
        if (!aprsParsePosition("!" + info.substr(end + 1), &pos)) {
            return false;
        }
        out->name = name;
        out->alive = info[end] == '!';
        out->position = pos;
        return true;
    }
    return false;
}

bool aprsParseTelemetry(const std::string& info, AprsTelemetry* out)
{
    if (info.rfind("T#", 0) != 0) {
        return false;
    }
    const std::string body = info.substr(2);
    const size_t hash = body.find('#');
    const std::string values = hash == std::string::npos ? body : body.substr(0, hash);
    const std::string digital = hash == std::string::npos ? std::string()
                                                          : aprsTrim(body.substr(hash + 1));
    std::vector<int> analog;
    size_t start = 0;
    while (start <= values.size()) {
        const size_t comma = values.find(',', start);
        const std::string tok = aprsTrim(comma == std::string::npos
                                             ? values.substr(start)
                                             : values.substr(start, comma - start));
        if (!tok.empty()) {
            char* endp = nullptr;
            const long val = std::strtol(tok.c_str(), &endp, 10);
            if (endp != nullptr && *endp == '\0') {
                analog.push_back(static_cast<int>(val));
            }
        }
        if (comma == std::string::npos) {
            break;
        }
        start = comma + 1;
    }
    if (analog.empty()) {
        return false;
    }
    out->analog = analog;
    out->digital = digital;
    return true;
}

struct AprsAx25 {
    std::string src;
    std::string dest;
    std::vector<std::string> path;
    std::string info;
};

bool aprsParseAx25(const std::vector<uint8_t>& bytes, AprsAx25* out)
{
    if (bytes.size() < 18) {
        return false;
    }
    const size_t fcs_start = bytes.size() - 2;
    struct Addr {
        std::string call;
        int ssid = 0;
        bool last = false;
        bool has_repeated = false;
    };
    std::vector<Addr> addrs;
    size_t pos = 0;
    while (pos + 7 <= fcs_start && addrs.size() < 12) {
        std::string call(6, ' ');
        for (size_t i = 0; i < 6; ++i) {
            call[i] = static_cast<char>(bytes[pos + i] >> 1);
        }
        call = aprsTrim(call);
        const uint8_t ssid_byte = bytes[pos + 6];
        Addr addr;
        addr.call = call;
        addr.ssid = (ssid_byte >> 1) & 0x0F;
        addr.last = (ssid_byte & 1U) != 0;
        addr.has_repeated = (ssid_byte & 0x80U) != 0;
        addrs.push_back(addr);
        pos += 7;
        if (addr.last) {
            break;
        }
    }
    if (addrs.size() < 2 || pos + 2 > fcs_start) {
        return false;
    }
    const uint8_t ctrl = bytes[pos++];
    const uint8_t pid = bytes[pos++];
    if ((ctrl & 0xEFU) != 0x03U || pid != 0xF0U) {
        return false;
    }
    auto label = [](const Addr& addr) {
        std::string text = addr.call;
        if (addr.ssid != 0) {
            text += "-" + std::to_string(addr.ssid);
        }
        return text;
    };
    AprsAx25 frame;
    frame.dest = label(addrs[0]);
    frame.src = label(addrs[1]);
    for (size_t i = 2; i < addrs.size(); ++i) {
        frame.path.push_back(label(addrs[i]) + (addrs[i].has_repeated ? "*" : ""));
    }
    for (size_t i = pos; i < fcs_start; ++i) {
        frame.info.push_back(static_cast<char>(bytes[i] & 0x7FU));
    }
    *out = frame;
    return true;
}

} // namespace

AprsDecoder::AprsDecoder()
    : Decoder(DecoderMode::APRS)
{
    reset();
}

void AprsDecoder::reset()
{
    running_ = false;
    dc_ = 0.0;
    nco_phase_ = 0.0;
    alpha_ = 1.0 - std::exp(-2.0 * kPi * 1200.0 / sample_rate_);
    lp_i1_ = lp_i2_ = lp_q1_ = lp_q2_ = 0.0;
    prev_phase_ = 0.0;
    freq_avg_ = 1700.0;
    env_peak_ = 0.0001;
    time_ms_ = 0.0;
    bit_ms_ = 1000.0 / 1200.0;
    tone_ = -1;
    prev_sample_tone_ = 1;
    locked_ = false;
    next_sample_time_ = 0.0;
    last_trans_time_ = -1.0;
    raw_shift_ = 0;
    in_frame_ = false;
    frame_bits_.clear();
    ones_count_ = 0;
    frames_ok_ = 0;
    crc_errors_ = 0;
    dropped_frames_ = 0;
    last_packet_ = AprsPacket {};
    messages_.clear();
    stations_.clear();
}

void AprsDecoder::processSample(double x, double t, double dt)
{
    dc_ += (x - dc_) * 0.0005;
    const double xs = x - dc_;
    const double c = std::cos(nco_phase_);
    const double s = std::sin(nco_phase_);
    nco_phase_ += 2.0 * kPi * 1700.0 / sample_rate_;
    if (nco_phase_ >= 2.0 * kPi) {
        nco_phase_ -= 2.0 * kPi;
    }
    const double a = alpha_;
    lp_i1_ += (xs * c - lp_i1_) * a;
    lp_i2_ += (lp_i1_ - lp_i2_) * a;
    lp_q1_ += (-xs * s - lp_q1_) * a;
    lp_q2_ += (lp_q1_ - lp_q2_) * a;
    const double I = lp_i2_;
    const double Q = lp_q2_;
    const double env = std::hypot(I, Q);
    if (env > env_peak_) {
        env_peak_ = env;
    } else {
        env_peak_ *= 0.99995;
    }
    const double phase = std::atan2(Q, I);
    double dphi = phase - prev_phase_;
    if (dphi > kPi) {
        dphi -= 2.0 * kPi;
    } else if (dphi < -kPi) {
        dphi += 2.0 * kPi;
    }
    prev_phase_ = phase;
    const bool valid = env > std::max(env_peak_ * 0.15, 0.0005);
    if (valid) {
        const double f = 1700.0 + dphi * sample_rate_ / (2.0 * kPi);
        if (f > 500.0 && f < 3000.0) {
            freq_avg_ += (f - freq_avg_) * 0.35;
            int tone = tone_;
            if (tone == -1) {
                tone = freq_avg_ < 1700.0 ? 1 : 0;
            } else if (tone == 1 && freq_avg_ > 1850.0) {
                tone = 0;
            } else if (tone == 0 && freq_avg_ < 1550.0) {
                tone = 1;
            }
            if (tone_ == -1) {
                tone_ = tone;
            } else if (tone != tone_) {
                const double tc = t - dt * 0.5;
                if (!locked_) {
                    locked_ = true;
                    next_sample_time_ = tc + bit_ms_ * 0.5;
                    last_trans_time_ = tc;
                    prev_sample_tone_ = tone_;
                } else if (tc - last_trans_time_ > bit_ms_ * 0.4) {
                    const double base = next_sample_time_ - bit_ms_ * 0.5;
                    const double k = std::llround((tc - base) / bit_ms_);
                    const double expected = base + k * bit_ms_;
                    double err = tc - expected;
                    err = std::clamp(err, -bit_ms_ * 0.4, bit_ms_ * 0.4);
                    next_sample_time_ += err * 0.3;
                    last_trans_time_ = tc;
                }
                tone_ = tone;
            }
        }
    }
    if (locked_) {
        int guard = 0;
        while (t >= next_sample_time_ && guard++ < 4) {
            const int sampled = tone_;
            const int bit = (sampled == prev_sample_tone_) ? 1 : 0;
            prev_sample_tone_ = sampled;
            feedBit(bit);
            next_sample_time_ += bit_ms_;
        }
    }
}

void AprsDecoder::feedBit(int bit)
{
    raw_shift_ = static_cast<uint8_t>(((raw_shift_ << 1) | (bit & 1)) & 0xFF);
    if (raw_shift_ == 0x7E) {
        if (in_frame_ && frame_bits_.size() > 7) {
            frame_bits_.resize(frame_bits_.size() - 7);
            finishFrame(frame_bits_);
        }
        in_frame_ = true;
        frame_bits_.clear();
        ones_count_ = 0;
        return;
    }
    if (!in_frame_) {
        return;
    }
    if (bit != 0) {
        ++ones_count_;
        if (ones_count_ >= 7) {
            in_frame_ = false;
            frame_bits_.clear();
            ones_count_ = 0;
            return;
        }
        frame_bits_.push_back(1);
    } else {
        if (ones_count_ == 5) {
            // Drop the HDLC stuffed zero after five consecutive ones.
            ones_count_ = 0;
            return;
        }
        ones_count_ = 0;
        frame_bits_.push_back(0);
    }
    if (frame_bits_.size() > 4096) {
        in_frame_ = false;
        frame_bits_.clear();
        ones_count_ = 0;
    }
}

void AprsDecoder::finishFrame(const std::vector<uint8_t>& bits)
{
    std::vector<uint8_t> bytes;
    if (!aprsBitsToBytes(bits, &bytes) || bytes.size() < 18) {
        ++dropped_frames_;
        return;
    }
    const size_t n = bytes.size();
    const uint16_t fcs = static_cast<uint16_t>(bytes[n - 2] |
                                               (static_cast<uint16_t>(bytes[n - 1]) << 8));
    if (aprsCrc16(bytes.data(), n - 2) != fcs) {
        ++crc_errors_;
        return;
    }
    AprsAx25 frame;
    if (!aprsParseAx25(bytes, &frame)) {
        ++dropped_frames_;
        return;
    }
    ++frames_ok_;

    AprsPacket packet;
    packet.src = frame.src;
    packet.dest = frame.dest;
    packet.path = frame.path;
    packet.info = frame.info;

    bool has_weather = false;
    AprsWeather weather;
    if (aprsParsePosition(packet.info, &packet.position)) {
        packet.has_position = true;
        if (packet.position.has_weather) {
            has_weather = true;
            weather = packet.position.weather;
        }
    }
    if (aprsParseMessage(packet.info, &packet.message)) {
        packet.has_message = true;
        packet.message.from = packet.src;
    }
    if (aprsParseObject(packet.info, &packet.object)) {
        packet.has_object = true;
    }
    if (aprsParseTelemetry(packet.info, &packet.telemetry)) {
        packet.has_telemetry = true;
    }
    if (!packet.info.empty() && packet.info[0] == '>') {
        packet.has_status = true;
        packet.status_text = packet.info.substr(1);
    }
    if (!has_weather && !packet.info.empty() &&
        (packet.info[0] == '_' || packet.info[0] == '#')) {
        AprsWeather w;
        if (aprsParseWeather(packet.info.substr(1), true, &w)) {
            has_weather = true;
            weather = w;
        }
    }

    std::string line = packet.src + ">" + packet.dest;
    if (!packet.path.empty()) {
        line += ",";
        for (size_t i = 0; i < packet.path.size(); ++i) {
            if (i > 0) {
                line += ",";
            }
            line += packet.path[i];
        }
    }
    line += ": " + packet.info;
    if (packet.has_position) {
        char posbuf[64];
        std::snprintf(posbuf, sizeof(posbuf), "  [%.5f, %.5f]",
                      packet.position.lat, packet.position.lon);
        line += posbuf;
    }
    if (has_weather) {
        line += "  {weather: " + aprsWeatherSummary(weather) + "}";
    }
    appendText(line + "\n");
    handlePacket(packet, has_weather, weather);
    last_packet_ = packet;
}

void AprsDecoder::handlePacket(const AprsPacket& packet, bool has_weather,
                               const AprsWeather& weather)
{
    auto upsert = [this, &packet](const std::string& key, const std::string& name,
                                  bool is_object, const AprsPosition& pos,
                                  bool override_weather, const AprsWeather& override_w) {
        AprsStation* station = nullptr;
        for (AprsStation& existing : stations_) {
            if (existing.key == key) {
                station = &existing;
                break;
            }
        }
        if (station == nullptr) {
            stations_.push_back(AprsStation {});
            station = &stations_.back();
            station->key = key;
            station->name = name;
            station->object = is_object;
        }
        ++station->count;
        station->has_position = true;
        station->position = pos;
        if (is_object) {
            station->owner = packet.src;
        }
        if (override_weather) {
            station->has_weather = true;
            station->weather = override_w;
        } else if (pos.has_weather) {
            station->has_weather = true;
            station->weather = pos.weather;
        }
    };

    if (packet.has_position) {
        const bool pos_has_weather = packet.position.has_weather;
        upsert(packet.src, packet.src, false, packet.position,
               has_weather && !pos_has_weather, weather);
    }
    if (packet.has_object) {
        const std::string key = "obj:" + packet.object.name;
        upsert(key, packet.object.name, true, packet.object.position,
               packet.object.position.has_weather, packet.object.position.weather);
    }
    if (packet.has_message) {
        bool duplicate = false;
        for (const AprsMessage& existing : messages_) {
            if (existing.from == packet.message.from &&
                existing.to == packet.message.to &&
                existing.text == packet.message.text &&
                existing.msg_id == packet.message.msg_id &&
                existing.kind == packet.message.kind) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            messages_.push_back(packet.message);
            if (messages_.size() > 200) {
                messages_.erase(messages_.begin());
            }
        }
    }
    if (has_weather && !packet.has_position && !packet.has_object) {
        for (AprsStation& station : stations_) {
            if (station.key == packet.src) {
                station.has_weather = true;
                station.weather = weather;
            }
        }
    }
    if (stations_.size() > 200) {
        stations_.erase(stations_.begin());
    }
}

void AprsDecoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_)) {
        sample_rate_ = static_cast<double>(sample_rate);
        reset();
    }
    running_ = true;
    const double dt = 1000.0 / sample_rate_;
    for (size_t i = 0; i < count; ++i) {
        time_ms_ += dt;
        processSample(static_cast<double>(mono[i]), time_ms_, dt);
    }
}

DecoderStatus AprsDecoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::APRS;
    st.running = running_;
    st.baud = 1200.0;
    st.tone_hz = 1700.0;
    st.shift_hz = 1000.0;
    st.status = std::string(running_ ? (locked_ ? "decoding" : "searching") : "idle") +
                " ok=" + std::to_string(frames_ok_) +
                " crc=" + std::to_string(crc_errors_) +
                " drop=" + std::to_string(dropped_frames_);
    return st;
}

// --- SSTV (VIS + Martin/Scottie) ---

const SstvDecoder::Mode* SstvDecoder::findVis(int code)
{
    static const Mode kModes[] = {
        {"martin_m1", "Martin M1", 44, 320, 256, false, 4.862, 0.572, 0.572, 146.432},
        {"martin_m2", "Martin M2", 40, 320, 256, false, 4.862, 0.572, 0.572, 73.216},
        {"scottie_s1", "Scottie S1", 60, 320, 256, true, 9.0, 0.0, 1.5, 138.24},
        {"scottie_s2", "Scottie S2", 56, 320, 256, true, 9.0, 0.0, 1.5, 88.064},
    };
    for (const Mode& mode : kModes) {
        if (mode.vis == code) {
            return &mode;
        }
    }
    return nullptr;
}

SstvDecoder::SstvDecoder()
    : Decoder(DecoderMode::SSTV)
{
    reset();
}

void SstvDecoder::reset()
{
    running_ = false;
    dc_ = 0.0;
    amp_ = 0.01;
    sign_ = 1;
    prev_y_ = 0.0;
    last_cross_time_ = -1.0;
    freq_ = 700.0;
    freq_smoothed_ = 700.0;
    time_ms_ = 0.0;
    phase_ = VisPhase::Idle;
    phase_start_ = 0.0;
    vis_start_valid_ = false;
    std::fill(std::begin(vis_bits_), std::end(vis_bits_), 0);
    vis_bit_index_ = 0;
    vis_next_bit_time_ = 0.0;
    mode_ = nullptr;
    width_ = 0;
    height_ = 0;
    image_ = SstvImage {};
    rows_.clear();
    segments_.clear();
    line_index_ = 0;
    rows_rendered_ = 0;
    done_ = false;
    scottie_preamble_done_ = false;
    has_pending_g_ = false;
    has_pending_b_ = false;
    pending_g_.clear();
    pending_b_.clear();
    syncing_ = false;
    sync_candidate_start_ = -1.0;
    sync_end_candidate_ = -1.0;
    image_counter_ = 0;
    images_completed_ = 0;
    has_completed_ = false;
    completed_image_ = SstvImage {};
}

void SstvDecoder::startImage(const Mode& mode)
{
    mode_ = &mode;
    width_ = mode.width;
    height_ = mode.height;
    image_ = SstvImage {};
    image_.width = width_;
    image_.height = height_;
    image_.rgb.assign(static_cast<size_t>(width_) * static_cast<size_t>(height_) * 3U, 0);
    image_.mode = mode.name;
    image_.id = ++image_counter_;
    rows_.assign(static_cast<size_t>(height_), ChannelRow {});
    segments_.clear();
    line_index_ = 0;
    rows_rendered_ = 0;
    done_ = false;
    scottie_preamble_done_ = false;
    has_pending_g_ = false;
    has_pending_b_ = false;
    pending_g_.clear();
    pending_b_.clear();
    syncing_ = false;
    sync_candidate_start_ = -1.0;
    sync_end_candidate_ = -1.0;
    phase_ = VisPhase::Image;
}

void SstvDecoder::scheduleSegment(double start, double duration, int width,
                                  std::function<void(const std::vector<double>&)> cb)
{
    Segment seg;
    seg.start = start;
    seg.end = start + duration;
    seg.width = std::max(1, width);
    seg.sums.assign(static_cast<size_t>(seg.width), 0.0);
    seg.counts.assign(static_cast<size_t>(seg.width), 0);
    seg.on_done = std::move(cb);
    segments_.push_back(std::move(seg));
}

void SstvDecoder::processSegments(double t, double freq)
{
    for (int i = static_cast<int>(segments_.size()) - 1; i >= 0; --i) {
        Segment& seg = segments_[static_cast<size_t>(i)];
        if (std::isfinite(freq) && t >= seg.start && t <= seg.end) {
            double level = (freq - 1500.0) / 800.0;
            level = std::clamp(level, 0.0, 1.0);
            int col = static_cast<int>((t - seg.start) / (seg.end - seg.start) * seg.width);
            if (col < 0) {
                col = 0;
            } else if (col >= seg.width) {
                col = seg.width - 1;
            }
            seg.sums[static_cast<size_t>(col)] += level;
            seg.counts[static_cast<size_t>(col)] += 1;
        }
        if (t > seg.end) {
            std::vector<double> vals(static_cast<size_t>(seg.width), 0.0);
            for (int j = 0; j < seg.width; ++j) {
                const uint32_t count = seg.counts[static_cast<size_t>(j)];
                vals[static_cast<size_t>(j)] =
                    count ? seg.sums[static_cast<size_t>(j)] / count : 0.0;
            }
            auto cb = std::move(seg.on_done);
            segments_.erase(segments_.begin() + i);
            if (cb) {
                cb(vals);
            }
        }
    }
}

void SstvDecoder::storeRgb(int row, char ch, const std::vector<double>& vals)
{
    if (row < 0 || row >= height_ || row >= static_cast<int>(rows_.size())) {
        return;
    }
    ChannelRow& rec = rows_[static_cast<size_t>(row)];
    if (ch == 'r') {
        rec.r = vals;
        rec.has_r = true;
    } else if (ch == 'g') {
        rec.g = vals;
        rec.has_g = true;
    } else if (ch == 'b') {
        rec.b = vals;
        rec.has_b = true;
    }
    if (rec.has_r && rec.has_g && rec.has_b) {
        renderRgbRow(row, rec.r, rec.g, rec.b);
        rows_[static_cast<size_t>(row)] = ChannelRow {};
    }
}

void SstvDecoder::renderRgbRow(int row, const std::vector<double>& r,
                               const std::vector<double>& g,
                               const std::vector<double>& b)
{
    if (row < 0 || row >= height_ || image_.rgb.empty()) {
        return;
    }
    auto toByte = [](const std::vector<double>& vals, int x) -> uint8_t {
        if (static_cast<size_t>(x) >= vals.size()) {
            return 0;
        }
        const double v = vals[static_cast<size_t>(x)];
        if (!std::isfinite(v)) {
            return 0;
        }
        const double scaled = std::clamp(v, 0.0, 1.0) * 255.0;
        return static_cast<uint8_t>(std::lround(scaled));
    };
    uint8_t* p = image_.rgb.data() + static_cast<size_t>(row) * static_cast<size_t>(width_) * 3U;
    for (int x = 0; x < width_; ++x) {
        p[x * 3 + 0] = toByte(r, x);
        p[x * 3 + 1] = toByte(g, x);
        p[x * 3 + 2] = toByte(b, x);
    }
    ++rows_rendered_;
    image_.rows = rows_rendered_;
    if (rows_rendered_ >= height_ && !done_) {
        done_ = true;
        image_.complete = true;
        completed_image_ = image_;
        has_completed_ = true;
        ++images_completed_;
        appendText(std::string("SSTV ") + mode_->name + " " +
                   std::to_string(width_) + "x" + std::to_string(height_) +
                   " complete\n");
    }
}

void SstvDecoder::onSync(double sync_start)
{
    if (mode_ == nullptr || phase_ != VisPhase::Image || done_) {
        return;
    }
    const Mode& m = *mode_;
    if (!m.scottie) {
        const int row = line_index_;
        if (row >= m.height) {
            return;
        }
        const double g_start = sync_start + m.sync + m.porch;
        const double b_start = g_start + m.scan + m.sep;
        const double r_start = b_start + m.scan + m.sep;
        scheduleSegment(g_start, m.scan, m.width,
                        [this, row](const std::vector<double>& vals) { storeRgb(row, 'g', vals); });
        scheduleSegment(b_start, m.scan, m.width,
                        [this, row](const std::vector<double>& vals) { storeRgb(row, 'b', vals); });
        scheduleSegment(r_start, m.scan, m.width,
                        [this, row](const std::vector<double>& vals) { storeRgb(row, 'r', vals); });
        ++line_index_;
        return;
    }
    if (!scottie_preamble_done_) {
        scottie_preamble_done_ = true;
        const double g_start = sync_start + m.sync + m.sep;
        const double b_start = g_start + m.scan + m.sep;
        scheduleSegment(g_start, m.scan, m.width, [this](const std::vector<double>& vals) {
            pending_g_ = vals;
            has_pending_g_ = true;
        });
        scheduleSegment(b_start, m.scan, m.width, [this](const std::vector<double>& vals) {
            pending_b_ = vals;
            has_pending_b_ = true;
        });
        line_index_ = 0;
        return;
    }
    const int row = line_index_;
    if (row >= m.height) {
        return;
    }
    if (has_pending_g_) {
        storeRgb(row, 'g', pending_g_);
        has_pending_g_ = false;
    }
    if (has_pending_b_) {
        storeRgb(row, 'b', pending_b_);
        has_pending_b_ = false;
    }
    const double r_start = sync_start + m.sync + m.sep;
    scheduleSegment(r_start, m.scan, m.width,
                    [this, row](const std::vector<double>& vals) { storeRgb(row, 'r', vals); });
    const int next_row = row + 1;
    if (next_row < m.height) {
        const double ng_start = r_start + m.scan + m.sep;
        const double nb_start = ng_start + m.scan + m.sep;
        scheduleSegment(ng_start, m.scan, m.width, [this](const std::vector<double>& vals) {
            pending_g_ = vals;
            has_pending_g_ = true;
        });
        scheduleSegment(nb_start, m.scan, m.width, [this](const std::vector<double>& vals) {
            pending_b_ = vals;
            has_pending_b_ = true;
        });
    }
    ++line_index_;
}

void SstvDecoder::tickImage(double t, double freq, double freq_smooth)
{
    const bool in_sync = std::isfinite(freq) && freq >= 1050.0 && freq <= 1330.0;
    if (!syncing_) {
        if (in_sync) {
            if (sync_candidate_start_ < 0.0) {
                sync_candidate_start_ = t;
            }
            if (t - sync_candidate_start_ >= 1.5) {
                const double sync_start = sync_candidate_start_;
                syncing_ = true;
                sync_candidate_start_ = -1.0;
                sync_end_candidate_ = -1.0;
                onSync(sync_start);
            }
        } else {
            sync_candidate_start_ = -1.0;
        }
    } else {
        if (!in_sync) {
            if (sync_end_candidate_ < 0.0) {
                sync_end_candidate_ = t;
            }
            if (t - sync_end_candidate_ >= 0.8) {
                syncing_ = false;
                sync_end_candidate_ = -1.0;
                sync_candidate_start_ = -1.0;
            }
        } else {
            sync_end_candidate_ = -1.0;
        }
    }
    processSegments(t, freq_smooth);
}

void SstvDecoder::tickVis(double t, double freq)
{
    auto near = [freq](double center, double tol) {
        return std::isfinite(freq) && std::fabs(freq - center) <= tol;
    };
    switch (phase_) {
    case VisPhase::Idle:
        if (near(1900.0, 120.0)) {
            phase_ = VisPhase::Leader1;
            phase_start_ = t;
        }
        break;
    case VisPhase::Leader1:
        if (near(1900.0, 120.0)) {
            // Keep waiting for the break tone.
        } else if (near(1200.0, 110.0)) {
            if (t - phase_start_ >= 120.0) {
                phase_ = VisPhase::Break;
                phase_start_ = t;
            } else {
                phase_ = VisPhase::Idle;
            }
        } else if (!std::isfinite(freq)) {
            phase_ = VisPhase::Idle;
        }
        break;
    case VisPhase::Break:
        if (near(1200.0, 110.0)) {
            if (t - phase_start_ > 80.0) {
                phase_ = VisPhase::Idle;
            }
        } else if (near(1900.0, 120.0)) {
            const double dur = t - phase_start_;
            if (dur >= 1.5 && dur <= 60.0) {
                phase_ = VisPhase::Leader2;
                phase_start_ = t;
            } else {
                phase_ = VisPhase::Idle;
            }
        } else if (!std::isfinite(freq) || (t - phase_start_ > 80.0)) {
            phase_ = VisPhase::Idle;
        }
        break;
    case VisPhase::Leader2:
        if (near(1900.0, 120.0)) {
            // Keep waiting for the start bit.
        } else if (near(1200.0, 110.0)) {
            if (t - phase_start_ >= 120.0) {
                phase_ = VisPhase::Start;
                phase_start_ = t;
                vis_start_valid_ = false;
            } else {
                phase_ = VisPhase::Idle;
            }
        } else if (!std::isfinite(freq)) {
            phase_ = VisPhase::Idle;
        }
        break;
    case VisPhase::Start:
        if (near(1200.0, 120.0)) {
            if (t - phase_start_ >= 10.0) {
                vis_start_valid_ = true;
            }
        } else if (!std::isfinite(freq)) {
            phase_ = VisPhase::Idle;
            break;
        }
        if (!vis_start_valid_ && t - phase_start_ > 45.0) {
            phase_ = VisPhase::Idle;
            break;
        }
        if (phase_ == VisPhase::Start && t - phase_start_ >= 30.0) {
            phase_ = VisPhase::Bits;
            vis_bit_index_ = 0;
            vis_next_bit_time_ = phase_start_ + 45.0;
        }
        break;
    case VisPhase::Bits:
        while (vis_bit_index_ < 8 && t >= vis_next_bit_time_) {
            vis_bits_[vis_bit_index_] = near(1100.0, 120.0) ? 1 : 0;
            ++vis_bit_index_;
            vis_next_bit_time_ += 30.0;
        }
        if (t >= phase_start_ + 299.0) {
            int code = 0;
            for (int i = 0; i < 7; ++i) {
                code |= (vis_bits_[i] & 1) << i;
            }
            const Mode* mode = findVis(code);
            if (mode != nullptr) {
                startImage(*mode);
            } else {
                phase_ = VisPhase::Idle;
                phase_start_ = t;
            }
        }
        break;
    case VisPhase::Image:
        break;
    }
}

void SstvDecoder::processSample(double x, double t, double dt)
{
    dc_ += (x - dc_) * 0.0005;
    const double y = x - dc_;
    const double a = std::fabs(y);
    if (a > amp_) {
        amp_ = a;
    } else {
        amp_ *= 0.99995;
    }
    const double thr = std::max(amp_ * 0.25, 0.003);
    if (sign_ < 0) {
        if (y > thr) {
            const double prev = prev_y_;
            const double denom = y - prev;
            const double t_cross = std::fabs(denom) > 1e-12 ? t - dt * y / denom : t;
            if (last_cross_time_ >= 0.0) {
                const double period = t_cross - last_cross_time_;
                if (period > 0.15 && period < 6.0) {
                    const double f = 1000.0 / period;
                    freq_ = f;
                    freq_smoothed_ += (f - freq_smoothed_) * 0.35;
                }
            }
            last_cross_time_ = t_cross;
            sign_ = 1;
        }
    } else if (y < -thr) {
        sign_ = -1;
    }
    prev_y_ = y;
    const bool valid = last_cross_time_ >= 0.0 && (t - last_cross_time_) < 8.0 &&
                       amp_ > 0.003;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double freq_raw = valid ? freq_ : nan;
    const double freq_smooth = valid ? freq_smoothed_ : nan;
    if (phase_ == VisPhase::Image) {
        tickImage(t, freq_raw, freq_smooth);
    } else {
        tickVis(t, freq_raw);
    }
}

void SstvDecoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_)) {
        sample_rate_ = static_cast<double>(sample_rate);
        reset();
    }
    running_ = true;
    const double dt = 1000.0 / sample_rate_;
    for (size_t i = 0; i < count; ++i) {
        time_ms_ += dt;
        processSample(static_cast<double>(mono[i]), time_ms_, dt);
    }
}

DecoderStatus SstvDecoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::SSTV;
    st.running = running_;
    if (!running_) {
        st.status = "idle";
    } else if (phase_ == VisPhase::Image && mode_ != nullptr) {
        st.status = std::string(mode_->name) + " " + std::to_string(rows_rendered_) +
                    "/" + std::to_string(height_) + (done_ ? " complete" : " receiving");
    } else {
        st.status = "waiting for VIS";
    }
    return st;
}

bool SstvDecoder::takeCompletedImage(SstvImage* out)
{
    if (!has_completed_) {
        return false;
    }
    if (out != nullptr) {
        *out = completed_image_;
    }
    has_completed_ = false;
    return true;
}

double estimateWefaxSlantPpm(const WefaxImage& img)
{
    const int w = img.width;
    const int h = img.lines;
    if (w < 64 || h < 20 || img.gray.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) {
        return 0.0;
    }

    // Compare horizontal gradient profiles across line pairs separated by `gap` rows.
    const int gap = std::clamp(h / 3, 12, 120);
    if (gap >= h - 2) {
        return 0.0;
    }
    // Search up to +/- 3500 ppm clock error across `gap` lines.
    const int max_dx = std::clamp(
        static_cast<int>(std::ceil(0.0035 * static_cast<double>(w) * static_cast<double>(gap))),
        4, std::min(w / 4, 480));

    // Build centered horizontal edge-energy signals for evenly spaced row pairs.
    const int max_pairs = 16;
    const int avail = h - gap;
    const int stride_y = std::max(1, avail / max_pairs);
    std::vector<int> row_indices;
    for (int y = 0; y < avail && static_cast<int>(row_indices.size()) < max_pairs; y += stride_y) {
        row_indices.push_back(y);
    }
    if (row_indices.empty()) {
        return 0.0;
    }

    auto buildEdge = [&](int y, std::vector<float>* out) {
        out->resize(static_cast<size_t>(w));
        const uint8_t* r = img.gray.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        double mean = 0.0;
        for (int x = 0; x < w; ++x) {
            const int prev = r[x > 0 ? x - 1 : w - 1];
            const int next = r[(x + 1) < w ? x + 1 : 0];
            const float e = static_cast<float>(std::abs(next - prev));
            (*out)[static_cast<size_t>(x)] = e;
            mean += e;
        }
        mean /= static_cast<double>(w);
        double norm = 0.0;
        for (int x = 0; x < w; ++x) {
            (*out)[static_cast<size_t>(x)] -= static_cast<float>(mean);
            norm += static_cast<double>((*out)[static_cast<size_t>(x)]) *
                    static_cast<double>((*out)[static_cast<size_t>(x)]);
        }
        const float inv = norm > 1e-6 ? static_cast<float>(1.0 / std::sqrt(norm)) : 0.0f;
        for (int x = 0; x < w; ++x) {
            (*out)[static_cast<size_t>(x)] *= inv;
        }
    };

    std::vector<std::vector<float>> top_rows(row_indices.size());
    std::vector<std::vector<float>> bot_rows(row_indices.size());
    for (size_t i = 0; i < row_indices.size(); ++i) {
        buildEdge(row_indices[i], &top_rows[i]);
        buildEdge(row_indices[i] + gap, &bot_rows[i]);
    }

    auto scoreShift = [&](int dx) -> double {
        double total = 0.0;
        for (size_t i = 0; i < row_indices.size(); ++i) {
            const auto& a = top_rows[i];
            const auto& b = bot_rows[i];
            double dot = 0.0;
            for (int x = 0; x < w; ++x) {
                int bx = x + dx;
                if (bx < 0) bx += w;
                else if (bx >= w) bx -= w;
                dot += static_cast<double>(a[static_cast<size_t>(x)]) *
                       static_cast<double>(b[static_cast<size_t>(bx)]);
            }
            total += dot;
        }
        return total / static_cast<double>(row_indices.size());
    };

    // Coarse search (step 2) then fine search around best shift.
    int best_dx = 0;
    double best_score = -1.0;
    const int step = max_dx > 32 ? 2 : 1;
    for (int dx = -max_dx; dx <= max_dx; dx += step) {
        const double sc = scoreShift(dx);
        if (sc > best_score) {
            best_score = sc;
            best_dx = dx;
        }
    }
    const int lo = std::max(-max_dx, best_dx - 3);
    const int hi = std::min(max_dx, best_dx + 3);
    for (int dx = lo; dx <= hi; ++dx) {
        const double sc = scoreShift(dx);
        if (sc > best_score) {
            best_score = sc;
            best_dx = dx;
        }
    }

    // Require clear correlation peak above noise floor.
    if (best_score < 0.12) {
        return 0.0;
    }

    // Parabolic sub-pixel refinement.
    double refined_dx = static_cast<double>(best_dx);
    if (best_dx > -max_dx && best_dx < max_dx) {
        const double sm = scoreShift(best_dx - 1);
        const double s0 = best_score;
        const double sp = scoreShift(best_dx + 1);
        const double denom = (sm - 2.0 * s0 + sp);
        if (std::fabs(denom) > 1e-9) {
            const double delta = std::clamp(0.5 * (sm - sp) / denom, -0.5, 0.5);
            refined_dx += delta;
        }
    }

    const double shift_per_line = refined_dx / static_cast<double>(gap);
    const double ppm = (shift_per_line / static_cast<double>(w)) * 1e6;
    return std::clamp(ppm, -3500.0, 3500.0);
}

bool applyWefaxSlantCorrection(const WefaxImage& src, double slant_ppm, WefaxImage* out)
{
    if (out == nullptr || !std::isfinite(slant_ppm) || src.width <= 0 || src.lines <= 0 ||
        src.gray.size() < static_cast<size_t>(src.width) * static_cast<size_t>(src.lines)) {
        return false;
    }
    const double clamped_ppm = std::clamp(slant_ppm, -3500.0, 3500.0);
    if (std::fabs(clamped_ppm) < 0.5) {
        if (out != &src) {
            *out = src;
        }
        out->applied_slant_ppm = clamped_ppm;
        return true;
    }
    const int w = src.width;
    const int h = src.lines;
    const double shift_per_line = (clamped_ppm * 1e-6) * static_cast<double>(w);
    // Write into a separate buffer first so out == &src aliasing is completely safe.
    std::vector<uint8_t> dst(static_cast<size_t>(w) * static_cast<size_t>(h));

    for (int y = 0; y < h; ++y) {
        const uint8_t* srow = src.gray.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        uint8_t* drow = dst.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
        const double offset = static_cast<double>(y) * shift_per_line;
        for (int x = 0; x < w; ++x) {
            double sx = std::fmod(static_cast<double>(x) + offset, static_cast<double>(w));
            if (sx < 0.0) {
                sx += static_cast<double>(w);
            }
            const double fl = std::floor(sx);
            int x0 = static_cast<int>(fl);
            if (x0 < 0 || x0 >= w) {
                x0 = ((x0 % w) + w) % w;
            }
            const int x1 = (x0 + 1) % w;
            const double frac = std::clamp(sx - fl, 0.0, 1.0);
            const double v = (1.0 - frac) * static_cast<double>(srow[x0]) +
                             frac * static_cast<double>(srow[x1]);
            drow[x] = static_cast<uint8_t>(std::clamp(std::lround(v), 0L, 255L));
        }
    }
    if (out != &src) {
        *out = src;
    }
    out->applied_slant_ppm = clamped_ppm;
    out->gray = std::move(dst);
    return true;
}

// --- WEFAX / radiofax ---

WefaxDecoder::WefaxDecoder()
    : Decoder(DecoderMode::WEFAX)
{
    configureLayout();
    reset();
}

void WefaxDecoder::setManualSlantPpm(double ppm)
{
    if (!std::isfinite(ppm)) {
        manual_slant_ppm_ = 0.0;
        return;
    }
    manual_slant_ppm_ = std::clamp(ppm, -3500.0, 3500.0);
}

void WefaxDecoder::configureLayout()
{
    const int lpm = lpm_ == 60 ? 60 : (lpm_ == 240 ? 240 : 120);
    lpm_ = lpm;
    width_ = lpm == 60 ? 905 : 1809;
    line_duration_ms_ = 60000.0 / static_cast<double>(lpm);
    pixel_duration_ms_ = line_duration_ms_ / static_cast<double>(width_);
}

void WefaxDecoder::setLpm(int lpm)
{
    if (lpm != 60 && lpm != 120 && lpm != 240) {
        return;
    }
    if (lpm == lpm_) {
        return;
    }
    lpm_ = lpm;
    configureLayout();
    reset();
}

void WefaxDecoder::reset()
{
    running_ = false;
    dc_ = 0.0;
    amp_ = 0.01;
    sign_ = 1;
    prev_y_ = 0.0;
    last_cross_time_ = -1.0;
    freq_ = 700.0;
    freq_smoothed_ = 700.0;
    time_ms_ = 0.0;
    phase_ = Phase::WaitTone;
    tone_start_ = 0.0;
    stop_tone_start_ = 0.0;
    image_start_ms_ = 0.0;
    current_line_ = 0;
    used_lines_ = 0;
    line_has_data_ = false;
    line_samples_ = 0;
    line_sums_.assign(static_cast<size_t>(width_), 0.0);
    line_counts_.assign(static_cast<size_t>(width_), 0);
    image_ = WefaxImage {};
    image_.width = width_;
    image_.max_lines = max_lines_;
    image_.lpm = lpm_;
    completed_image_ = WefaxImage {};
    has_completed_ = false;
    images_completed_ = 0;
    image_counter_ = 0;
}

void WefaxDecoder::beginImage(double t)
{
    phase_ = Phase::Image;
    image_start_ms_ = t;
    current_line_ = 0;
    used_lines_ = 0;
    done_ = false;
    stop_tone_start_ = 0.0;
    line_has_data_ = false;
    line_samples_ = 0;
    line_sums_.assign(static_cast<size_t>(width_), 0.0);
    line_counts_.assign(static_cast<size_t>(width_), 0);
    image_ = WefaxImage {};
    image_.width = width_;
    image_.lines = 0;
    image_.max_lines = max_lines_;
    image_.lpm = lpm_;
    image_.gray.assign(static_cast<size_t>(width_) * static_cast<size_t>(max_lines_), 0);
    image_.id = ++image_counter_;
}

void WefaxDecoder::finalizeLine(int line_idx)
{
    if (line_idx < 0 || line_idx >= max_lines_ || image_.gray.empty()) {
        return;
    }
    uint8_t* row = image_.gray.data() + static_cast<size_t>(line_idx) *
                                          static_cast<size_t>(width_);
    for (int x = 0; x < width_; ++x) {
        const uint32_t count = line_counts_[static_cast<size_t>(x)];
        double v = count ? line_sums_[static_cast<size_t>(x)] / count : 0.0;
        v = std::clamp(v, 0.0, 1.0);
        row[x] = static_cast<uint8_t>(std::lround(v * 255.0));
    }
    used_lines_ = std::max(used_lines_, line_idx + 1);
    image_.lines = used_lines_;
    std::fill(line_sums_.begin(), line_sums_.end(), 0.0);
    std::fill(line_counts_.begin(), line_counts_.end(), 0);
    line_has_data_ = false;
    line_samples_ = 0;
}

void WefaxDecoder::finish()
{
    if (done_) {
        return;
    }
    const double expected_samples = line_duration_ms_ * sample_rate_ / 1000.0;
    const bool partial_line = static_cast<double>(line_samples_) >= expected_samples * 0.25;
    if (line_has_data_ && partial_line && current_line_ >= 0 &&
        current_line_ < max_lines_) {
        finalizeLine(current_line_);
    }
    done_ = true;
    phase_ = Phase::Done;
    image_.lines = used_lines_;
    image_.complete = true;
    if (used_lines_ > 0) {
        image_.gray.resize(static_cast<size_t>(width_) * static_cast<size_t>(used_lines_));
        const double est = auto_slant_ ? estimateWefaxSlantPpm(image_) : 0.0;
        estimated_slant_ppm_ = std::isfinite(est) ? est : 0.0;
        const double man = std::isfinite(manual_slant_ppm_) ? manual_slant_ppm_ : 0.0;
        const double total_slant = std::clamp(estimated_slant_ppm_ + man, -3500.0, 3500.0);
        if (std::isfinite(total_slant) && std::fabs(total_slant) >= 0.5) {
            WefaxImage corrected;
            if (applyWefaxSlantCorrection(image_, total_slant, &corrected)) {
                image_ = std::move(corrected);
            }
        }
        completed_image_ = image_;
        has_completed_ = true;
    }
    ++images_completed_;
    appendText("WEFAX " + std::to_string(lpm_) + " LPM IOC576 " +
               std::to_string(used_lines_) + " lines " + std::to_string(width_) + " px\n");
}

void WefaxDecoder::tickImage(double t, double freq_raw, double freq_smooth)
{
    auto near = [freq_raw](double center, double tol) {
        return std::isfinite(freq_raw) && std::fabs(freq_raw - center) <= tol;
    };
    const bool in_stop = near(450.0, 40.0);
    if (in_stop) {
        if (stop_tone_start_ <= 0.0) {
            stop_tone_start_ = t;
        } else if (t - stop_tone_start_ >= 250.0) {
            finish();
            return;
        }
    } else if (stop_tone_start_ > 0.0) {
        stop_tone_start_ = 0.0;
    }
    if (in_stop || done_ || t < image_start_ms_) {
        // Freeze line advancement and pixel sampling while the stop tone plays.
        return;
    }
    const double rel = t - image_start_ms_;
    const int line_idx = static_cast<int>(std::floor(rel / line_duration_ms_));
    if (line_idx >= max_lines_) {
        finish();
        return;
    }
    if (line_idx > current_line_) {
        finalizeLine(current_line_);
        for (int r = current_line_ + 1; r < line_idx; ++r) {
            finalizeLine(r);
        }
        current_line_ = line_idx;
        line_has_data_ = false;
        line_samples_ = 0;
    }
    if (std::isfinite(freq_smooth)) {
        double level = (freq_smooth - 1500.0) / 800.0;
        level = std::clamp(level, 0.0, 1.0);
        const double line_pos = rel - line_idx * line_duration_ms_;
        int col = static_cast<int>(line_pos / pixel_duration_ms_);
        if (col < 0) {
            col = 0;
        } else if (col >= width_) {
            col = width_ - 1;
        }
        line_sums_[static_cast<size_t>(col)] += level;
        line_counts_[static_cast<size_t>(col)] += 1;
        line_has_data_ = true;
        ++line_samples_;
    }
}

void WefaxDecoder::processSample(double x, double t, double dt)
{
    dc_ += (x - dc_) * 0.0005;
    const double y = x - dc_;
    const double a = std::fabs(y);
    if (a > amp_) {
        amp_ = a;
    } else {
        amp_ *= 0.99995;
    }
    const double thr = std::max(amp_ * 0.25, 0.003);
    if (sign_ < 0) {
        if (y > thr) {
            const double prev = prev_y_;
            const double denom = y - prev;
            const double t_cross = std::fabs(denom) > 1e-12 ? t - dt * y / denom : t;
            if (last_cross_time_ >= 0.0) {
                const double period = t_cross - last_cross_time_;
                if (period > 0.15 && period < 6.0) {
                    const double f = 1000.0 / period;
                    freq_ = f;
                    freq_smoothed_ += (f - freq_smoothed_) * 0.35;
                }
            }
            last_cross_time_ = t_cross;
            sign_ = 1;
        }
    } else if (y < -thr) {
        sign_ = -1;
    }
    prev_y_ = y;
    const bool valid = last_cross_time_ >= 0.0 && (t - last_cross_time_) < 8.0 &&
                       amp_ > 0.003;
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double freq_raw = valid ? freq_ : nan;
    const double freq_smooth = valid ? freq_smoothed_ : nan;
    auto near = [](double freq, double center, double tol) {
        return std::isfinite(freq) && std::fabs(freq - center) <= tol;
    };
    if (phase_ == Phase::WaitTone) {
        if (near(freq_raw, 300.0, 50.0)) {
            if (tone_start_ <= 0.0) {
                tone_start_ = t;
            } else if (t - tone_start_ >= 300.0) {
                phase_ = Phase::WaitImage;
            }
        } else if (std::isfinite(freq_raw)) {
            tone_start_ = 0.0;
        }
    } else if (phase_ == Phase::WaitImage) {
        if (near(freq_raw, 300.0, 50.0)) {
            // Still in the start tone.
        } else if (std::isfinite(freq_raw) && freq_raw >= 1000.0 &&
                   freq_raw <= 2600.0) {
            beginImage(t);
        }
    } else if (phase_ == Phase::Image) {
        tickImage(t, freq_raw, freq_smooth);
    }
}

void WefaxDecoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_)) {
        sample_rate_ = static_cast<double>(sample_rate);
        reset();
    }
    running_ = true;
    const double dt = 1000.0 / sample_rate_;
    for (size_t i = 0; i < count; ++i) {
        time_ms_ += dt;
        processSample(static_cast<double>(mono[i]), time_ms_, dt);
    }
}

DecoderStatus WefaxDecoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::WEFAX;
    st.running = running_;
    const std::string base = std::to_string(lpm_) + " LPM IOC" +
                             std::to_string(ioc()) + " " +
                             std::to_string(width_) + " px";
    if (!running_) {
        st.status = "idle";
    } else if (phase_ == Phase::WaitTone) {
        st.status = "waiting for 300Hz start tone (" + base + ")";
    } else if (phase_ == Phase::WaitImage) {
        st.status = "start tone detected, waiting for image (" + base + ")";
    } else if (phase_ == Phase::Image) {
        st.status = "receiving (" + base + ") " + std::to_string(used_lines_) + " lines";
    } else {
        st.status = "complete: " + std::to_string(used_lines_) + " lines (" + base + ")";
    }
    return st;
}

bool WefaxDecoder::takeCompletedImage(WefaxImage* out)
{
    if (!has_completed_) {
        return false;
    }
    if (out != nullptr) {
        *out = completed_image_;
    }
    has_completed_ = false;
    return true;
}

// --- WSPR ---

namespace {

const int kWsprSync[162] = {
    1, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 1, 0, 0, 1, 0, 1, 1, 1, 1, 0,
    0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 1, 1, 0, 0, 1, 1, 0, 1,
    0, 0, 0, 1, 1, 0, 1, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 0, 1, 0, 1, 0, 0, 1, 0, 0, 1, 0,
    1, 1, 0, 0, 0, 1, 1, 0, 1, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 1, 1,
    1, 0, 1, 1, 0, 0, 1, 1, 0, 1, 0, 0, 0, 1, 1, 1, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, 1,
    0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 1, 0, 1, 1, 0, 0, 0, 1, 1, 0, 0, 0,
};
static_assert(sizeof(kWsprSync) / sizeof(kWsprSync[0]) == 162, "WSPR sync length");

constexpr uint32_t kWsprPoly0 = 0xF2D05351U;
constexpr uint32_t kWsprPoly1 = 0xE4613C47U;
constexpr const char* kWsprCallChars = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ ";
constexpr double kWsprBinHz = 375.0 / 4096.0;
constexpr int kWsprBinSpacing = 16;

uint32_t wsprParity32(uint32_t v)
{
    v ^= v >> 16;
    v ^= v >> 8;
    v ^= v >> 4;
    v &= 0x0fU;
    return (0x6996U >> v) & 1U;
}

int wsprReverse8(int v)
{
    int r = 0;
    for (int i = 0; i < 8; ++i) {
        r = (r << 1) | ((v >> i) & 1);
    }
    return r;
}

bool wsprUnpack(const int* bits, std::string* callsign, std::string* locator, int* power_out)
{
    uint32_t call = 0;
    for (int i = 0; i < 28; ++i) {
        call = (call * 2U + static_cast<uint32_t>(bits[i] & 1)) & 0xFFFFFFFFU;
    }
    uint32_t locpow = 0;
    for (int i = 28; i < 50; ++i) {
        locpow = (locpow * 2U + static_cast<uint32_t>(bits[i] & 1)) & 0xFFFFFFFFU;
    }
    uint32_t x = call;
    int ci[6];
    ci[5] = static_cast<int>(x % 27U) + 10;
    x /= 27U;
    ci[4] = static_cast<int>(x % 27U) + 10;
    x /= 27U;
    ci[3] = static_cast<int>(x % 27U) + 10;
    x /= 27U;
    ci[2] = static_cast<int>(x % 10U);
    x /= 10U;
    ci[1] = static_cast<int>(x % 36U);
    ci[0] = static_cast<int>(x / 36U);
    const size_t call_chars_len = std::strlen(kWsprCallChars);
    std::string call_text;
    for (int i = 0; i < 6; ++i) {
        if (ci[i] < 0 || static_cast<size_t>(ci[i]) >= call_chars_len) {
            return false;
        }
        call_text.push_back(kWsprCallChars[ci[i]]);
    }
    // Trim leading and trailing spaces.
    size_t b = 0;
    while (b < call_text.size() && call_text[b] == ' ') {
        ++b;
    }
    size_t e = call_text.size();
    while (e > b && call_text[e - 1] == ' ') {
        --e;
    }
    call_text = call_text.substr(b, e - b);
    if (call_text.empty()) {
        return false;
    }

    const int power = static_cast<int>(locpow & 127U) - 64;
    if (power < 0 || power > 60) {
        return false;
    }
    const uint32_t locator_val = locpow / 128U;
    const int d = static_cast<int>(locator_val % 10U);
    const uint32_t m = (locator_val - static_cast<uint32_t>(d)) / 10U;
    const int b_letter = static_cast<int>(m % 18U);
    const uint32_t n = (m - static_cast<uint32_t>(b_letter)) / 18U;
    const int xx = 179 - static_cast<int>(n);
    const int c = xx % 10;
    const int a = (xx - c) / 10;
    if (a < 0 || a > 17 || b_letter < 0 || b_letter > 17 || c < 0 || c > 9 ||
        d < 0 || d > 9) {
        return false;
    }
    std::string loc_text;
    loc_text.push_back(static_cast<char>('A' + a));
    loc_text.push_back(static_cast<char>('A' + b_letter));
    loc_text.push_back(static_cast<char>('0' + c));
    loc_text.push_back(static_cast<char>('0' + d));
    *callsign = call_text;
    *locator = loc_text;
    *power_out = power;
    return true;
}

} // namespace

uint64_t wsprNextSlotStartMs(uint64_t now_ms)
{
    const uint64_t period_ms = 120000U;
    uint64_t candidate = (now_ms / period_ms) * period_ms + 1000U;
    if (now_ms > candidate + 500U) {
        candidate += period_ms;
    }
    return candidate;
}

WsprDecodeOutput wsprDecodeSlot(const float* samples, size_t count, uint32_t sample_rate)
{
    WsprDecodeOutput output;
    if (samples == nullptr || sample_rate != 48000U) {
        output.error = "WSPR needs 48000 Hz audio";
        return output;
    }
    const size_t slot_len = 162U * 256U * 128U;
    if (count < slot_len) {
        output.error = "audio length too short for WSPR slot";
        return output;
    }
    const size_t base_len = 162U * 256U;
    std::vector<float> bi(base_len, 0.0f);
    std::vector<float> bq(base_len, 0.0f);
    float cos_tab[32];
    float sin_tab[32];
    for (int i = 0; i < 32; ++i) {
        const double ang = 2.0 * kPi * static_cast<double>(i) / 32.0;
        cos_tab[i] = static_cast<float>(std::cos(ang));
        sin_tab[i] = static_cast<float>(std::sin(ang));
    }
    const double alpha = 1.0 - std::exp(-2.0 * kPi * 140.0 / 48000.0);
    double i1 = 0.0, i2 = 0.0, q1 = 0.0, q2 = 0.0;
    size_t out_idx = 0;
    for (size_t n = 0; n < slot_len; ++n) {
        const double x = static_cast<double>(samples[n]);
        const int idx = static_cast<int>(n & 31U);
        const double mi = x * cos_tab[idx];
        const double mq = -x * sin_tab[idx];
        i1 += (mi - i1) * alpha;
        i2 += (i1 - i2) * alpha;
        q1 += (mq - q1) * alpha;
        q2 += (q1 - q2) * alpha;
        if ((n & 127U) == 127U) {
            if (out_idx < base_len) {
                bi[out_idx] = static_cast<float>(i2);
                bq[out_idx] = static_cast<float>(q2);
                ++out_idx;
            }
        }
    }

    constexpr int nfft = 4096;
    const double bin_hz = kWsprBinHz;
    std::vector<float> spec(162U * static_cast<size_t>(nfft), 0.0f);
    std::vector<std::complex<float>> work(static_cast<size_t>(nfft));
    for (int s = 0; s < 162; ++s) {
        std::fill(work.begin(), work.end(), std::complex<float>(0.0f, 0.0f));
        const size_t off = static_cast<size_t>(s) * 256U;
        for (size_t k = 0; k < 256U; ++k) {
            work[k] = std::complex<float>(bi[off + k], bq[off + k]);
        }
        dsp::fft(work, false);
        const size_t out_off = static_cast<size_t>(s) * static_cast<size_t>(nfft);
        for (int b = 0; b < nfft; ++b) {
            spec[out_off + static_cast<size_t>(b)] =
                std::norm(work[static_cast<size_t>(b)]);
        }
    }

    const int max_c = static_cast<int>(std::floor(100.0 / bin_hz));
    const int spacing = kWsprBinSpacing;
    double total_power = 0.0;
    for (float p : spec) {
        total_power += p;
    }
    const double avg_bin_power = total_power / static_cast<double>(162U * nfft);

    struct Peak {
        int c;
        int score;
        double power;
    };
    std::vector<Peak> peaks;
    const int min_peak_score = 84;
    for (int c = -max_c; c <= max_c; ++c) {
        int score = 0;
        double cand_power = 0.0;
        for (int s = 0; s < 162; ++s) {
            const size_t off = static_cast<size_t>(s) * static_cast<size_t>(nfft);
            double bp = -1.0;
            int bt = 0;
            for (int k = 0; k < 4; ++k) {
                int b = (c + k * spacing) % nfft;
                if (b < 0) {
                    b += nfft;
                }
                const double p = spec[off + static_cast<size_t>(b)];
                if (p > bp) {
                    bp = p;
                    bt = k;
                }
            }
            cand_power += bp;
            if ((bt & 1) == kWsprSync[s]) {
                ++score;
            }
        }
        if (score >= min_peak_score) {
            peaks.push_back(Peak{c, score, cand_power});
        }
    }
    std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) {
        if (a.score != b.score) {
            return a.score > b.score;
        }
        return a.power > b.power;
    });
    output.peaks = static_cast<int>(peaks.size());

    std::vector<uint8_t> coded(162, 0);
    uint8_t data_bits[162];
    int msg_bits[81];
    struct Candidate {
        bool ok = false;
        bool has_msg = false;
        WsprResult result;
        int sync = 0;
        double base_freq = 0.0;
        int parity_ok = 0;
        int tail_ones = 0;
        double snr_est = 0.0;
    };
    auto tryCandidate = [&](int c, int score) {
        Candidate cand;
        double sig_sum = 0.0;
        for (int s = 0; s < 162; ++s) {
            const size_t off = static_cast<size_t>(s) * static_cast<size_t>(nfft);
            const int sync_bit = kWsprSync[s];
            int b0 = (c + sync_bit * spacing) % nfft;
            if (b0 < 0) {
                b0 += nfft;
            }
            int b1 = (c + (sync_bit + 2) * spacing) % nfft;
            if (b1 < 0) {
                b1 += nfft;
            }
            const double p0 = spec[off + static_cast<size_t>(b0)];
            const double p1 = spec[off + static_cast<size_t>(b1)];
            if (p1 > p0) {
                data_bits[s] = 1;
                sig_sum += p1;
            } else {
                data_bits[s] = 0;
                sig_sum += p0;
            }
        }
        int src = 0;
        for (int i = 0; i < 256 && src < 162; ++i) {
            const int dest = wsprReverse8(i);
            if (dest < 162) {
                coded[static_cast<size_t>(src)] = data_bits[dest];
                ++src;
            }
        }
        uint32_t reg = 0;
        int parity_ok = 0;
        for (int i = 0; i < 81; ++i) {
            const uint32_t c1 = coded[static_cast<size_t>(2 * i)];
            const uint32_t c2 = coded[static_cast<size_t>(2 * i + 1)];
            const uint32_t known = (reg << 1) & 0xFFFFFFFFU;
            const uint32_t p1 = wsprParity32(known & kWsprPoly0);
            const uint32_t p2 = wsprParity32(known & kWsprPoly1);
            const uint32_t b = c1 ^ p1;
            if ((p2 ^ b) == c2) {
                ++parity_ok;
            }
            reg = (known | b) & 0xFFFFFFFFU;
            msg_bits[i] = static_cast<int>(b);
        }
        int tail_ones = 0;
        for (int i = 50; i < 81; ++i) {
            tail_ones += msg_bits[i];
        }
        const double avg_sig = sig_sum / 162.0;
        const double snr_est =
            10.0 * std::log10(std::max(avg_sig, 1e-12) / std::max(avg_bin_power, 1e-12));
        const double base_freq = 1500.0 + static_cast<double>(c) * bin_hz;
        std::string callsign;
        std::string locator;
        int power = 0;
        const bool has_msg = wsprUnpack(msg_bits, &callsign, &locator, &power);
        cand.ok = has_msg && score >= 88 && parity_ok >= 50 && tail_ones <= 12;
        cand.has_msg = has_msg;
        cand.sync = score;
        cand.base_freq = base_freq;
        cand.parity_ok = parity_ok;
        cand.tail_ones = tail_ones;
        cand.snr_est = snr_est;
        if (has_msg) {
            cand.result.callsign = callsign;
            cand.result.locator = locator;
            cand.result.power_dbm = power;
            cand.result.base_freq_hz = base_freq;
            cand.result.sync = score;
            cand.result.parity_ok = parity_ok;
            cand.result.snr_est_db = snr_est;
        }
        return cand;
    };

    const int min_sep_bins = 40;
    int tried = 0;
    bool have_best = false;
    int best_sync = 0;
    double best_freq = 0.0;
    std::vector<int> tried_centers;
    for (const Peak& pk : peaks) {
        if (tried >= 60) {
            break;
        }
        bool near = false;
        for (int tc : tried_centers) {
            if (std::abs(tc - pk.c) < min_sep_bins) {
                near = true;
                break;
            }
        }
        if (near) {
            continue;
        }
        tried_centers.push_back(pk.c);
        ++tried;
        Candidate cand = tryCandidate(pk.c, pk.score);
        if (!have_best || cand.sync > best_sync) {
            have_best = true;
            best_sync = cand.sync;
            best_freq = cand.base_freq;
        }
        if (cand.ok && cand.has_msg) {
            bool seen = false;
            for (const WsprResult& existing : output.results) {
                if (existing.callsign == cand.result.callsign) {
                    seen = true;
                    break;
                }
            }
            if (!seen) {
                output.results.push_back(cand.result);
            }
        }
    }
    output.tried = tried;
    output.best_sync = best_sync;
    output.best_freq_hz = best_freq;
    std::sort(output.results.begin(), output.results.end(),
              [](const WsprResult& a, const WsprResult& b) {
                  return a.base_freq_hz < b.base_freq_hz;
              });
    return output;
}

WsprDecoder::WsprDecoder()
    : Decoder(DecoderMode::WSPR)
{
    reset();
}

void WsprDecoder::reset()
{
    running_ = false;
    std::vector<float>().swap(slot_buffer_);
    fill_ = 0;
    slots_decoded_ = 0;
    last_slot_results_ = 0;
    results_.clear();
}

void WsprDecoder::decodeCollectedSlot()
{
    const WsprDecodeOutput output =
        wsprDecodeSlot(slot_buffer_.data(), slot_buffer_.size(), 48000U);
    results_ = output.results;
    last_slot_results_ = static_cast<int>(results_.size());
    ++slots_decoded_;
    if (!output.error.empty()) {
        appendText("WSPR error: " + output.error + "\n");
        return;
    }
    for (const WsprResult& item : results_) {
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "%s %s %d dBm  |  %.1f Hz  sync %d/162  SNR~%.1f dB\n",
                      item.callsign.c_str(), item.locator.c_str(), item.power_dbm,
                      item.base_freq_hz, item.sync, item.snr_est_db);
        appendText(buf);
    }
    if (results_.empty() && output.best_sync > 0) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "WSPR no decode: sync %d/162 %.1f Hz\n",
                      output.best_sync, output.best_freq_hz);
        appendText(buf);
    }
}

void WsprDecoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0 || sample_rate != 48000U) {
        return;
    }
    if (slot_buffer_.empty()) {
        slot_buffer_.assign(slotSamples(), 0.0f);
    }
    running_ = true;
    size_t offset = 0;
    while (offset < count) {
        const size_t remaining = slotSamples() - fill_;
        const size_t chunk = std::min(remaining, count - offset);
        std::memcpy(slot_buffer_.data() + fill_, mono + offset, chunk * sizeof(float));
        fill_ += chunk;
        offset += chunk;
        if (fill_ >= slotSamples()) {
            decodeCollectedSlot();
            fill_ = 0;
        }
    }
}

DecoderStatus WsprDecoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::WSPR;
    st.running = running_;
    st.tone_hz = 1500.0;
    st.baud = 1.46484375;
    if (!running_) {
        st.status = "idle";
    } else if (slots_decoded_ > 0 && fill_ == 0) {
        st.status = "decoded " + std::to_string(last_slot_results_) +
                    " in last slot (slots=" + std::to_string(slots_decoded_) + ")";
    } else {
        const int pct = static_cast<int>(fill_ * 100U / slotSamples());
        st.status = "collecting " + std::to_string(pct) + "% (slot 110.6 s)";
    }
    return st;
}

// --- FT8 (vendored ft8_lib) ---

namespace {

constexpr int kFt8MinScore = 10;
constexpr int kFt8MaxCandidates = 140;
constexpr int kFt8LdpcIterations = 25;

bool ft8IsGrid(const std::string& token)
{
    if (token.size() != 4 && token.size() != 6) {
        return false;
    }
    if (token[0] < 'A' || token[0] > 'R' || token[1] < 'A' || token[1] > 'R' ||
        !std::isdigit(static_cast<unsigned char>(token[2])) ||
        !std::isdigit(static_cast<unsigned char>(token[3]))) {
        return false;
    }
    if (token.size() == 6 &&
        (!std::isalpha(static_cast<unsigned char>(token[4])) ||
         !std::isalpha(static_cast<unsigned char>(token[5])))) {
        return false;
    }
    return true;
}

bool ft8IsReport(const std::string& token)
{
    size_t i = 0;
    if (i < token.size() && token[i] == 'R') {
        ++i;
    }
    if (i < token.size() && (token[i] == '+' || token[i] == '-')) {
        ++i;
    }
    size_t digits = 0;
    while (i < token.size() && std::isdigit(static_cast<unsigned char>(token[i]))) {
        ++i;
        ++digits;
    }
    return i == token.size() && digits >= 1 && digits <= 2 && token.size() >= 2;
}

void ft8ParseText(const std::string& text, Ft8Message* out)
{
    std::vector<std::string> tokens;
    std::string cur;
    for (char c : text) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!cur.empty()) {
                tokens.push_back(cur);
                cur.clear();
            }
        } else {
            cur.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (!cur.empty()) {
        tokens.push_back(cur);
    }
    if (tokens.empty()) {
        out->type = "OTHER";
        return;
    }
    auto findGrid = [&](size_t start) -> std::string {
        for (size_t i = start; i < tokens.size(); ++i) {
            if (ft8IsGrid(tokens[i])) {
                return tokens[i];
            }
        }
        return {};
    };
    if (tokens[0] == "CQ") {
        out->type = "CQ";
        size_t i = 1;
        if (i < tokens.size() &&
            (tokens[i] == "DX" || tokens[i] == "TEST" || tokens[i] == "NA" ||
             tokens[i] == "SA" || tokens[i] == "EU" || tokens[i] == "AS" ||
             tokens[i] == "AF" || tokens[i] == "OC")) {
            ++i;
        }
        if (i < tokens.size()) {
            out->from = tokens[i++];
        }
        out->grid = findGrid(i);
        for (size_t j = i; j < tokens.size(); ++j) {
            if (!out->payload.empty()) {
                out->payload += " ";
            }
            out->payload += tokens[j];
        }
        return;
    }
    if (tokens.size() == 1) {
        out->from = tokens[0];
        out->type = "OTHER";
        return;
    }
    out->from = tokens[0];
    out->to = tokens[1];
    out->grid = findGrid(2);
    for (size_t i = 2; i < tokens.size(); ++i) {
        if (out->report.empty() && ft8IsReport(tokens[i])) {
            out->report = tokens[i];
        }
        if (!out->payload.empty()) {
            out->payload += " ";
        }
        out->payload += tokens[i];
    }
    bool rr73 = false, rrr = false, seventy_three = false;
    for (size_t i = 2; i < tokens.size(); ++i) {
        if (tokens[i] == "RR73") {
            rr73 = true;
        } else if (tokens[i] == "RRR") {
            rrr = true;
        } else if (tokens[i] == "73") {
            seventy_three = true;
        }
    }
    if (rr73) {
        out->type = "RR73";
    } else if (rrr) {
        out->type = "RRR";
    } else if (seventy_three) {
        out->type = "73";
    } else if (!out->report.empty()) {
        out->type = "REPORT";
    } else if (!out->grid.empty()) {
        out->type = "GRID";
    } else if (tokens.size() > 2) {
        out->type = "FREETEXT";
    } else {
        out->type = "OTHER";
    }
}

} // namespace

uint64_t ft8NextSlotStartMs(uint64_t now_ms)
{
    const uint64_t period_ms = 15000U;
    uint64_t candidate = (now_ms / period_ms) * period_ms;
    if (now_ms > candidate + 500U) {
        candidate += period_ms;
    }
    return candidate;
}

struct Ft8Decoder::Impl {
    monitor_t mon {};
    bool monitor_ready = false;
    int down_ratio = 4;
    int down_pos = 0;
    double down_sum = 0.0;
    std::vector<float> block;
    size_t block_fill = 0;
    size_t slot_samples = 0;

    ~Impl()
    {
        if (monitor_ready) {
            monitor_free(&mon);
        }
    }

    bool initMonitor(int ratio)
    {
        down_ratio = ratio;
        slot_samples = 0;
        monitor_config_t cfg {};
        cfg.f_min = 200.0f;
        cfg.f_max = 3000.0f;
        cfg.sample_rate = 12000;
        cfg.time_osr = 2;
        cfg.freq_osr = 2;
        cfg.protocol = FTX_PROTOCOL_FT8;
        monitor_init(&mon, &cfg);
        monitor_ready = true;
        block.assign(static_cast<size_t>(mon.block_size), 0.0f);
        block_fill = 0;
        down_pos = 0;
        down_sum = 0.0;
        return mon.block_size > 0 && mon.wf.max_blocks > 0;
    }
};

Ft8Decoder::Ft8Decoder()
    : Decoder(DecoderMode::FT8)
{
    reset();
}

Ft8Decoder::~Ft8Decoder() = default;

void Ft8Decoder::reset()
{
    running_ = false;
    impl_.reset();
    blocks_processed_ = 0;
    slots_decoded_ = 0;
    last_slot_messages_ = 0;
    messages_.clear();
}

void Ft8Decoder::decodeCurrentSlot()
{
    messages_.clear();
    if (!impl_ || !impl_->monitor_ready) {
        return;
    }
    const ftx_waterfall_t* wf = &impl_->mon.wf;
    ftx_candidate_t candidates[kFt8MaxCandidates];
    const int num_candidates = ftx_find_candidates(wf, kFt8MaxCandidates, candidates,
                                                   kFt8MinScore);
    std::vector<ftx_message_t> decoded;
    for (int i = 0; i < num_candidates; ++i) {
        const ftx_candidate_t* cand = &candidates[i];
        ftx_message_t msg;
        ftx_decode_status_t status {};
        if (!ftx_decode_candidate(wf, cand, kFt8LdpcIterations, &msg, &status)) {
            continue;
        }
        bool duplicate = false;
        for (const ftx_message_t& existing : decoded) {
            if (existing.hash == msg.hash &&
                std::memcmp(existing.payload, msg.payload, FTX_PAYLOAD_LENGTH_BYTES) == 0) {
                duplicate = true;
                break;
            }
        }
        if (duplicate) {
            continue;
        }
        decoded.push_back(msg);
        char text[FTX_MAX_MESSAGE_LENGTH];
        ftx_message_offsets_t offsets;
        if (ftx_message_decode(&msg, nullptr, text, &offsets) != FTX_MESSAGE_RC_OK) {
            continue;
        }
        Ft8Message item;
        item.text = text;
        ft8ParseText(item.text, &item);
        item.db = static_cast<float>(cand->score) * 0.5f;
        item.dt = (static_cast<float>(cand->time_offset) +
                   static_cast<float>(cand->time_sub) / static_cast<float>(wf->time_osr)) *
                  impl_->mon.symbol_period;
        item.df = (static_cast<float>(impl_->mon.min_bin) +
                   static_cast<float>(cand->freq_offset) +
                   static_cast<float>(cand->freq_sub) / static_cast<float>(wf->freq_osr)) /
                  impl_->mon.symbol_period;
        messages_.push_back(item);
        char line[192];
        std::snprintf(line, sizeof(line), "%s  |  %.1f Hz  dt %+.2f s  %+.1f dB\n",
                      item.text.c_str(), static_cast<double>(item.df),
                      static_cast<double>(item.dt), static_cast<double>(item.db));
        appendText(line);
    }
    last_slot_messages_ = static_cast<int>(messages_.size());
    ++slots_decoded_;
}

void Ft8Decoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    int ratio = 0;
    if (sample_rate == 48000U) {
        ratio = 4;
    } else if (sample_rate == 24000U) {
        ratio = 2;
    } else if (sample_rate == 12000U) {
        ratio = 1;
    } else {
        return;
    }
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (!impl_->monitor_ready) {
        if (!impl_->initMonitor(ratio)) {
            return;
        }
    } else if (impl_->down_ratio != ratio) {
        return;
    }
    running_ = true;
    auto pushSample = [this](float sample) {
        Impl& im = *impl_;
        if (im.block.empty()) {
            return;
        }
        ++im.slot_samples;
        if (blocks_processed_ < static_cast<size_t>(maxBlocks())) {
            im.block[im.block_fill++] = sample;
            if (im.block_fill >= im.block.size()) {
                monitor_process(&im.mon, im.block.data());
                im.block_fill = 0;
                ++blocks_processed_;
            }
        }
        // Decode on the exact 15-second (180000 samples @ 12 kHz) boundary;
        // monitor stores the first 93 blocks (14.88 s), the tail is ignored.
        if (im.slot_samples >= 180000U) {
            decodeCurrentSlot();
            monitor_reset(&im.mon);
            blocks_processed_ = 0;
            im.block_fill = 0;
            im.slot_samples = 0;
        }
    };
    if (ratio == 1) {
        for (size_t i = 0; i < count; ++i) {
            pushSample(mono[i]);
        }
        return;
    }
    for (size_t i = 0; i < count; ++i) {
        impl_->down_sum += static_cast<double>(mono[i]);
        ++impl_->down_pos;
        if (impl_->down_pos >= ratio) {
            const float averaged =
                static_cast<float>(impl_->down_sum / static_cast<double>(ratio));
            impl_->down_sum = 0.0;
            impl_->down_pos = 0;
            pushSample(averaged);
        }
    }
}

DecoderStatus Ft8Decoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::FT8;
    st.running = running_;
    st.tone_hz = 1000.0;
    st.baud = 6.25;
    if (!running_) {
        st.status = "idle";
    } else if (slots_decoded_ > 0 && blocks_processed_ == 0 &&
               (impl_ == nullptr || impl_->slot_samples == 0)) {
        st.status = "decoded " + std::to_string(last_slot_messages_) +
                    " in last slot (slots=" + std::to_string(slots_decoded_) + ")";
    } else {
        const double collected = impl_ != nullptr ? static_cast<double>(impl_->slot_samples)
                                                  : 0.0;
        int pct = static_cast<int>(collected * 100.0 / 180000.0);
        pct = std::clamp(pct, 0, 100);
        st.status = "collecting " + std::to_string(pct) + "% (slot 15 s)";
    }
    return st;
}

// --- DRM30 IQ/IF front-end ---

namespace {

std::complex<double> drmFromPhase(double amplitude, int phase_index)
{
    const double angle = 2.0 * kPi * static_cast<double>(phase_index % 1024) / 1024.0;
    return std::complex<double>(amplitude * std::cos(angle), amplitude * std::sin(angle));
}

bool drmModeBPilot(int s, int k, std::complex<double>* out)
{
    // Time references (symbol 0), table 54.
    static const int time_k[] = {14, 16, 18, 20, 24, 26, 32, 36, 42, 44,
                                 48, 49, 50, 54, 56, 62, 64, 66, 68};
    static const int time_phase[] = {304, 331, 108, 620, 192, 704, 44, 432, 588, 844,
                                     651, 651, 651, 460, 460, 944, 555, 940, 428};
    if (s == 0) {
        for (size_t i = 0; i < sizeof(time_k) / sizeof(time_k[0]); ++i) {
            if (time_k[i] == k) {
                *out = drmFromPhase(std::sqrt(2.0), time_phase[i]);
                return true;
            }
        }
    }
    // Frequency references, table 51/52 (all symbols).
    static const int freq_k[] = {16, 48, 64};
    static const int freq_phase[] = {331, 651, 555};
    for (size_t i = 0; i < sizeof(freq_k) / sizeof(freq_k[0]); ++i) {
        if (freq_k[i] == k) {
            *out = drmFromPhase(std::sqrt(2.0), freq_phase[i]);
            return true;
        }
    }
    // Gain references, table 58 / 60 / mode B phase tables.
    const int n = s % 3;
    const int m = s / 3;
    if (m < 0 || m >= 5) {
        return false;
    }
    const int base = 1 + 2 * n;
    if (k < -103 || k > 103 || ((k - base) % 6) != 0) {
        return false;
    }
    const int p = (k - base) / 6;
    static const int w1024[3][5] = {
        {512, 0, 512, 0, 512},
        {0, 512, 0, 512, 0},
        {512, 0, 512, 0, 512},
    };
    static const int z256[3][5] = {
        {0, 57, 164, 64, 12},
        {168, 255, 161, 106, 118},
        {25, 232, 132, 233, 38},
    };
    const int q1024 = 12;
    int phase = 4 * z256[n][m] + p * w1024[n][m] +
                p * p * (1 + s) * q1024;
    phase %= 1024;
    if (phase < 0) {
        phase += 1024;
    }
    double amplitude = std::sqrt(2.0);
    if (k == -103 || k == -101 || k == 101 || k == 103) {
        amplitude = 2.0; // power gain 4 edge boost for 10 kHz occupancy.
    }
    *out = drmFromPhase(amplitude, phase);
    return true;
}

size_t drmModeBFacCarriers(int s, const int** carriers)
{
    static const int lists[12][6] = {
        {13, 25, 43, 55, 67, 0},
        {15, 27, 45, 57, 69, 0},
        {17, 29, 47, 59, 71, 0},
        {19, 31, 49, 61, 73, 0},
        {9, 21, 33, 51, 63, 75},
        {11, 23, 35, 53, 65, 77},
        {13, 25, 37, 55, 67, 79},
        {15, 27, 39, 57, 69, 81},
        {17, 29, 41, 59, 71, 83},
        {19, 31, 43, 61, 73, 0},
        {21, 33, 45, 63, 75, 0},
        {23, 35, 47, 65, 77, 0},
    };
    static const size_t counts[12] = {5, 5, 5, 5, 6, 6, 6, 6, 6, 5, 5, 5};
    if (s < 2 || s > 13) {
        *carriers = nullptr;
        return 0;
    }
    *carriers = lists[s - 2];
    return counts[s - 2];
}

uint8_t drmNextPrbsBit(uint16_t& state)
{
    const uint8_t feedback = static_cast<uint8_t>(((state >> 4) & 1u) ^ ((state >> 8) & 1u));
    state = static_cast<uint16_t>(((state << 1) & 0x1FFu) | feedback);
    return feedback;
}

uint8_t drmCrc8(const uint8_t* bits, size_t count)
{
    uint8_t crc = 0xFF;
    for (size_t i = 0; i < count; ++i) {
        const uint8_t top = static_cast<uint8_t>(((crc >> 7) & 1u) ^ (bits[i] ? 1u : 0u));
        crc = static_cast<uint8_t>(crc << 1);
        if (top) {
            crc ^= 0x1Du; // x^4 + x^3 + x^2 + 1
        }
    }
    return static_cast<uint8_t>(~crc);
}

bool drmViterbiFac(const std::vector<float>& llr, uint8_t out_bits[72])
{
    // Rate 3/5 puncturing of the rate 1/6 mother code (table 27):
    // phase 0: b0,b1; phase 1: b0; phase 2: b0,b1.
    float llr0[78] = {};
    float llr1[78] = {};
    bool has0[78] = {};
    bool has1[78] = {};
    size_t r = 0;
    for (int i = 0; i < 78; ++i) {
        const int phase = i % 3;
        if (r >= llr.size()) {
            return false;
        }
        llr0[i] = llr[r];
        has0[i] = true;
        ++r;
        if (phase != 1) {
            if (r >= llr.size()) {
                return false;
            }
            llr1[i] = llr[r];
            has1[i] = true;
            ++r;
        }
    }
    if (r != llr.size()) {
        return false;
    }
    constexpr int states = 64;
    const float neg_inf = -1e30f;
    float metric[states];
    float next_metric[states];
    int prev_state[78][states];
    uint8_t dec_bit[78][states];
    for (int s = 0; s < states; ++s) {
        metric[s] = neg_inf;
    }
    metric[0] = 0.0f;
    auto bit_at = [](int state, int bit) { return (state >> bit) & 1; };
    for (int i = 0; i < 78; ++i) {
        for (int s = 0; s < states; ++s) {
            next_metric[s] = neg_inf;
            prev_state[i][s] = 0;
            dec_bit[i][s] = 0;
        }
        for (int s = 0; s < states; ++s) {
            if (metric[s] <= neg_inf * 0.5f) {
                continue;
            }
            const int max_a = i >= 72 ? 0 : 1;
            for (int a = 0; a <= max_a; ++a) {
                const int b0 = a ^ bit_at(s, 1) ^ bit_at(s, 2) ^ bit_at(s, 4) ^ bit_at(s, 5);
                const int b1 = a ^ bit_at(s, 0) ^ bit_at(s, 1) ^ bit_at(s, 2) ^ bit_at(s, 5);
                float score = metric[s];
                if (has0[i]) {
                    score += b0 == 0 ? llr0[i] : -llr0[i];
                }
                if (has1[i]) {
                    score += b1 == 0 ? llr1[i] : -llr1[i];
                }
                const int ns = ((s << 1) & 0x3F) | a;
                if (score > next_metric[ns]) {
                    next_metric[ns] = score;
                    prev_state[i][ns] = s;
                    dec_bit[i][ns] = static_cast<uint8_t>(a);
                }
            }
        }
        for (int s = 0; s < states; ++s) {
            metric[s] = next_metric[s];
        }
    }
    // Tail bits force the trellis to state 0.
    int state = 0;
    uint8_t decoded[78];
    for (int i = 77; i >= 0; --i) {
        decoded[i] = dec_bit[i][state];
        state = prev_state[i][state];
    }
    for (int i = 0; i < 72; ++i) {
        out_bits[i] = decoded[i];
    }
    return true;
}

std::vector<int> drmBitInterleaver(int xin, int t = 21)
{
    int s = 1;
    while (s < xin) {
        s <<= 1;
    }
    const int q = s / 4 - 1;
    std::vector<int> perm(static_cast<size_t>(xin), 0);
    for (int i = 1; i < xin; ++i) {
        int value = (t * perm[static_cast<size_t>(i - 1)] + q) % s;
        while (value >= xin) {
            value = (t * value + q) % s;
        }
        perm[static_cast<size_t>(i)] = value;
    }
    return perm;
}

std::vector<int> drmCellInterleaver(int cells)
{
    int s = 1;
    while (s < cells) {
        s <<= 1;
    }
    const int q = s / 4 - 1;
    const int t0 = 5;
    std::vector<int> perm(static_cast<size_t>(cells), 0);
    for (int i = 1; i < cells; ++i) {
        int value = (t0 * perm[static_cast<size_t>(i - 1)] + q) % s;
        while (value >= cells) {
            value = (t0 * value + q) % s;
        }
        perm[static_cast<size_t>(i)] = value;
    }
    return perm;
}

bool drmViterbiRateHalf(const std::vector<float>& llr, int data_bits, uint8_t* out_bits)
{
    const int steps = data_bits + 6;
    if (static_cast<int>(llr.size()) != steps * 2) {
        return false;
    }
    constexpr int states = 64;
    const float neg_inf = -1e30f;
    float metric[states];
    float next_metric[states];
    std::vector<int> prev_state(static_cast<size_t>(steps * states), 0);
    std::vector<uint8_t> dec_bit(static_cast<size_t>(steps * states), 0);
    for (int s = 0; s < states; ++s) {
        metric[s] = neg_inf;
    }
    metric[0] = 0.0f;
    auto bit_at = [](int state, int bit) { return (state >> bit) & 1; };
    for (int i = 0; i < steps; ++i) {
        for (int s = 0; s < states; ++s) {
            next_metric[s] = neg_inf;
            prev_state[static_cast<size_t>(i * states + s)] = 0;
            dec_bit[static_cast<size_t>(i * states + s)] = 0;
        }
        const float l0 = llr[static_cast<size_t>(i * 2)];
        const float l1 = llr[static_cast<size_t>(i * 2 + 1)];
        for (int s = 0; s < states; ++s) {
            if (metric[s] <= neg_inf * 0.5f) {
                continue;
            }
            const int max_a = i >= data_bits ? 0 : 1;
            for (int a = 0; a <= max_a; ++a) {
                const int b0 = a ^ bit_at(s, 1) ^ bit_at(s, 2) ^ bit_at(s, 4) ^ bit_at(s, 5);
                const int b1 = a ^ bit_at(s, 0) ^ bit_at(s, 1) ^ bit_at(s, 2) ^ bit_at(s, 5);
                const float score = metric[s] + (b0 == 0 ? l0 : -l0) + (b1 == 0 ? l1 : -l1);
                const int ns = ((s << 1) & 0x3F) | a;
                if (score > next_metric[ns]) {
                    next_metric[ns] = score;
                    prev_state[static_cast<size_t>(i * states + ns)] = s;
                    dec_bit[static_cast<size_t>(i * states + ns)] = static_cast<uint8_t>(a);
                }
            }
        }
        for (int s = 0; s < states; ++s) {
            metric[s] = next_metric[s];
        }
    }
    int state = 0;
    std::vector<uint8_t> decoded(static_cast<size_t>(steps), 0);
    for (int i = steps - 1; i >= 0; --i) {
        decoded[static_cast<size_t>(i)] = dec_bit[static_cast<size_t>(i * states + state)];
        state = prev_state[static_cast<size_t>(i * states + state)];
    }
    for (int i = 0; i < data_bits; ++i) {
        out_bits[i] = decoded[static_cast<size_t>(i)];
    }
    return true;
}

bool drmViterbiTwoLevel(const std::vector<float>& llr, int data_bits, int rate_mode,
                        int tail_rp, uint8_t* out_bits)
{
    const int steps = data_bits + 6;
    constexpr int states = 64;
    const float neg_inf = -1e30f;
    float metric[states];
    float next_metric[states];
    std::vector<int> prev_state(static_cast<size_t>(steps * states), 0);
    std::vector<uint8_t> dec_bit(static_cast<size_t>(steps * states), 0);
    for (int s = 0; s < states; ++s) {
        metric[s] = neg_inf;
    }
    metric[0] = 0.0f;
    auto bit_at = [](int state, int bit) { return (state >> bit) & 1; };
    size_t r = 0;
    for (int i = 0; i < steps; ++i) {
        for (int s = 0; s < states; ++s) {
            next_metric[s] = neg_inf;
            prev_state[static_cast<size_t>(i * states + s)] = 0;
            dec_bit[static_cast<size_t>(i * states + s)] = 0;
        }
        float l0 = 0.0f;
        float l1 = 0.0f;
        float l2 = 0.0f;
        bool has0 = false;
        bool has1 = false;
        bool has2 = false;
        if (i < data_bits) {
            if (rate_mode == 0) { // 1/3
                if (r + 3 > llr.size()) return false;
                l0 = llr[r];
                l1 = llr[r + 1];
                l2 = llr[r + 2];
                r += 3;
                has0 = has1 = has2 = true;
            } else if (rate_mode == 1) { // 1/2
                if (r + 2 > llr.size()) return false;
                l0 = llr[r];
                l1 = llr[r + 1];
                r += 2;
                has0 = has1 = true;
            } else if (rate_mode == 2) { // 2/3
                if (i % 2 == 0) {
                    if (r + 2 > llr.size()) return false;
                    l0 = llr[r];
                    l1 = llr[r + 1];
                    r += 2;
                    has0 = has1 = true;
                } else {
                    if (r + 1 > llr.size()) return false;
                    l0 = llr[r];
                    ++r;
                    has0 = true;
                }
            } else { // 3/4
                if (i % 3 == 0) {
                    if (r + 2 > llr.size()) return false;
                    l0 = llr[r];
                    l1 = llr[r + 1];
                    r += 2;
                    has0 = has1 = true;
                } else {
                    if (r + 1 > llr.size()) return false;
                    l0 = llr[r];
                    ++r;
                    has0 = true;
                }
            }
        } else {
            const int k = i - data_bits;
            if (r + 2 > llr.size()) return false;
            l0 = llr[r];
            l1 = llr[r + 1];
            r += 2;
            has0 = has1 = true;
            const bool b2 = (tail_rp == 1 && k == 0) ||
                            (tail_rp == 2 && (k == 0 || k == 3));
            if (b2) {
                if (r + 1 > llr.size()) return false;
                l2 = llr[r];
                ++r;
                has2 = true;
            }
        }
        for (int s = 0; s < states; ++s) {
            if (metric[s] <= neg_inf * 0.5f) {
                continue;
            }
            const int max_a = i >= data_bits ? 0 : 1;
            for (int a = 0; a <= max_a; ++a) {
                const int b0 = a ^ bit_at(s, 1) ^ bit_at(s, 2) ^ bit_at(s, 4) ^ bit_at(s, 5);
                const int b1 = a ^ bit_at(s, 0) ^ bit_at(s, 1) ^ bit_at(s, 2) ^ bit_at(s, 5);
                const int b2 = a ^ bit_at(s, 0) ^ bit_at(s, 3) ^ bit_at(s, 5);
                float score = metric[s];
                if (has0) score += b0 == 0 ? l0 : -l0;
                if (has1) score += b1 == 0 ? l1 : -l1;
                if (has2) score += b2 == 0 ? l2 : -l2;
                const int ns = ((s << 1) & 0x3F) | a;
                if (score > next_metric[ns]) {
                    next_metric[ns] = score;
                    prev_state[static_cast<size_t>(i * states + ns)] = s;
                    dec_bit[static_cast<size_t>(i * states + ns)] = static_cast<uint8_t>(a);
                }
            }
        }
        for (int s = 0; s < states; ++s) {
            metric[s] = next_metric[s];
        }
    }
    if (r != llr.size()) {
        return false;
    }
    int state = 0;
    std::vector<uint8_t> decoded(static_cast<size_t>(steps), 0);
    for (int i = steps - 1; i >= 0; --i) {
        decoded[static_cast<size_t>(i)] = dec_bit[static_cast<size_t>(i * states + state)];
        state = prev_state[static_cast<size_t>(i * states + state)];
    }
    for (int i = 0; i < data_bits; ++i) {
        out_bits[i] = decoded[static_cast<size_t>(i)];
    }
    return true;
}

uint16_t drmCrc16(const uint8_t* bits, size_t count)
{
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < count; ++i) {
        const uint16_t top = static_cast<uint16_t>(((crc >> 15) & 1u) ^ (bits[i] ? 1u : 0u));
        crc = static_cast<uint16_t>(crc << 1);
        if (top) {
            crc ^= 0x1021u; // x^12 + x^5 + 1
        }
    }
    return static_cast<uint16_t>(~crc);
}

void drmParseSdcEntities(const uint8_t* data_bits, int data_bit_count,
                         std::vector<DrmSdcEntity>& entities,
                         std::vector<std::string>& labels)
{
    int bitpos = 0;
    while (bitpos + 16 <= data_bit_count) {
        bool any_one = false;
        for (int i = bitpos; i < data_bit_count; ++i) {
            if (data_bits[i]) {
                any_one = true;
                break;
            }
        }
        if (!any_one) {
            break;
        }
        int length = 0;
        for (int i = 0; i < 7; ++i) {
            length = (length << 1) | (data_bits[bitpos + i] ? 1 : 0);
        }
        const bool version = data_bits[bitpos + 7] != 0;
        int type = 0;
        for (int i = 0; i < 4; ++i) {
            type = (type << 1) | (data_bits[bitpos + 8 + i] ? 1 : 0);
        }
        bitpos += 12;
        const int body_bits_count = 4 + length * 8;
        if (bitpos + body_bits_count > data_bit_count) {
            break;
        }
        DrmSdcEntity entity;
        entity.type = type;
        entity.version = version;
        entity.length = length;
        entity.body_bits.reserve(static_cast<size_t>(body_bits_count));
        for (int i = 0; i < body_bits_count; ++i) {
            entity.body_bits.push_back(data_bits[bitpos + i] ? 1 : 0);
        }
        if (type == 1 && length > 0) {
            std::string label;
            for (int i = 0; i < length; ++i) {
                int ch = 0;
                for (int b = 0; b < 8; ++b) {
                    ch = (ch << 1) | (data_bits[bitpos + 4 + i * 8 + b] ? 1 : 0);
                }
                if (ch != 0) {
                    label.push_back(static_cast<char>(ch));
                }
            }
            while (!label.empty() && (label.back() == ' ' || label.back() == '\0')) {
                label.pop_back();
            }
            if (!label.empty()) {
                labels.push_back(label);
            }
        }
        entities.push_back(std::move(entity));
        bitpos += body_bits_count;
    }
}

bool drmDecodeMsc16QamEep(const std::vector<std::complex<float>>& cells,
                          int protection_level, std::vector<uint8_t>* out_bits)
{
    if (cells.size() != 2337 || (protection_level != 0 && protection_level != 1)) {
        return false;
    }
    const int data0 = protection_level == 0 ? 1554 : 2331;
    const int data1 = protection_level == 0 ? 3108 : 3495;
    const int rate0 = protection_level == 0 ? 0 : 1; // 1/3 or 1/2
    const int rate1 = protection_level == 0 ? 2 : 3; // 2/3 or 3/4
    const int total_bits = data0 + data1;
    std::vector<float> inter0(4674, 0.0f);
    std::vector<float> inter1(4674, 0.0f);
    const double a = 1.0 / std::sqrt(10.0);
    const double re_levels[4] = {-3.0 * a, -1.0 * a, 1.0 * a, 3.0 * a};
    const int re_i0[4] = {1, 0, 1, 0};
    const int re_i1[4] = {1, 1, 0, 0};
    const double im_levels[4] = {3.0 * a, 1.0 * a, -1.0 * a, -3.0 * a};
    const int im_q0[4] = {0, 1, 0, 1};
    const int im_q1[4] = {0, 0, 1, 1};
    for (size_t m = 0; m < 2337; ++m) {
        const double r = cells[m].real();
        const double im = cells[m].imag();
        double re_metric[4];
        double im_metric[4];
        for (int j = 0; j < 4; ++j) {
            const double dr = r - re_levels[j];
            const double di = im - im_levels[j];
            re_metric[j] = -dr * dr;
            im_metric[j] = -di * di;
        }
        double i0_0 = -1e30;
        double i0_1 = -1e30;
        double i1_0 = -1e30;
        double i1_1 = -1e30;
        double q0_0 = -1e30;
        double q0_1 = -1e30;
        double q1_0 = -1e30;
        double q1_1 = -1e30;
        for (int j = 0; j < 4; ++j) {
            if (re_i0[j] == 0) i0_0 = std::max(i0_0, re_metric[j]);
            else i0_1 = std::max(i0_1, re_metric[j]);
            if (re_i1[j] == 0) i1_0 = std::max(i1_0, re_metric[j]);
            else i1_1 = std::max(i1_1, re_metric[j]);
            if (im_q0[j] == 0) q0_0 = std::max(q0_0, im_metric[j]);
            else q0_1 = std::max(q0_1, im_metric[j]);
            if (im_q1[j] == 0) q1_0 = std::max(q1_0, im_metric[j]);
            else q1_1 = std::max(q1_1, im_metric[j]);
        }
        inter0[m * 2] = static_cast<float>(i0_0 - i0_1);
        inter0[m * 2 + 1] = static_cast<float>(q0_0 - q0_1);
        inter1[m * 2] = static_cast<float>(i1_0 - i1_1);
        inter1[m * 2 + 1] = static_cast<float>(q1_0 - q1_1);
    }
    const std::vector<int> perm0 = drmBitInterleaver(4674, 13);
    const std::vector<int> perm1 = drmBitInterleaver(4674, 21);
    std::vector<float> v0(4674, 0.0f);
    std::vector<float> v1(4674, 0.0f);
    for (size_t i = 0; i < 4674; ++i) {
        v0[static_cast<size_t>(perm0[i])] = inter0[i];
        v1[static_cast<size_t>(perm1[i])] = inter1[i];
    }
    std::vector<uint8_t> l0(static_cast<size_t>(data0), 0);
    std::vector<uint8_t> l1(static_cast<size_t>(data1), 0);
    const int tail0 = protection_level == 0 ? 0 : 0;
    const int tail1 = protection_level == 0 ? 0 : 2;
    if (!drmViterbiTwoLevel(v0, data0, rate0, tail0, l0.data()) ||
        !drmViterbiTwoLevel(v1, data1, rate1, tail1, l1.data())) {
        return false;
    }
    uint16_t prbs = 0x1FF;
    out_bits->assign(static_cast<size_t>(total_bits), 0);
    for (int i = 0; i < data0; ++i) {
        (*out_bits)[static_cast<size_t>(i)] =
            static_cast<uint8_t>(l0[static_cast<size_t>(i)] ^ drmNextPrbsBit(prbs));
    }
    for (int i = 0; i < data1; ++i) {
        (*out_bits)[static_cast<size_t>(data0 + i)] =
            static_cast<uint8_t>(l1[static_cast<size_t>(i)] ^ drmNextPrbsBit(prbs));
    }
    return true;
}

bool drmViterbiTwoPart(const std::vector<float>& llr, int dataA, int rateA, int dataB,
                       int rateB, int tail_rp, uint8_t* out_bits)
{
    const int steps = dataA + dataB + 6;
    constexpr int states = 64;
    const float neg_inf = -1e30f;
    float metric[states], next_metric[states];
    std::vector<int> prev(static_cast<size_t>(steps * states), 0);
    std::vector<uint8_t> dec(static_cast<size_t>(steps * states), 0);
    for (int st = 0; st < states; ++st) metric[st] = neg_inf;
    metric[0] = 0.0f;
    size_t r = 0;
    for (int i = 0; i < steps; ++i) {
        for (int st = 0; st < states; ++st) {
            next_metric[st] = neg_inf;
            prev[static_cast<size_t>(i * states + st)] = 0;
            dec[static_cast<size_t>(i * states + st)] = 0;
        }
        float l0 = 0, l1 = 0, l2 = 0;
        bool has0 = false, has1 = false, has2 = false;
        if (i < dataA + dataB) {
            const bool partA = i < dataA;
            const int rate = partA ? rateA : rateB;
            const int idx = partA ? i : i - dataA;
            if (rate == 0) {
                if (r + 3 > llr.size()) return false;
                l0 = llr[r]; l1 = llr[r + 1]; l2 = llr[r + 2]; r += 3;
                has0 = has1 = has2 = true;
            } else if (rate == 1) {
                if (r + 2 > llr.size()) return false;
                l0 = llr[r]; l1 = llr[r + 1]; r += 2;
                has0 = has1 = true;
            } else if ((rate == 2 && idx % 2 == 0) || (rate == 3 && idx % 3 == 0)) {
                if (r + 2 > llr.size()) return false;
                l0 = llr[r]; l1 = llr[r + 1]; r += 2;
                has0 = has1 = true;
            } else {
                if (r + 1 > llr.size()) return false;
                l0 = llr[r]; ++r; has0 = true;
            }
        } else {
            const int k = i - dataA - dataB;
            if (r + 2 > llr.size()) return false;
            l0 = llr[r]; l1 = llr[r + 1]; r += 2;
            has0 = has1 = true;
            if ((tail_rp == 1 && k == 0) || (tail_rp == 2 && (k == 0 || k == 3))) {
                if (r + 1 > llr.size()) return false;
                l2 = llr[r]; ++r; has2 = true;
            }
        }
        for (int st = 0; st < states; ++st) {
            if (metric[st] <= neg_inf * 0.5f) continue;
            const int max_a = i >= dataA + dataB ? 0 : 1;
            for (int a = 0; a <= max_a; ++a) {
                auto bit = [&](int b) { return (st >> b) & 1; };
                const int b0 = a ^ bit(1) ^ bit(2) ^ bit(4) ^ bit(5);
                const int b1 = a ^ bit(0) ^ bit(1) ^ bit(2) ^ bit(5);
                const int b2 = a ^ bit(0) ^ bit(3) ^ bit(5);
                float score = metric[st];
                if (has0) score += b0 == 0 ? l0 : -l0;
                if (has1) score += b1 == 0 ? l1 : -l1;
                if (has2) score += b2 == 0 ? l2 : -l2;
                const int ns = ((st << 1) & 0x3F) | a;
                if (score > next_metric[ns]) {
                    next_metric[ns] = score;
                    prev[static_cast<size_t>(i * states + ns)] = st;
                    dec[static_cast<size_t>(i * states + ns)] = static_cast<uint8_t>(a);
                }
            }
        }
        for (int st = 0; st < states; ++st) metric[st] = next_metric[st];
    }
    if (r != llr.size()) return false;
    int state = 0;
    std::vector<uint8_t> decoded(static_cast<size_t>(steps), 0);
    for (int i = steps - 1; i >= 0; --i) {
        decoded[static_cast<size_t>(i)] = dec[static_cast<size_t>(i * states + state)];
        state = prev[static_cast<size_t>(i * states + state)];
    }
    for (int i = 0; i < dataA + dataB; ++i) out_bits[i] = decoded[static_cast<size_t>(i)];
    return true;
}

bool drmDecodeMsc16QamUep(const std::vector<std::complex<float>>& cells, int protA,
                          int protB, int part_a_bytes, std::vector<uint8_t>* out_bits)
{
    if (cells.size() != 2337 || protA < 0 || protA > 1 || protB < 0 || protB > 1 ||
        part_a_bytes <= 0) return false;
    const int lcm = protA == 0 ? 3 : 4;
    const long sum_num = protA == 0 ? 3L : 5L; // sum(R) over den 3 or 4
    const long den = protA == 0 ? 3L : 4L;
    const long step_den = sum_num * lcm;
    const long k = (4L * part_a_bytes * den + step_den - 1) / step_den;
    const long n1l = k * lcm;
    if (n1l < 1 || n1l >= 2337) return false;
    const int N1 = static_cast<int>(n1l);
    const int N2 = 2337 - N1;
    const int numA[2] = {protA == 0 ? 1 : 1, protA == 0 ? 2 : 3};
    const int denA[2] = {protA == 0 ? 3 : 2, protA == 0 ? 3 : 4};
    const int numB[2] = {protB == 0 ? 1 : 1, protB == 0 ? 2 : 3};
    const int denB[2] = {protB == 0 ? 3 : 2, protB == 0 ? 3 : 4};
    const int rateA[2] = {protA == 0 ? 0 : 1, protA == 0 ? 2 : 3};
    const int rateB[2] = {protB == 0 ? 0 : 1, protB == 0 ? 2 : 3};
    std::vector<float> inter0(4674, 0.0f), inter1(4674, 0.0f);
    const double a = 1.0 / std::sqrt(10.0);
    const double re_levels[4] = {-3*a, -1*a, 1*a, 3*a};
    const int re_i0[4] = {1,0,1,0}, re_i1[4] = {1,1,0,0};
    const double im_levels[4] = {3*a, 1*a, -1*a, -3*a};
    const int im_q0[4] = {0,1,0,1}, im_q1[4] = {0,0,1,1};
    for (int m = 0; m < 2337; ++m) {
        const double r = cells[static_cast<size_t>(m)].real();
        const double im = cells[static_cast<size_t>(m)].imag();
        double rm[4], mm[4];
        for (int j = 0; j < 4; ++j) {
            rm[j] = -(r - re_levels[j]) * (r - re_levels[j]);
            mm[j] = -(im - im_levels[j]) * (im - im_levels[j]);
        }
        double i0, i1, q0, q1;
        {
            double a0=-1e30,a1=-1e30,c0=-1e30,c1=-1e30;
            for(int j=0;j<4;++j){if(re_i0[j]==0)a0=std::max(a0,rm[j]);else a1=std::max(a1,rm[j]);
                if(re_i1[j]==0)c0=std::max(c0,rm[j]);else c1=std::max(c1,rm[j]);}
            i0=a0-a1; i1=c0-c1;
        }
        {
            double a0=-1e30,a1=-1e30,c0=-1e30,c1=-1e30;
            for(int j=0;j<4;++j){if(im_q0[j]==0)a0=std::max(a0,mm[j]);else a1=std::max(a1,mm[j]);
                if(im_q1[j]==0)c0=std::max(c0,mm[j]);else c1=std::max(c1,mm[j]);}
            q0=a0-a1; q1=c0-c1;
        }
        inter0[static_cast<size_t>(m*2)] = static_cast<float>(i0);
        inter0[static_cast<size_t>(m*2+1)] = static_cast<float>(q0);
        inter1[static_cast<size_t>(m*2)] = static_cast<float>(i1);
        inter1[static_cast<size_t>(m*2+1)] = static_cast<float>(q1);
    }
    std::vector<uint8_t> lv[2];
    int dataTotal[2] = {0, 0};
    int dataAall[2] = {0, 0};
    int dataBall[2] = {0, 0};
    const int body = 2 * N2 - 12;
    for (int p = 0; p < 2; ++p) {
        const int xinA = 2 * N1;
        const int xinB = 2 * N2;
        const int t = p == 0 ? 13 : 21;
        const std::vector<int> pA = drmBitInterleaver(xinA, t);
        const std::vector<int> pB = drmBitInterleaver(xinB, t);
        const std::vector<float>& src = p == 0 ? inter0 : inter1;
        std::vector<float> v(4674, 0.0f);
        for (int i = 0; i < xinA; ++i)
            v[static_cast<size_t>(pA[static_cast<size_t>(i)])] = src[static_cast<size_t>(i)];
        for (int i = 0; i < xinB; ++i)
            v[static_cast<size_t>(xinA + pB[static_cast<size_t>(i)])] =
                src[static_cast<size_t>(xinA + i)];
        const int dataA = (2 * N1 * numA[p]) / denA[p];
        const int dataB = numB[p] * (body / denB[p]);
        const int rem = body - denB[p] * (body / denB[p]);
        if (rem > 2) return false;
        dataTotal[p] = dataA + dataB;
        dataAall[p] = dataA;
        dataBall[p] = dataB;
        lv[p].assign(static_cast<size_t>(dataTotal[p]), 0);
        if (!drmViterbiTwoPart(v, dataA, rateA[p], dataB, rateB[p], rem, lv[p].data()))
            return false;
    }
    const int total = dataTotal[0] + dataTotal[1];
    uint16_t prbs = 0x1FF;
    out_bits->assign(static_cast<size_t>(total), 0);
    size_t pos = 0;
    auto emit = [&](const std::vector<uint8_t>& src, int offset, int count) {
        for (int i = 0; i < count; ++i) {
            (*out_bits)[pos++] =
                static_cast<uint8_t>(src[static_cast<size_t>(offset + i)] ^ drmNextPrbsBit(prbs));
        }
    };
    emit(lv[0], 0, dataAall[0]);
    emit(lv[1], 0, dataAall[1]);
    emit(lv[0], dataAall[0], dataBall[0]);
    emit(lv[1], dataAall[1], dataBall[1]);
    return true;
}

} // namespace

DrmDecoder::DrmDecoder()
    : Decoder(DecoderMode::DRM)
{
    reset();
}

void DrmDecoder::reset()
{
    running_ = false;
    detected_mode_ = DrmSourceMode::Auto;
    detected_locked_ = false;
    detect_frames_ = 0;
    detect_total_ = 0.0;
    detect_diff_ = 0.0;
    dc_i_ = 0.0;
    dc_q_ = 0.0;
    nco_phase_ = 0.0;
    lp_alpha_ = 1.0 - std::exp(-2.0 * kPi * 5200.0 / sample_rate_);
    lp_i1_ = lp_i2_ = lp_q1_ = lp_q2_ = 0.0;
    analysis_.assign(fftSize(), std::complex<float>(0.0f, 0.0f));
    analysis_pos_ = 0;
    work_.assign(fftSize(), std::complex<float>(0.0f, 0.0f));
    window_.resize(fftSize());
    for (size_t i = 0; i < fftSize(); ++i) {
        window_[i] = static_cast<float>(
            0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) /
                                  static_cast<double>(fftSize() - 1))));
    }
    iq_samples_ = 0;
    inband_db_ = -120.0;
    noise_db_ = -120.0;
    snr_db_ = 0.0;
    peak_offset_hz_ = 0.0;
    has_analysis_ = false;
    initOfdm();
}

void DrmDecoder::initOfdm()
{
    // 63-tap Hann-windowed sinc low-pass for 48 kHz -> 12 kHz decimation.
    constexpr int taps = 63;
    constexpr double cutoff_hz = 4800.0;
    const double fs = sample_rate_ > 0.0 ? sample_rate_ : 48000.0;
    ofdm_fir_.assign(taps, 0.0f);
    const double fc = std::min(cutoff_hz, 0.45 * fs);
    const double mid = 0.5 * (taps - 1);
    double sum = 0.0;
    for (int i = 0; i < taps; ++i) {
        const double x = static_cast<double>(i) - mid;
        const double arg = 2.0 * fc / fs * x;
        const double sinc = std::fabs(arg) < 1e-9 ? 1.0 : std::sin(kPi * arg) / (kPi * arg);
        const double hann = 0.5 * (1.0 - std::cos(2.0 * kPi * static_cast<double>(i) /
                                                static_cast<double>(taps - 1)));
        ofdm_fir_[static_cast<size_t>(i)] = static_cast<float>(2.0 * fc / fs * sinc * hann);
        sum += ofdm_fir_[static_cast<size_t>(i)];
    }
    if (std::fabs(sum) > 1e-12) {
        for (float& tap : ofdm_fir_) {
            tap = static_cast<float>(tap / sum);
        }
    }
    ofdm_fir_history_.assign(static_cast<size_t>(taps), std::complex<float>(0.0f, 0.0f));
    ofdm_decim_factor_ = std::max(1, static_cast<int>(std::lround(fs / 12000.0)));
    ofdm_decim_phase_ = 0;
    ofdm_ring_.assign(ofdmModeBSymbolSamples(), std::complex<float>(0.0f, 0.0f));
    ofdm_ring_pos_ = 0;
    ofdm_ring_fill_ = 0;
    ofdm_locked_ = false;
    ofdm_symbol_countdown_ = 0;
    ofdm_symbols_ = 0;
    ofdm_snr_db_ = 0.0;
    ofdm_carriers_ = 0;
    ofdm_fft_.assign(ofdmModeBFftSize(), std::complex<float>(0.0f, 0.0f));
    ofdm_candidate_.assign(ofdmModeBFftSize(), std::complex<float>(0.0f, 0.0f));
    ofdm_prev_metric_ = 0.0;
    ofdm_best_metric_ = 0.0;
    ofdm_prev_valid_ = false;
    ofdm_candidate_valid_ = false;
    frame_synced_ = false;
    frame_symbol_ = 0;
    fac_cells_.clear();
    sdc_cells_.clear();
    frame_msc_cells_.clear();
    superframe_msc_cells_.clear();
    frame_identity_ = -1;
    fac_info_ = DrmFacInfo {};
    sdc_info_ = DrmSdcInfo {};
    msc_info_ = DrmMscInfo {};
}

std::complex<float> DrmDecoder::ofdmAtAge(size_t age) const
{
    const size_t n = ofdm_ring_.size();
    const size_t index = (ofdm_ring_pos_ + n - 1 - (age % n)) % n;
    return ofdm_ring_[index];
}

void DrmDecoder::feedOfdmSample(float i, float q)
{
    const size_t taps = ofdm_fir_.size();
    std::complex<float> sample(i, q);
    if (taps > 1) {
        std::memmove(&ofdm_fir_history_[1], &ofdm_fir_history_[0],
                     (taps - 1) * sizeof(std::complex<float>));
    }
    ofdm_fir_history_[0] = sample;
    ++ofdm_decim_phase_;
    if (ofdm_decim_phase_ < ofdm_decim_factor_) {
        return;
    }
    ofdm_decim_phase_ = 0;
    std::complex<float> out(0.0f, 0.0f);
    for (size_t k = 0; k < taps; ++k) {
        out += ofdm_fir_history_[k] * ofdm_fir_[k];
    }
    // Feed 12 kHz complex baseband into the Mode B symbol ring.
    ofdm_ring_[ofdm_ring_pos_] = out;
    ofdm_ring_pos_ = (ofdm_ring_pos_ + 1) % ofdm_ring_.size();
    if (ofdm_ring_fill_ < ofdm_ring_.size()) {
        ++ofdm_ring_fill_;
        return;
    }
    if (ofdm_locked_) {
        --ofdm_symbol_countdown_;
        if (ofdm_symbol_countdown_ <= 0) {
            processOfdmSymbol();
            ofdm_symbol_countdown_ = static_cast<int>(ofdmModeBSymbolSamples());
        }
        return;
    }
    correlateOfdmSymbol();
}

void DrmDecoder::correlateOfdmSymbol()
{
    constexpr size_t tu = ofdmModeBFftSize();
    constexpr size_t tg = ofdmModeBGuardSamples();
    constexpr size_t ts = ofdmModeBSymbolSamples();
    double corr_re = 0.0;
    double corr_im = 0.0;
    double e1 = 0.0;
    double e2 = 0.0;
    for (size_t k = 0; k < tg; ++k) {
        const std::complex<float> g = ofdmAtAge(ts - 1 - k);
        const std::complex<float> b = ofdmAtAge(tg - 1 - k);
        corr_re += static_cast<double>(g.real()) * b.real() +
                   static_cast<double>(g.imag()) * b.imag();
        corr_im += static_cast<double>(g.imag()) * b.real() -
                   static_cast<double>(g.real()) * b.imag();
        e1 += static_cast<double>(g.real()) * g.real() +
              static_cast<double>(g.imag()) * g.imag();
        e2 += static_cast<double>(b.real()) * b.real() +
              static_cast<double>(b.imag()) * b.imag();
    }
    const double eps = 1e-12;
    const double metric = std::sqrt(corr_re * corr_re + corr_im * corr_im) /
                          std::sqrt(e1 * e2 + eps);
    if (metric > ofdm_best_metric_) {
        ofdm_best_metric_ = metric;
        for (size_t i = 0; i < tu; ++i) {
            ofdm_candidate_[i] = ofdmAtAge(tu - 1 - i);
        }
        ofdm_candidate_valid_ = true;
    }
    constexpr double threshold = 0.45;
    const bool peak = ofdm_prev_valid_ && ofdm_prev_metric_ > threshold &&
                      ofdm_prev_metric_ >= metric && ofdm_best_metric_ > threshold;
    if (peak) {
        if (ofdm_candidate_valid_) {
            ofdm_locked_ = true;
            ofdm_fft_ = ofdm_candidate_;
            processOfdmSymbol(true);
            ofdm_symbol_countdown_ = static_cast<int>(ts) - 1;
        }
        ofdm_best_metric_ = 0.0;
        ofdm_candidate_valid_ = false;
    }
    ofdm_prev_metric_ = metric;
    ofdm_prev_valid_ = true;
}

void DrmDecoder::processOfdmSymbol(bool use_preloaded)
{
    constexpr size_t tu = ofdmModeBFftSize();
    if (!use_preloaded) {
        for (size_t i = 0; i < tu; ++i) {
            ofdm_fft_[i] = ofdmAtAge(tu - 1 - i);
        }
    }
    dsp::fft(ofdm_fft_, false);
    double peak_power = 0.0;
    for (size_t k = 0; k < tu; ++k) {
        peak_power = std::max(peak_power, static_cast<double>(std::norm(ofdm_fft_[k])));
    }
    double active_sum = 0.0;
    size_t active_count = 0;
    size_t carrier_count = 0;
    for (int k = -96; k <= 96; ++k) {
        if (std::abs(k) < 3) {
            continue;
        }
        const size_t bin = static_cast<size_t>((k + static_cast<int>(tu)) % static_cast<int>(tu));
        const double power = static_cast<double>(std::norm(ofdm_fft_[bin]));
        active_sum += power;
        ++active_count;
        if (power > peak_power * 0.08) {
            ++carrier_count;
        }
    }
    double noise_sum = 0.0;
    size_t noise_count = 0;
    for (int k = 110; k <= 127; ++k) {
        for (int sign = -1; sign <= 1; sign += 2) {
            const size_t bin = static_cast<size_t>((sign * k + static_cast<int>(tu)) %
                                                   static_cast<int>(tu));
            noise_sum += static_cast<double>(std::norm(ofdm_fft_[bin]));
            ++noise_count;
        }
    }
    const double eps = 1e-20;
    const double active_mean = active_count > 0 ? active_sum / active_count : 0.0;
    const double noise_mean = noise_count > 0 ? noise_sum / noise_count : eps;
    ofdm_snr_db_ = std::min(99.0, 10.0 * std::log10(std::max(active_mean, eps) /
                                                      std::max(noise_mean, eps)));
    ofdm_carriers_ = carrier_count;
    ++ofdm_symbols_;
    handleOfdmSymbol();
}

void DrmDecoder::handleOfdmSymbol()
{
    constexpr size_t tu = ofdmModeBFftSize();
    auto binOf = [](int k) {
        return static_cast<size_t>((k + static_cast<int>(tu)) % static_cast<int>(tu));
    };
    static const int time_k[] = {14, 16, 18, 20, 24, 26, 32, 36, 42, 44,
                                 48, 49, 50, 54, 56, 62, 64, 66, 68};
    static const int time_phase[] = {304, 331, 108, 620, 192, 704, 44, 432, 588, 844,
                                     651, 651, 651, 460, 460, 944, 555, 940, 428};
    std::complex<double> corr(0.0, 0.0);
    double power = 0.0;
    double pilot_power = 0.0;
    for (size_t i = 0; i < sizeof(time_k) / sizeof(time_k[0]); ++i) {
        const std::complex<double> expected = drmFromPhase(std::sqrt(2.0), time_phase[i]);
        const std::complex<double> received(
            ofdm_fft_[binOf(time_k[i])].real(), ofdm_fft_[binOf(time_k[i])].imag());
        corr += received * std::conj(expected);
        power += std::norm(received);
        pilot_power += std::norm(expected);
    }
    const double eps = 1e-20;
    const double time_metric = std::sqrt(std::norm(corr) / (power * pilot_power + eps));
    if (!frame_synced_) {
        if (time_metric < 0.35) {
            return;
        }
        frame_synced_ = true;
        frame_symbol_ = 0;
    } else if (frame_symbol_ == 0 && time_metric < 0.12) {
        frame_synced_ = false;
        fac_cells_.clear();
        return;
    }
    const int s = frame_symbol_;
    if (s == 0) {
        fac_cells_.clear();
        sdc_cells_.clear();
        frame_msc_cells_.clear();
    }
    if (s == 0 || s == 1) {
        std::vector<int> carriers;
        carriers.reserve(170);
        for (int k = -103; k <= 103; ++k) {
            std::complex<double> dummy;
            if (k == 0 || drmModeBPilot(s, k, &dummy)) {
                continue;
            }
            carriers.push_back(k);
        }
        extractEqualizedCells(s, carriers.data(), carriers.size(), &sdc_cells_);
    }
    if (s >= 2) {
        const int* fac_carriers = nullptr;
        size_t fac_count = 0;
        if (s <= 13) {
            fac_count = drmModeBFacCarriers(s, &fac_carriers);
        }
        std::vector<int> msc_carriers;
        msc_carriers.reserve(170);
        for (int k = -103; k <= 103; ++k) {
            std::complex<double> dummy;
            if (k == 0 || drmModeBPilot(s, k, &dummy)) {
                continue;
            }
            bool is_fac = false;
            for (size_t i = 0; i < fac_count; ++i) {
                if (fac_carriers[i] == k) {
                    is_fac = true;
                    break;
                }
            }
            if (is_fac) {
                continue;
            }
            msc_carriers.push_back(k);
        }
        extractEqualizedCells(s, msc_carriers.data(), msc_carriers.size(), &frame_msc_cells_);
        if (s <= 13) {
            extractEqualizedCells(s, fac_carriers, fac_count, &fac_cells_);
        }
    }
    if (s == 13) {
        decodeFacFrame();
        if (frame_identity_ >= 0 && (frame_identity_ == 0 || frame_identity_ == 3) &&
            fac_info_.spectrum_occupancy == 3) {
            decodeSdcFrame();
        }
    }
    if (s == 14) {
        finishMscFrame();
    }
    frame_symbol_ = (s + 1) % 15;
}

void DrmDecoder::extractEqualizedCells(int symbol, const int* carriers, size_t count,
                                       std::vector<std::complex<float>>* out)
{
    constexpr size_t tu = ofdmModeBFftSize();
    auto binOf = [](int k) {
        return static_cast<size_t>((k + static_cast<int>(tu)) % static_cast<int>(tu));
    };
    std::vector<std::pair<int, std::complex<double>>> pilots;
    pilots.reserve(64);
    for (int k = -103; k <= 103; ++k) {
        std::complex<double> pilot;
        if (!drmModeBPilot(symbol, k, &pilot)) {
            continue;
        }
        const std::complex<double> y(ofdm_fft_[binOf(k)].real(),
                                     ofdm_fft_[binOf(k)].imag());
        pilots.emplace_back(k, y / pilot);
    }
    for (size_t i = 0; i < count; ++i) {
        const int k = carriers[i];
        std::complex<double> h_est(1.0, 0.0);
        if (!pilots.empty()) {
            const auto upper = std::lower_bound(
                pilots.begin(), pilots.end(), k,
                [](const std::pair<int, std::complex<double>>& p, int value) {
                    return p.first < value;
                });
            if (upper == pilots.begin()) {
                h_est = upper->second;
            } else if (upper == pilots.end()) {
                h_est = pilots.back().second;
            } else if (upper->first == k) {
                h_est = upper->second;
            } else {
                const auto lower = upper - 1;
                const double t = static_cast<double>(k - lower->first) /
                                 static_cast<double>(upper->first - lower->first);
                h_est = lower->second * (1.0 - t) + upper->second * t;
            }
        }
        const std::complex<double> z =
            std::complex<double>(ofdm_fft_[binOf(k)].real(), ofdm_fft_[binOf(k)].imag()) / h_est;
        out->emplace_back(static_cast<float>(z.real()), static_cast<float>(z.imag()));
    }
}

void DrmDecoder::decodeFacFrame()
{
    frame_identity_ = -1;
    if (fac_cells_.size() != 65) {
        ++fac_info_.crc_errors;
        return;
    }
    // Demap 4-QAM: i0=1 on negative Re, q0=1 on negative Im (figure 30).
    std::vector<float> llr(130, 0.0f);
    for (size_t i = 0; i < 65; ++i) {
        llr[i * 2] = fac_cells_[i].real();
        llr[i * 2 + 1] = fac_cells_[i].imag();
    }
    const std::vector<int> perm = drmBitInterleaver(130);
    std::vector<float> v(130, 0.0f);
    for (size_t i = 0; i < 130; ++i) {
        v[static_cast<size_t>(perm[i])] = llr[i];
    }
    uint8_t decoded[72] = {};
    if (!drmViterbiFac(v, decoded)) {
        ++fac_info_.crc_errors;
        return;
    }
    uint16_t prbs = 0x1FF;
    uint8_t data[72] = {};
    for (size_t i = 0; i < 72; ++i) {
        const uint8_t p = drmNextPrbsBit(prbs);
        data[i] = static_cast<uint8_t>(decoded[i] ^ p);
    }
    uint8_t crc_bits[8] = {};
    for (int i = 0; i < 8; ++i) {
        crc_bits[i] = data[64 + i];
    }
    uint8_t received_crc = 0;
    for (int i = 0; i < 8; ++i) {
        received_crc = static_cast<uint8_t>((received_crc << 1) | (crc_bits[i] ? 1u : 0u));
    }
    const uint8_t expected_crc = drmCrc8(data, 64);
    if (received_crc != expected_crc) {
        ++fac_info_.crc_errors;
        return;
    }
    size_t pos = 0;
    auto next_bits = [&](int count) -> uint32_t {
        uint32_t value = 0;
        for (int i = 0; i < count && pos < 72; ++i) {
            value = (value << 1) | (data[pos] ? 1u : 0u);
            ++pos;
        }
        return value;
    };
    DrmFacInfo info;
    info.valid = true;
    info.base_layer = next_bits(1) == 0;
    info.identity = static_cast<int>(next_bits(2));
    info.rm = next_bits(1) != 0;
    info.spectrum_occupancy = static_cast<int>(next_bits(3));
    info.short_interleaving = next_bits(1) != 0;
    info.msc_mode = static_cast<int>(next_bits(2));
    info.sdc_mode = static_cast<int>(next_bits(1));
    info.num_services_code = static_cast<int>(next_bits(4));
    info.reconfig_index = static_cast<int>(next_bits(3));
    info.toggle = next_bits(1) != 0;
    (void)next_bits(1); // rfu
    info.service_id = next_bits(24);
    info.short_id = static_cast<int>(next_bits(2));
    info.audio_ca = next_bits(1) != 0;
    info.language = static_cast<int>(next_bits(4));
    info.audio_data = next_bits(1) != 0;
    info.service_descriptor = static_cast<int>(next_bits(5));
    info.data_ca = next_bits(1) != 0;
    (void)next_bits(6); // rfa
    info.frames_decoded = fac_info_.frames_decoded + 1;
    info.crc_errors = fac_info_.crc_errors;
    fac_info_ = info;
    frame_identity_ = info.identity;
}

void DrmDecoder::decodeSdcFrame()
{
    if (sdc_cells_.size() != 322) {
        ++sdc_info_.crc_errors;
        return;
    }
    DrmSdcInfo info;
    const bool sdc16 = fac_info_.sdc_mode == 0;
    if (!sdc16) {
        std::vector<float> llr(644, 0.0f);
        for (size_t i = 0; i < 322; ++i) {
            llr[i * 2] = sdc_cells_[i].real();
            llr[i * 2 + 1] = sdc_cells_[i].imag();
        }
        const std::vector<int> perm = drmBitInterleaver(644);
        std::vector<float> v(644, 0.0f);
        for (size_t i = 0; i < 644; ++i) {
            v[static_cast<size_t>(perm[i])] = llr[i];
        }
        uint8_t decoded[316] = {};
        if (!drmViterbiRateHalf(v, 316, decoded)) {
            ++sdc_info_.crc_errors;
            return;
        }
        uint16_t prbs = 0x1FF;
        uint8_t bits[316] = {};
        for (size_t i = 0; i < 316; ++i) {
            const uint8_t p = drmNextPrbsBit(prbs);
            bits[i] = static_cast<uint8_t>(decoded[i] ^ p);
        }
        int afs_index = 0;
        for (int i = 0; i < 4; ++i) {
            afs_index = (afs_index << 1) | (bits[i] ? 1 : 0);
        }
        uint16_t received_crc = 0;
        for (int i = 0; i < 16; ++i) {
            received_crc = static_cast<uint16_t>((received_crc << 1) | (bits[300 + i] ? 1u : 0u));
        }
        std::vector<uint8_t> crc_input;
        crc_input.reserve(304);
        for (int i = 0; i < 4; ++i) crc_input.push_back(0);
        for (int i = 0; i < 300; ++i) crc_input.push_back(bits[i]);
        const uint16_t expected_crc = drmCrc16(crc_input.data(), crc_input.size());
        if (received_crc != expected_crc) {
            ++sdc_info_.crc_errors;
            return;
        }
        info.valid = true;
        info.afs_index = afs_index;
        info.data.resize(37);
        for (size_t i = 0; i < 37; ++i) {
            uint8_t byte = 0;
            for (int b = 0; b < 8; ++b) {
                byte = static_cast<uint8_t>((byte << 1) |
                    (bits[4 + i * 8 + static_cast<size_t>(b)] ? 1u : 0u));
            }
            info.data[i] = byte;
        }
        const uint8_t* data_bits = bits + 4;
        drmParseSdcEntities(data_bits, 37 * 8, info.entities, info.labels);
    } else {
        // 16-QAM SDC mode 0: two levels (level 0 rate 1/3, level 1 rate 2/3).
        std::vector<float> inter0(644, 0.0f);
        std::vector<float> inter1(644, 0.0f);
        const double a = 1.0 / std::sqrt(10.0);
        const double re_levels[4] = {-3.0 * a, -1.0 * a, 1.0 * a, 3.0 * a};
        const int re_i0[4] = {1, 0, 1, 0};
        const int re_i1[4] = {1, 1, 0, 0};
        const double im_levels[4] = {3.0 * a, 1.0 * a, -1.0 * a, -3.0 * a};
        const int im_q0[4] = {0, 1, 0, 1};
        const int im_q1[4] = {0, 0, 1, 1};
        for (size_t m = 0; m < 322; ++m) {
            const double r = sdc_cells_[m].real();
            const double im = sdc_cells_[m].imag();
            double re_metric[4];
            double im_metric[4];
            for (int j = 0; j < 4; ++j) {
                const double dr = r - re_levels[j];
                const double di = im - im_levels[j];
                re_metric[j] = -dr * dr;
                im_metric[j] = -di * di;
            }
            double i0_0 = -1e30;
            double i0_1 = -1e30;
            double i1_0 = -1e30;
            double i1_1 = -1e30;
            for (int j = 0; j < 4; ++j) {
                if (re_i0[j] == 0) i0_0 = std::max(i0_0, re_metric[j]);
                else i0_1 = std::max(i0_1, re_metric[j]);
                if (re_i1[j] == 0) i1_0 = std::max(i1_0, re_metric[j]);
                else i1_1 = std::max(i1_1, re_metric[j]);
            }
            double q0_0 = -1e30;
            double q0_1 = -1e30;
            double q1_0 = -1e30;
            double q1_1 = -1e30;
            for (int j = 0; j < 4; ++j) {
                if (im_q0[j] == 0) q0_0 = std::max(q0_0, im_metric[j]);
                else q0_1 = std::max(q0_1, im_metric[j]);
                if (im_q1[j] == 0) q1_0 = std::max(q1_0, im_metric[j]);
                else q1_1 = std::max(q1_1, im_metric[j]);
            }
            inter0[m * 2] = static_cast<float>(i0_0 - i0_1);
            inter0[m * 2 + 1] = static_cast<float>(q0_0 - q0_1);
            inter1[m * 2] = static_cast<float>(i1_0 - i1_1);
            inter1[m * 2 + 1] = static_cast<float>(q1_0 - q1_1);
        }
        const std::vector<int> perm0 = drmBitInterleaver(644, 13);
        const std::vector<int> perm1 = drmBitInterleaver(644, 21);
        std::vector<float> v0(644, 0.0f);
        std::vector<float> v1(644, 0.0f);
        for (size_t i = 0; i < 644; ++i) {
            v0[static_cast<size_t>(perm0[i])] = inter0[i];
            v1[static_cast<size_t>(perm1[i])] = inter1[i];
        }
        uint8_t l0[210] = {};
        uint8_t l1[420] = {};
        if (!drmViterbiTwoLevel(v0, 210, 0, 2, l0) ||
            !drmViterbiTwoLevel(v1, 420, 2, 2, l1)) {
            ++sdc_info_.crc_errors;
            return;
        }
        uint8_t scrambled[630] = {};
        for (int i = 0; i < 210; ++i) scrambled[i] = l0[i];
        for (int i = 0; i < 420; ++i) scrambled[210 + i] = l1[i];
        uint16_t prbs = 0x1FF;
        uint8_t bits[630] = {};
        for (size_t i = 0; i < 630; ++i) {
            const uint8_t p = drmNextPrbsBit(prbs);
            bits[i] = static_cast<uint8_t>(scrambled[i] ^ p);
        }
        int afs_index = 0;
        for (int i = 0; i < 4; ++i) {
            afs_index = (afs_index << 1) | (bits[i] ? 1 : 0);
        }
        uint16_t received_crc = 0;
        for (int i = 0; i < 16; ++i) {
            received_crc = static_cast<uint16_t>((received_crc << 1) |
                (bits[612 + i] ? 1u : 0u));
        }
        std::vector<uint8_t> crc_input;
        crc_input.reserve(616);
        for (int i = 0; i < 4; ++i) crc_input.push_back(0);
        for (int i = 0; i < 612; ++i) crc_input.push_back(bits[i]);
        const uint16_t expected_crc = drmCrc16(crc_input.data(), crc_input.size());
        if (received_crc != expected_crc) {
            ++sdc_info_.crc_errors;
            return;
        }
        info.valid = true;
        info.afs_index = afs_index;
        info.data.resize(76);
        for (size_t i = 0; i < 76; ++i) {
            uint8_t byte = 0;
            for (int b = 0; b < 8; ++b) {
                byte = static_cast<uint8_t>((byte << 1) |
                    (bits[4 + i * 8 + static_cast<size_t>(b)] ? 1u : 0u));
            }
            info.data[i] = byte;
        }
        const uint8_t* data_bits = bits + 4;
        drmParseSdcEntities(data_bits, 76 * 8, info.entities, info.labels);
    }
    for (const auto& entity : info.entities) {
        if (entity.type == 0 && entity.body_bits.size() >= 4) {
            info.has_multiplex_description = true;
            info.protection_a = (entity.body_bits[0] ? 2 : 0) | (entity.body_bits[1] ? 1 : 0);
            info.protection_b = (entity.body_bits[2] ? 2 : 0) | (entity.body_bits[3] ? 1 : 0);
            const size_t stream_bits = entity.body_bits.size() > 4 ? entity.body_bits.size() - 4 : 0;
            const size_t streams = stream_bits / 24;
            auto read12 = [&](size_t offset) {
                int value = 0;
                for (size_t b = 0; b < 12; ++b) {
                    value = (value << 1) | (entity.body_bits[offset + b] ? 1 : 0);
                }
                return value;
            };
            for (size_t st = 0; st < streams; ++st) {
                info.part_a_bytes += read12(4 + st * 24);
                info.part_b_bytes += read12(4 + st * 24 + 12);
            }
            break;
        }
    }
    info.blocks_decoded = sdc_info_.blocks_decoded + 1;
    info.crc_errors = sdc_info_.crc_errors;
    sdc_info_ = info;
}

void DrmDecoder::finishMscFrame()
{
    if (frame_identity_ < 0) {
        return;
    }
    if (frame_identity_ == 0 || frame_identity_ == 3) {
        superframe_msc_cells_.clear();
        superframe_msc_cells_.insert(superframe_msc_cells_.end(),
                                     frame_msc_cells_.begin(), frame_msc_cells_.end());
        return;
    }
    // Intermediate/last frames carry MSC data in all symbols, including
    // symbols 0/1 whose equalized cells were stored in sdc_cells_.
    superframe_msc_cells_.insert(superframe_msc_cells_.end(),
                                 sdc_cells_.begin(), sdc_cells_.end());
    superframe_msc_cells_.insert(superframe_msc_cells_.end(),
                                 frame_msc_cells_.begin(), frame_msc_cells_.end());
    if (frame_identity_ != 2) {
        return;
    }
    constexpr size_t useful_cells = 7011; // 3 * 2337 for Mode B 10 kHz.
    constexpr size_t cells_per_frame = 2337;
    if (superframe_msc_cells_.size() >= useful_cells) {
        const std::vector<int> perm = drmCellInterleaver(static_cast<int>(cells_per_frame));
        DrmMscInfo info;
        info.valid = true;
        info.cells_per_frame = cells_per_frame;
        info.superframes_decoded = msc_info_.superframes_decoded + 1;
        info.frames.resize(3);
        info.logical_frames_decoded = msc_info_.logical_frames_decoded;
        const bool base16 = fac_info_.msc_mode == 3 && sdc_info_.valid &&
            sdc_info_.has_multiplex_description && sdc_info_.protection_a >= 0 &&
            sdc_info_.protection_a <= 1 && sdc_info_.protection_b >= 0 &&
            sdc_info_.protection_b <= 1;
        const bool decode_16qam_eep = base16 && sdc_info_.protection_a == 0 &&
            sdc_info_.part_a_bytes == 0;
        const bool decode_16qam_uep = base16 && sdc_info_.part_a_bytes > 0;
        info.protection_level = decode_16qam_eep ? sdc_info_.protection_b : -1;
        info.protection_a = decode_16qam_uep ? sdc_info_.protection_a : -1;
        info.uep = decode_16qam_uep;
        for (size_t f = 0; f < 3; ++f) {
            info.frames[f].assign(cells_per_frame, std::complex<float>(0.0f, 0.0f));
            const size_t base = f * cells_per_frame;
            for (size_t i = 0; i < cells_per_frame; ++i) {
                info.frames[f][static_cast<size_t>(perm[i])] =
                    superframe_msc_cells_[base + i];
            }
            std::vector<uint8_t> bits;
            bool ok = false;
            if (decode_16qam_eep) {
                ok = drmDecodeMsc16QamEep(info.frames[f], info.protection_level, &bits);
            } else if (decode_16qam_uep) {
                ok = drmDecodeMsc16QamUep(info.frames[f], sdc_info_.protection_a,
                                           sdc_info_.protection_b, sdc_info_.part_a_bytes, &bits);
            }
            if (ok) {
                info.logical_bits.push_back(std::move(bits));
                ++info.logical_frames_decoded;
            }
        }
        msc_info_ = std::move(info);
    }
    superframe_msc_cells_.clear();
}

void DrmDecoder::setSourceMode(DrmSourceMode mode)
{
    if (source_mode_ == mode) {
        return;
    }
    source_mode_ = mode;
    reset();
}

void DrmDecoder::analyzeSpectrum()
{
    for (size_t i = 0; i < fftSize(); ++i) {
        work_[i] = analysis_[i] * window_[i];
    }
    dsp::fft(work_, false);
    const double bin_hz = sample_rate_ / static_cast<double>(fftSize());
    const double nyquist = 0.5 * sample_rate_;
    double inband_sum = 0.0;
    size_t inband_count = 0;
    double noise_sum = 0.0;
    size_t noise_count = 0;
    double peak_power = -1.0;
    double peak_freq = 0.0;
    for (size_t k = 0; k < fftSize(); ++k) {
        const double signed_bin = k <= fftSize() / 2
                                      ? static_cast<double>(k)
                                      : static_cast<double>(k) - static_cast<double>(fftSize());
        const double freq = signed_bin * bin_hz;
        const double power = static_cast<double>(std::norm(work_[k]));
        if (std::fabs(freq) <= 5000.0) {
            inband_sum += power;
            ++inband_count;
            if (power > peak_power) {
                peak_power = power;
                peak_freq = freq;
            }
        } else if (std::fabs(freq) >= 6000.0 && std::fabs(freq) <= std::min(12000.0, nyquist)) {
            noise_sum += power;
            ++noise_count;
        }
    }
    const double eps = 1e-20;
    const double inband_mean = inband_count > 0 ? inband_sum / inband_count : 0.0;
    const double noise_mean = noise_count > 0 ? noise_sum / noise_count : 0.0;
    inband_db_ = 10.0 * std::log10(std::max(inband_mean, eps));
    noise_db_ = noise_count > 0 ? 10.0 * std::log10(std::max(noise_mean, eps)) : -120.0;
    snr_db_ = inband_db_ - noise_db_;
    peak_offset_hz_ = peak_freq;
    has_analysis_ = true;
}

void DrmDecoder::processPair(double l, double r, uint32_t sample_rate)
{
    const DrmSourceMode effective =
        source_mode_ == DrmSourceMode::Auto
            ? (detected_locked_ ? detected_mode_ : DrmSourceMode::LowIf12)
            : source_mode_;
    double mixed_i = 0.0;
    double mixed_q = 0.0;
    if (effective == DrmSourceMode::IqStereo) {
        dc_i_ += (l - dc_i_) * 0.0005;
        dc_q_ += (r - dc_q_) * 0.0005;
        mixed_i = l - dc_i_;
        mixed_q = r - dc_q_;
    } else {
        // 12 kHz low-IF real signal: mix down to complex baseband.
        const double xr = 0.5 * (l + r);
        const double c = std::cos(nco_phase_);
        const double s = std::sin(nco_phase_);
        nco_phase_ += 2.0 * kPi * 12000.0 / static_cast<double>(sample_rate);
        if (nco_phase_ >= 2.0 * kPi) {
            nco_phase_ -= 2.0 * kPi;
        }
        mixed_i = xr * c;
        mixed_q = -xr * s;
    }
    const double a = lp_alpha_;
    lp_i1_ += (mixed_i - lp_i1_) * a;
    lp_i2_ += (lp_i1_ - lp_i2_) * a;
    lp_q1_ += (mixed_q - lp_q1_) * a;
    lp_q2_ += (lp_q1_ - lp_q2_) * a;
    feedOfdmSample(static_cast<float>(lp_i2_), static_cast<float>(lp_q2_));
    analysis_[analysis_pos_++] =
        std::complex<float>(static_cast<float>(lp_i2_), static_cast<float>(lp_q2_));
    ++iq_samples_;
    if (analysis_pos_ >= fftSize()) {
        analyzeSpectrum();
        analysis_pos_ = 0;
    }
}

void DrmDecoder::processStereo(const float* interleaved, size_t frames, uint32_t sample_rate)
{
    if (interleaved == nullptr || frames == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_)) {
        sample_rate_ = static_cast<double>(sample_rate);
        reset();
    }
    if (source_mode_ == DrmSourceMode::Auto && !detected_locked_) {
        for (size_t i = 0; i < frames; ++i) {
            const double l = interleaved[i * 2];
            const double r = interleaved[i * 2 + 1];
            detect_total_ += l * l + r * r;
            const double d = l - r;
            detect_diff_ += d * d;
        }
        detect_frames_ += frames;
        if (detect_frames_ >= 1024U) {
            const double ratio = detect_diff_ / std::max(detect_total_, 1e-12);
            detected_mode_ = ratio > 0.05 ? DrmSourceMode::IqStereo : DrmSourceMode::LowIf12;
            detected_locked_ = true;
        }
    }
    running_ = true;
    for (size_t i = 0; i < frames; ++i) {
        processPair(interleaved[i * 2], interleaved[i * 2 + 1], sample_rate);
    }
}

void DrmDecoder::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (mono == nullptr || count == 0) {
        return;
    }
    if (sample_rate != static_cast<uint32_t>(sample_rate_)) {
        sample_rate_ = static_cast<double>(sample_rate);
        reset();
    }
    if (source_mode_ == DrmSourceMode::Auto && !detected_locked_) {
        detected_mode_ = DrmSourceMode::LowIf12;
        detected_locked_ = true;
    }
    running_ = true;
    for (size_t i = 0; i < count; ++i) {
        processPair(mono[i], mono[i], sample_rate);
    }
}

DecoderStatus DrmDecoder::status() const
{
    DecoderStatus st;
    st.mode = DecoderMode::DRM;
    st.running = running_;
    const DrmSourceMode effective =
        source_mode_ == DrmSourceMode::Auto
            ? (detected_locked_ ? detected_mode_ : DrmSourceMode::LowIf12)
            : source_mode_;
    st.tone_hz = effective == DrmSourceMode::IqStereo ? 0.0 : 12000.0;
    st.snr_db = has_analysis_ ? snr_db_ : 0.0;
    if (!running_) {
        st.status = "idle";
        return st;
    }
    const char* source = effective == DrmSourceMode::IqStereo
                             ? "DRM30 IQ stereo (L=I,R=Q)"
                             : "DRM30 low-IF 12 kHz real";
    char buf[384];
    if (!has_analysis_) {
        std::snprintf(buf, sizeof(buf), "%s: collecting IQ/IF...", source);
    } else if (ofdm_locked_) {
        if (fac_info_.valid) {
            const char* layer = fac_info_.base_layer ? "base" : "enh";
            const char* svc = fac_info_.audio_data ? "data" : "audio";
            if (sdc_info_.valid && msc_info_.valid) {
                std::snprintf(buf, sizeof(buf),
                              "%s: 10 kHz OFDM detected, OFDM sync Mode B "
                              "(%llu symbols, FAC ok occ=%d %s svc=%s, SDC ok afs=%d ent=%zu, "
                              "MSC ok %zu cells)",
                              source, static_cast<unsigned long long>(ofdm_symbols_),
                              fac_info_.spectrum_occupancy, layer, svc, sdc_info_.afs_index,
                              sdc_info_.entities.size(), msc_info_.cells_per_frame);
            } else if (msc_info_.valid) {
                std::snprintf(buf, sizeof(buf),
                              "%s: 10 kHz OFDM detected, OFDM sync Mode B "
                              "(%llu symbols, FAC ok occ=%d %s svc=%s, MSC ok %zu cells)",
                              source, static_cast<unsigned long long>(ofdm_symbols_),
                              fac_info_.spectrum_occupancy, layer, svc,
                              msc_info_.cells_per_frame);
            } else if (sdc_info_.valid) {
                std::snprintf(buf, sizeof(buf),
                              "%s: 10 kHz OFDM detected, OFDM sync Mode B "
                              "(%llu symbols, FAC ok occ=%d %s svc=%s, SDC ok afs=%d ent=%zu)",
                              source, static_cast<unsigned long long>(ofdm_symbols_),
                              fac_info_.spectrum_occupancy, layer, svc, sdc_info_.afs_index,
                              sdc_info_.entities.size());
            } else {
                std::snprintf(buf, sizeof(buf),
                              "%s: 10 kHz OFDM detected, OFDM sync Mode B "
                              "(%llu symbols, FAC ok occ=%d %s svc=%s lang=%d)",
                              source, static_cast<unsigned long long>(ofdm_symbols_),
                              fac_info_.spectrum_occupancy, layer, svc, fac_info_.language);
            }
        } else {
            std::snprintf(buf, sizeof(buf),
                          "%s: 10 kHz OFDM detected, SNR~%.1f dB, OFDM sync Mode B "
                          "(%llu symbols, %zu carriers, FAC pending)",
                          source, ofdm_snr_db_, static_cast<unsigned long long>(ofdm_symbols_),
                          ofdm_carriers_);
        }
    } else if (snr_db_ >= 3.0) {
        std::snprintf(buf, sizeof(buf),
                      "%s: 10 kHz OFDM detected, SNR~%.1f dB (FAC/SDC/MSC pending)",
                      source, snr_db_);
    } else {
        std::snprintf(buf, sizeof(buf),
                      "%s: input active, in-band SNR~%.1f dB, waiting for 10 kHz OFDM",
                      source, snr_db_);
    }
    st.status = buf;
    return st;
}

// --- Engine ---

DecoderEngine::DecoderEngine()
{
    cw_ = std::make_unique<CwDecoder>();
    rtty_ = std::make_unique<RttyDecoder>();
    psk31_ = std::make_unique<Psk31Decoder>();
    navtex_ = std::make_unique<NavtexDecoder>();
    wspr_ = std::make_unique<WsprDecoder>();
    ft8_ = std::make_unique<Ft8Decoder>();
    aprs_ = std::make_unique<AprsDecoder>();
    sstv_ = std::make_unique<SstvDecoder>();
    wefax_ = std::make_unique<WefaxDecoder>();
    drm_ = std::make_unique<DrmDecoder>();
}

Decoder* DecoderEngine::activeDecoder()
{
    switch (active_mode_) {
    case DecoderMode::CW: return cw_.get();
    case DecoderMode::RTTY: return rtty_.get();
    case DecoderMode::PSK31: return psk31_.get();
    case DecoderMode::NAVTEX: return navtex_.get();
    case DecoderMode::WSPR: return wspr_.get();
    case DecoderMode::FT8: return ft8_.get();
    case DecoderMode::APRS: return aprs_.get();
    case DecoderMode::SSTV: return sstv_.get();
    case DecoderMode::WEFAX: return wefax_.get();
    case DecoderMode::DRM: return drm_.get();
    case DecoderMode::Off:
    default: return nullptr;
    }
}

const Decoder* DecoderEngine::activeDecoder() const
{
    return const_cast<DecoderEngine*>(this)->activeDecoder();
}

void DecoderEngine::selectMode(DecoderMode mode)
{
    if (active_mode_ == mode) {
        return;
    }
    if (Decoder* decoder = activeDecoder()) {
        decoder->reset();
    }
    active_mode_ = mode;
    if (Decoder* decoder = activeDecoder()) {
        decoder->reset();
    }
}

void DecoderEngine::process(const float* mono, size_t count, uint32_t sample_rate)
{
    if (Decoder* decoder = activeDecoder()) {
        decoder->process(mono, count, sample_rate);
    }
}

void DecoderEngine::processStereo(const float* interleaved, size_t frames, uint32_t sample_rate)
{
    if (Decoder* decoder = activeDecoder()) {
        decoder->processStereo(interleaved, frames, sample_rate);
    }
}

DecoderStatus DecoderEngine::status() const
{
    if (const Decoder* decoder = activeDecoder()) {
        return decoder->status();
    }
    DecoderStatus st;
    st.mode = DecoderMode::Off;
    st.status = "off";
    return st;
}

std::string DecoderEngine::text() const
{
    if (const Decoder* decoder = activeDecoder()) {
        return decoder->text();
    }
    return {};
}

std::vector<std::string> DecoderEngine::takeLines()
{
    if (Decoder* decoder = activeDecoder()) {
        return decoder->takeLines();
    }
    return {};
}

void DecoderEngine::clearText()
{
    if (Decoder* decoder = activeDecoder()) {
        decoder->clearText();
    }
}

void DecoderEngine::reset()
{
    if (Decoder* decoder = activeDecoder()) {
        decoder->reset();
    }
}

void DecoderEngine::configureCw(double tone_hz, double wpm)
{
    cw_->setToneHz(tone_hz);
    cw_->setWpm(wpm);
}

void DecoderEngine::configureRtty(double mark_hz, double space_hz, double baud,
                                  bool reverse_bits)
{
    rtty_->configure(mark_hz, space_hz, baud, reverse_bits);
    if (active_mode_ == DecoderMode::RTTY) {
        rtty_->reset();
    }
}

void DecoderEngine::configurePsk31(double tone_hz, bool auto_tone, bool afc, bool invert)
{
    psk31_->setToneHz(tone_hz);
    psk31_->setAutoTone(auto_tone);
    psk31_->setAfc(afc);
    psk31_->setInvert(invert);
}

void DecoderEngine::configureNavtex(double mark_hz, double space_hz, bool auto_tone,
                                    bool invert)
{
    navtex_->setMarkHz(mark_hz);
    navtex_->setSpaceHz(space_hz);
    navtex_->setAutoTone(auto_tone);
    navtex_->setInvert(invert);
    if (active_mode_ == DecoderMode::NAVTEX) {
        navtex_->reset();
    }
}

void DecoderEngine::configureWefaxLpm(int lpm)
{
    wefax_->setLpm(lpm);
}

void DecoderEngine::configureWefaxSlant(bool auto_slant, double manual_slant_ppm)
{
    wefax_->setAutoSlant(auto_slant);
    wefax_->setManualSlantPpm(manual_slant_ppm);
}

const SstvImage& DecoderEngine::sstvImage() const
{
    return sstv_->image();
}

const WefaxImage& DecoderEngine::wefaxImage() const
{
    return wefax_->image();
}

bool DecoderEngine::takeCompletedSstvImage(SstvImage* out)
{
    return sstv_->takeCompletedImage(out);
}

bool DecoderEngine::takeCompletedWefaxImage(WefaxImage* out)
{
    return wefax_->takeCompletedImage(out);
}

} // namespace tefconsole::decode
