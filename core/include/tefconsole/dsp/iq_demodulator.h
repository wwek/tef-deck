#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace tefconsole::dsp {

enum class IqDemodMode {
    USB = 0,
    LSB = 1,
    CW = 2,
    AM = 3,
    SAM = 4,
};

const char* iqDemodModeName(IqDemodMode mode);
bool parseIqDemodMode(const std::string& name, IqDemodMode* out);

struct IqDemodConfig {
    bool enabled = false;
    IqDemodMode mode = IqDemodMode::USB;
    double offset_hz = 0.0;        // Soft-tuning offset within [-20000, +20000] Hz
    double bandwidth_hz = 2800.0;  // Audio/IF filter width in Hz [200, 12000]
    double cw_bfo_hz = 700.0;      // CW pitch offset in Hz [300, 1200]
    bool swap_iq = false;          // Swap Left/Right (I/Q) channels
    bool dc_remove = false;        // Optional complex DC/0 Hz blocker (default off; keeps near-DC memory IQ carriers)
    double sample_rate = 48000.0;  // Complex I/Q sample rate
};

// Zero-latency software quadrature demodulator for 40 kHz (+/-20 kHz) stereo IQ input.
// Uses complex Weaver/baseband NCO shifting + linear-phase Blackman-Harris lowpass FIR
// so USB/LSB achieve > 65 dB image rejection without Hilbert approximation artifacts.
class IqDemodulator {
public:
    explicit IqDemodulator(IqDemodConfig config = {});

    void configure(const IqDemodConfig& config);
    void setEnabled(bool enabled);
    void setMode(IqDemodMode mode);
    void setOffsetHz(double offset_hz);
    void setBandwidthHz(double bandwidth_hz);
    void setSwapIq(bool swap_iq);
    void setDcRemove(bool dc_remove);
    void setSampleRate(double sample_rate);
    void reset();

    bool enabled() const;
    IqDemodConfig config() const;

    // Demodulate interleaved stereo IQ (L=I, R=Q) into mono audio samples.
    void processStereoIq(const float* iq_interleaved, float* mono_out, size_t frames);

    // Convenience helper: demodulate interleaved stereo IQ into dual-mono stereo audio
    // suitable for monitor playback, recording, and downstream digital decoders.
    void processStereoIqToStereo(const float* iq_interleaved, float* stereo_out, size_t frames);

    static constexpr double kMaxOffsetHz = 20000.0;
    static constexpr double kMinBandwidthHz = 200.0;
    static constexpr double kMaxBandwidthHz = 12000.0;

private:
    static IqDemodConfig sanitizeConfig(const IqDemodConfig& raw);
    void rebuildFilterLocked();
    void resetStateLocked();

    mutable std::mutex mutex_;
    IqDemodConfig cfg_;

    // Linear-phase symmetric FIR lowpass taps and circular delay line for complex baseband.
    std::vector<float> fir_taps_;
    std::vector<float> delay_i_;
    std::vector<float> delay_q_;
    size_t delay_pos_ = 0;

    // Complex DC blocker (input I/Q) and audio DC blocker (AM/SAM output).
    double dc_i_x1_ = 0.0;
    double dc_i_y1_ = 0.0;
    double dc_q_x1_ = 0.0;
    double dc_q_y1_ = 0.0;
    double audio_dc_x1_ = 0.0;
    double audio_dc_y1_ = 0.0;

    // NCO phase accumulators (radians in [0, 2*pi)).
    double nco_phase_ = 0.0;
    double bfo_phase_ = 0.0;

    // Second-order carrier PLL state for SAM.
    double pll_phase_ = 0.0;
    double pll_freq_rad_ = 0.0;
};

} // namespace tefconsole::dsp
