#include "tefconsole/dsp/iq_demodulator.h"

#include <algorithm>
#include <cctype>
#include <cmath>

namespace tefconsole::dsp {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
constexpr size_t kFirTaps = 129; // Odd symmetric FIR with Blackman-Harris window (> 80 dB stopband)

double wrapPhase(double phase)
{
    phase = std::fmod(phase, kTwoPi);
    if (phase < 0.0) {
        phase += kTwoPi;
    }
    return phase;
}

double defaultBandwidthForMode(IqDemodMode mode)
{
    switch (mode) {
    case IqDemodMode::CW: return 500.0;
    case IqDemodMode::AM:
    case IqDemodMode::SAM: return 6000.0;
    case IqDemodMode::USB:
    case IqDemodMode::LSB:
    default: return 2800.0;
    }
}

} // namespace

const char* iqDemodModeName(IqDemodMode mode)
{
    switch (mode) {
    case IqDemodMode::USB: return "USB";
    case IqDemodMode::LSB: return "LSB";
    case IqDemodMode::CW: return "CW";
    case IqDemodMode::AM: return "AM";
    case IqDemodMode::SAM: return "SAM";
    default: return "USB";
    }
}

bool parseIqDemodMode(const std::string& name, IqDemodMode* out)
{
    if (out == nullptr) {
        return false;
    }
    std::string up;
    up.reserve(name.size());
    for (unsigned char c : name) {
        if (!std::isspace(c)) {
            up.push_back(static_cast<char>(std::toupper(c)));
        }
    }
    if (up == "USB") {
        *out = IqDemodMode::USB;
        return true;
    }
    if (up == "LSB") {
        *out = IqDemodMode::LSB;
        return true;
    }
    if (up == "CW") {
        *out = IqDemodMode::CW;
        return true;
    }
    if (up == "AM") {
        *out = IqDemodMode::AM;
        return true;
    }
    if (up == "SAM") {
        *out = IqDemodMode::SAM;
        return true;
    }
    return false;
}

IqDemodConfig IqDemodulator::sanitizeConfig(const IqDemodConfig& raw)
{
    IqDemodConfig c = raw;
    if (!std::isfinite(c.sample_rate) || c.sample_rate < 8000.0 || c.sample_rate > 384000.0) {
        c.sample_rate = 48000.0;
    }
    const double max_off = std::min(kMaxOffsetHz, c.sample_rate * 0.45);
    if (!std::isfinite(c.offset_hz)) {
        c.offset_hz = 0.0;
    }
    c.offset_hz = std::clamp(c.offset_hz, -max_off, max_off);

    if (!std::isfinite(c.bandwidth_hz) || c.bandwidth_hz <= 0.0) {
        c.bandwidth_hz = defaultBandwidthForMode(c.mode);
    }
    c.bandwidth_hz = std::clamp(c.bandwidth_hz, kMinBandwidthHz,
                                std::min(kMaxBandwidthHz, c.sample_rate * 0.4));

    if (!std::isfinite(c.cw_bfo_hz)) {
        c.cw_bfo_hz = 700.0;
    }
    c.cw_bfo_hz = std::clamp(c.cw_bfo_hz, 300.0, 1200.0);
    return c;
}

IqDemodulator::IqDemodulator(IqDemodConfig config)
    : cfg_(sanitizeConfig(config))
{
    delay_i_.assign(kFirTaps, 0.0f);
    delay_q_.assign(kFirTaps, 0.0f);
    rebuildFilterLocked();
}

void IqDemodulator::rebuildFilterLocked()
{
    // Cutoff is half the audio/IF bandwidth in complex baseband.
    const double half_bw = std::clamp(cfg_.bandwidth_hz * 0.5, 80.0, cfg_.sample_rate * 0.24);
    const double fc = half_bw / cfg_.sample_rate; // normalized cutoff (0..0.24)
    fir_taps_.resize(kFirTaps);
    const int mid = static_cast<int>(kFirTaps / 2);
    double sum = 0.0;
    for (size_t i = 0; i < kFirTaps; ++i) {
        const int n = static_cast<int>(i) - mid;
        const double sinc = (n == 0)
            ? (2.0 * fc)
            : (std::sin(kTwoPi * fc * static_cast<double>(n)) / (kPi * static_cast<double>(n)));
        // 4-term Blackman-Harris window for > 85 dB stopband rejection.
        const double u = kTwoPi * static_cast<double>(i) / static_cast<double>(kFirTaps - 1);
        const double win = 0.35875 - 0.48829 * std::cos(u) + 0.14128 * std::cos(2.0 * u) -
                           0.01168 * std::cos(3.0 * u);
        const double tap = sinc * win;
        fir_taps_[i] = static_cast<float>(tap);
        sum += tap;
    }
    if (sum > 1e-12) {
        const float inv = static_cast<float>(1.0 / sum);
        for (float& tap : fir_taps_) {
            tap *= inv;
        }
    }
}

void IqDemodulator::resetStateLocked()
{
    std::fill(delay_i_.begin(), delay_i_.end(), 0.0f);
    std::fill(delay_q_.begin(), delay_q_.end(), 0.0f);
    delay_pos_ = 0;
    dc_i_x1_ = 0.0;
    dc_i_y1_ = 0.0;
    dc_q_x1_ = 0.0;
    dc_q_y1_ = 0.0;
    audio_dc_x1_ = 0.0;
    audio_dc_y1_ = 0.0;
    nco_phase_ = 0.0;
    bfo_phase_ = 0.0;
    pll_phase_ = 0.0;
    pll_freq_rad_ = 0.0;
}

void IqDemodulator::configure(const IqDemodConfig& config)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const IqDemodConfig next = sanitizeConfig(config);
    const bool filter_changed =
        std::fabs(next.bandwidth_hz - cfg_.bandwidth_hz) > 0.5 ||
        std::fabs(next.sample_rate - cfg_.sample_rate) > 0.5;
    const bool mode_changed = (next.mode != cfg_.mode);
    cfg_ = next;
    if (filter_changed) {
        rebuildFilterLocked();
    }
    if (mode_changed) {
        pll_phase_ = 0.0;
        pll_freq_rad_ = 0.0;
        audio_dc_x1_ = 0.0;
        audio_dc_y1_ = 0.0;
    }
}

void IqDemodulator::setEnabled(bool enabled)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (cfg_.enabled != enabled) {
        cfg_.enabled = enabled;
        resetStateLocked();
    }
}

void IqDemodulator::setMode(IqDemodMode mode)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (cfg_.mode != mode) {
        cfg_.mode = mode;
        pll_phase_ = 0.0;
        pll_freq_rad_ = 0.0;
        audio_dc_x1_ = 0.0;
        audio_dc_y1_ = 0.0;
    }
}

void IqDemodulator::setOffsetHz(double offset_hz)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!std::isfinite(offset_hz)) {
        return;
    }
    const double max_off = std::min(kMaxOffsetHz, cfg_.sample_rate * 0.45);
    cfg_.offset_hz = std::clamp(offset_hz, -max_off, max_off);
}

void IqDemodulator::setBandwidthHz(double bandwidth_hz)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!std::isfinite(bandwidth_hz) || bandwidth_hz <= 0.0) {
        return;
    }
    const double clamped = std::clamp(bandwidth_hz, kMinBandwidthHz,
                                      std::min(kMaxBandwidthHz, cfg_.sample_rate * 0.4));
    if (std::fabs(clamped - cfg_.bandwidth_hz) > 0.5) {
        cfg_.bandwidth_hz = clamped;
        rebuildFilterLocked();
    }
}

void IqDemodulator::setSwapIq(bool swap_iq)
{
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.swap_iq = swap_iq;
}

void IqDemodulator::setDcRemove(bool dc_remove)
{
    std::lock_guard<std::mutex> lock(mutex_);
    cfg_.dc_remove = dc_remove;
}

void IqDemodulator::setSampleRate(double sample_rate)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!std::isfinite(sample_rate) || sample_rate < 8000.0 || sample_rate > 384000.0) {
        return;
    }
    if (std::fabs(sample_rate - cfg_.sample_rate) > 0.5) {
        cfg_.sample_rate = sample_rate;
        cfg_ = sanitizeConfig(cfg_);
        rebuildFilterLocked();
    }
}

void IqDemodulator::reset()
{
    std::lock_guard<std::mutex> lock(mutex_);
    resetStateLocked();
}

bool IqDemodulator::enabled() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_.enabled;
}

IqDemodConfig IqDemodulator::config() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return cfg_;
}

void IqDemodulator::processStereoIq(const float* iq_interleaved, float* mono_out, size_t frames)
{
    if (iq_interleaved == nullptr || mono_out == nullptr || frames == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);

    const double fs = cfg_.sample_rate;
    const IqDemodMode mode = cfg_.mode;
    const bool swap_iq = cfg_.swap_iq;
    const bool dc_remove = cfg_.dc_remove;

    // Weaver/passband centering for SSB so real lowpass FIR gives > 70 dB image rejection.
    const double low_cut = (cfg_.bandwidth_hz >= 600.0) ? 150.0 : 60.0;
    const double ssb_center = low_cut + cfg_.bandwidth_hz * 0.5;

    double shift_hz = cfg_.offset_hz;
    double bfo_hz = 0.0;
    if (mode == IqDemodMode::USB) {
        shift_hz = cfg_.offset_hz + ssb_center;
        bfo_hz = +ssb_center;
    } else if (mode == IqDemodMode::LSB) {
        shift_hz = cfg_.offset_hz - ssb_center;
        bfo_hz = -ssb_center;
    } else if (mode == IqDemodMode::CW) {
        shift_hz = cfg_.offset_hz;
        bfo_hz = cfg_.cw_bfo_hz;
    }

    const double nco_step = kTwoPi * shift_hz / fs;
    const double bfo_step = kTwoPi * bfo_hz / fs;

    // Second-order carrier PLL constants for SAM (~35 Hz loop bandwidth, zeta = 0.707).
    const double pll_wn = kTwoPi * 35.0 / fs;
    const double pll_alpha = 2.0 * 0.70710678 * pll_wn;
    const double pll_beta = pll_wn * pll_wn;
    const double pll_max_freq = kTwoPi * 250.0 / fs;

    constexpr double kDcAlpha = 0.9985;
    constexpr double kAudioDcAlpha = 0.996;
    const float* taps = fir_taps_.data();
    const size_t n_taps = fir_taps_.size();

    for (size_t n = 0; n < frames; ++n) {
        double i_in = static_cast<double>(iq_interleaved[n * 2U]);
        double q_in = static_cast<double>(iq_interleaved[n * 2U + 1U]);
        if (!std::isfinite(i_in)) i_in = 0.0;
        if (!std::isfinite(q_in)) q_in = 0.0;
        if (swap_iq) {
            std::swap(i_in, q_in);
        }

        if (dc_remove) {
            const double yi = i_in - dc_i_x1_ + kDcAlpha * dc_i_y1_;
            dc_i_x1_ = i_in;
            dc_i_y1_ = yi;
            const double yq = q_in - dc_q_x1_ + kDcAlpha * dc_q_y1_;
            dc_q_x1_ = q_in;
            dc_q_y1_ = yq;
            i_in = yi;
            q_in = yq;
        }

        // Complex NCO downconversion: (I + jQ) * exp(-j * nco_phase).
        const double c = std::cos(nco_phase_);
        const double s = std::sin(nco_phase_);
        const double mix_i = i_in * c + q_in * s;
        const double mix_q = q_in * c - i_in * s;
        nco_phase_ = wrapPhase(nco_phase_ + nco_step);

        // Push mixed baseband sample into circular FIR delay line.
        delay_i_[delay_pos_] = static_cast<float>(mix_i);
        delay_q_[delay_pos_] = static_cast<float>(mix_q);

        // Convolve complex baseband with real symmetric lowpass FIR.
        double fi = 0.0;
        double fq = 0.0;
        size_t idx = delay_pos_;
        for (size_t k = 0; k < n_taps; ++k) {
            const float tap = taps[k];
            fi += static_cast<double>(delay_i_[idx]) * static_cast<double>(tap);
            fq += static_cast<double>(delay_q_[idx]) * static_cast<double>(tap);
            idx = (idx == 0) ? (n_taps - 1) : (idx - 1);
        }
        delay_pos_ = (delay_pos_ + 1) % n_taps;

        double sample = 0.0;
        switch (mode) {
        case IqDemodMode::USB:
        case IqDemodMode::LSB:
        case IqDemodMode::CW: {
            // Shift passband back to audio frequencies: Re((fi + j*fq) * exp(+j * bfo_phase)).
            const double bc = std::cos(bfo_phase_);
            const double bs = std::sin(bfo_phase_);
            sample = fi * bc - fq * bs;
            bfo_phase_ = wrapPhase(bfo_phase_ + bfo_step);
            break;
        }
        case IqDemodMode::AM: {
            const double env = std::hypot(fi, fq);
            const double y = env - audio_dc_x1_ + kAudioDcAlpha * audio_dc_y1_;
            audio_dc_x1_ = env;
            audio_dc_y1_ = y;
            sample = y;
            break;
        }
        case IqDemodMode::SAM: {
            const double pc = std::cos(pll_phase_);
            const double ps = std::sin(pll_phase_);
            const double rot_i = fi * pc + fq * ps;
            const double rot_q = fq * pc - fi * ps;
            const double mag2 = fi * fi + fq * fq;
            if (mag2 > 1e-12) {
                const double err = std::atan2(rot_q, rot_i);
                pll_freq_rad_ = std::clamp(pll_freq_rad_ + pll_beta * err,
                                           -pll_max_freq, pll_max_freq);
                pll_phase_ = wrapPhase(pll_phase_ + pll_freq_rad_ + pll_alpha * err);
            }
            const double y = rot_i - audio_dc_x1_ + kAudioDcAlpha * audio_dc_y1_;
            audio_dc_x1_ = rot_i;
            audio_dc_y1_ = y;
            sample = y;
            break;
        }
        }

        if (!std::isfinite(sample)) {
            sample = 0.0;
        }
        mono_out[n] = static_cast<float>(std::clamp(sample, -1.0, 1.0));
    }
}

void IqDemodulator::processStereoIqToStereo(const float* iq_interleaved, float* stereo_out,
                                            size_t frames)
{
    if (iq_interleaved == nullptr || stereo_out == nullptr || frames == 0) {
        return;
    }
    std::vector<float> mono(frames, 0.0f);
    processStereoIq(iq_interleaved, mono.data(), frames);
    for (size_t i = 0; i < frames; ++i) {
        stereo_out[i * 2U] = mono[i];
        stereo_out[i * 2U + 1U] = mono[i];
    }
}

} // namespace tefconsole::dsp
