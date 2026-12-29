#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tefconsole::protocol {

// Tuning modes exposed by the TEF668X Radio Tuner firmware (M<mode>).
enum class TunerMode : int {
    FM = 0,
    AM = 1,
    USB = 2,
    LSB = 3,
    NFM = 4,
    SAM = 5,
};

enum class StereoState {
    Mono,
    Stereo,
    ForcedMono,
    StereoForcedMono,
};

struct ScanPoint {
    uint32_t freq_khz = 0;
    double level = 0.0;
};

struct WireEvent {
    enum class Type {
        None,
        Ok,
        Disconnect,
        Error,
        Frequency,
        Mode,
        Fine,
        SsbAgc,
        Calibration,
        NarrowPitch,
        Bandwidth,
        Volume,
        Deemphasis,
        Agc,
        Alignment,
        OutputMode,
        Squelch,
        QualityInterval,
        Antenna,
        Filter,
        EqIms,
        Signal,
        Pi,
        Rds,
        ScanBegin,
        ScanPoint,
        ScanEnd,
        SeekDone,
        Raw,
    };

    Type type = Type::None;
    TunerMode mode = TunerMode::FM;
    uint32_t freq_khz = 0;
    uint32_t step_khz = 0;
    int value = 0;
    int value2 = 0;
    int value3 = 0;
    int fine_10hz = 0;
    int snr = 0;
    double level = 0.0;
    StereoState stereo = StereoState::Mono;
    uint32_t pi_hex = 0;
    int rds_b = 0;
    int rds_c = 0;
    int rds_d = 0;
    int rds_err = 0;
    std::string text;
    std::string error;
    std::vector<ScanPoint> points;
};

const char* modeName(TunerMode mode);
const char* modeShortName(TunerMode mode);
const char* stereoName(StereoState state);
bool parseMode(int raw, TunerMode* out);

// Wire command builders: returned lines do NOT include the trailing '\n'.
std::string commandMode(TunerMode mode);
std::string commandTune(uint32_t freq_khz, std::optional<int> fine_10hz = std::nullopt);
std::string commandFine(int fine_10hz);
std::string commandSsbAgc(bool fast);
std::string commandCalibrationPpm(int ppm);
std::string commandNarrowPitch(int hz);
std::string commandBandwidth(int value);
std::string commandVolume(int volume);
std::string commandDeemphasis(int value);
std::string commandAgc(int agc);
std::string commandOutputMode(int mode);
std::string commandSquelch(int squelch);
std::string commandQualityInterval(int ms);
std::string commandAntenna(int antenna);
std::string commandEqIms(bool eq, bool ims, std::optional<bool> nr = std::nullopt);
std::string commandScanFrom(uint32_t from_khz);
std::string commandScanTo(uint32_t to_khz);
std::string commandScanStep(uint32_t step_khz);
std::string commandScanBandwidth(int bandwidth_hz);
std::string commandScanStart(bool repeat);
std::string commandScanStop();

// Parse one inbound line (without trailing newline) into zero or more events.
std::vector<WireEvent> parseLine(const std::string& line);

// Mode-specific bandwidth options from the TEF668X protocol document.
struct BandwidthOption {
    int value = 0;
    const char* label = "";
};

std::vector<BandwidthOption> bandwidthOptions(TunerMode mode);

// Frequency helpers.
uint32_t defaultFrequencyKhz(TunerMode mode);
uint32_t defaultStepKhz(TunerMode mode);
uint32_t defaultScanFromKhz(TunerMode mode);
uint32_t defaultScanToKhz(TunerMode mode);
uint32_t defaultScanStepKhz(TunerMode mode);
bool fineTuneSupported(TunerMode mode, uint32_t freq_khz);

} // namespace tefconsole::protocol
