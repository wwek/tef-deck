#include "tefconsole/decode/decoder.h"

#include <algorithm>
#include <cmath>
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

// --- Engine ---

DecoderEngine::DecoderEngine()
{
    cw_ = std::make_unique<CwDecoder>();
    rtty_ = std::make_unique<RttyDecoder>();
    placeholder_psk31_ = std::make_unique<PlaceholderDecoder>(DecoderMode::PSK31, "PSK31 decoder pending");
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
    case DecoderMode::PSK31: return placeholder_psk31_.get();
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
