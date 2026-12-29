#include "tefconsole/decode/decoder.h"

#include "tefconsole/dsp/spectrum.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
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
    case DecoderMode::Off:
    default: return "off";
    }
}

Decoder::Decoder(DecoderMode mode)
    : mode_(mode)
{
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
    block_.assign(block_size_, 0.0f);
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
    wpm_ = 20.0;
    dit_ms_ = 1200.0 / wpm_;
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

// --- Engine ---

DecoderEngine::DecoderEngine()
{
    cw_ = std::make_unique<CwDecoder>();
    rtty_ = std::make_unique<RttyDecoder>();
    psk31_ = std::make_unique<Psk31Decoder>();
    placeholder_navtex_ = std::make_unique<PlaceholderDecoder>(DecoderMode::NAVTEX, "NAVTEX decoder pending");
    placeholder_wspr_ = std::make_unique<PlaceholderDecoder>(DecoderMode::WSPR, "WSPR decoder pending");
    placeholder_ft8_ = std::make_unique<PlaceholderDecoder>(DecoderMode::FT8, "FT8 decoder pending");
    placeholder_aprs_ = std::make_unique<PlaceholderDecoder>(DecoderMode::APRS, "APRS decoder pending");
    placeholder_sstv_ = std::make_unique<PlaceholderDecoder>(DecoderMode::SSTV, "SSTV decoder pending");
    placeholder_wefax_ = std::make_unique<PlaceholderDecoder>(DecoderMode::WEFAX, "WEFAX decoder pending");
}

Decoder* DecoderEngine::activeDecoder()
{
    switch (active_mode_) {
    case DecoderMode::CW: return cw_.get();
    case DecoderMode::RTTY: return rtty_.get();
    case DecoderMode::PSK31: return psk31_.get();
    case DecoderMode::NAVTEX: return placeholder_navtex_.get();
    case DecoderMode::WSPR: return placeholder_wspr_.get();
    case DecoderMode::FT8: return placeholder_ft8_.get();
    case DecoderMode::APRS: return placeholder_aprs_.get();
    case DecoderMode::SSTV: return placeholder_sstv_.get();
    case DecoderMode::WEFAX: return placeholder_wefax_.get();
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

} // namespace tefconsole::decode
