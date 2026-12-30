#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tefconsole::protocol {

// Legacy M<mode> selector used by FMDX / reference web consoles.
enum class TunerMode : int {
    FM = 0,
    AM = 1,
    USB = 2,
    LSB = 3,
    NFM = 4,
    SAM = 5,
};

// Full FMDX/XDR + V3 demod modes (@MODE / @CAP named modes).
enum class Demod {
    WFM = 0,
    AM,
    USB,
    LSB,
    CW,
    RTTY,
    PSK,
    SAM,
    NFM,
};

enum class Band {
    FM = 0,
    LW,
    MW,
    SW,
    OIRT,
    AIR,
};

enum class RawMode {
    Off = 0,
    IQ,
    DISC,
};

enum class DiscProfile {
    Off = 0,
    Auto,
    Nfm12,
    Nfm17,
    Fm28,
    Fm32,
    Fm36,
    Fm42,
    Fm48,
};

const char* demodName(Demod demod);
const char* demodAtom(Demod demod);
bool parseDemod(const std::string& name, Demod* out);
const char* bandName(Band band);
bool parseBand(const std::string& name, Band* out);
const char* rawModeName(RawMode mode);
bool parseRawMode(const std::string& name, RawMode* out);
const char* discProfileName(DiscProfile profile);
bool parseDiscProfile(const std::string& name, DiscProfile* out);

enum class StereoState {
    Mono,
    Stereo,
    ForcedMono,
    StereoForcedMono,
};

// Three-valued capability flag for optional @CAP fields (e.g. i2s=0|1) so
// third-party firmwares that omit the field stay distinguishable from explicit 0.
enum class TriState {
    Unknown = 0,
    False = 1,
    True = 2,
};

const char* triStateName(TriState state);
TriState parseTriState(const std::string& value);

// Explicit baseband signal format advertised in @SIG / @IQ / @DISC echoes so
// clients never misroute 12 kHz real Low-IF into a complex IQ demodulator.
enum class SignalFormat {
    Unknown = 0,
    RealAf,
    RealDisc,
    RealIf,
    ComplexIq,
};

const char* signalFormatName(SignalFormat fmt);
SignalFormat parseSignalFormat(const std::string& value);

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
        SeekStart,
        SeekDone,
        AutoSquelch,
        DxScan,
        ScanHold,
        AlignmentValue,
        ExtCapability,
        ExtMode,
        ExtDisc,
        ExtBand,
        ExtTune,
        ExtFilter,
        ExtBandwidth,
        ExtStep,
        ExtMuteTune,
        ExtSsbAgc,
        ExtSamSide,
        ExtPolar,
        ExtFmsi,
        ExtDecoder,
        ExtDecoderText,
        ExtIq,
        ExtSig,
        ExtError,
        TcpAuthFailed,
        TcpGuestMode,
        TcpOnlineUsers,
        Raw,
    };

    Type type = Type::None;
    TunerMode mode = TunerMode::FM;
    Demod demod = Demod::WFM;
    Band band = Band::FM;
    RawMode raw_mode = RawMode::Off;
    DiscProfile disc_profile = DiscProfile::Off;
    SignalFormat signal_format = SignalFormat::Unknown;
    int sample_rate_hz = 0;
    int center_hz = 0;
    int bw_hz = 0;
    std::string cap_group;
    uint32_t freq_khz = 0;
    uint32_t freq_hz = 0;
    uint32_t step_khz = 0;
    int value = 0;
    int value2 = 0;
    int value3 = 0;
    int offset_hz = 0;
    int bw_khz = 0;
    bool flag = false;
    bool flag2 = false;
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
    std::string text2;
    std::string error;
    std::vector<ScanPoint> points;
    std::vector<std::pair<std::string, std::string>> fields;
};

const char* modeName(TunerMode mode);
const char* modeShortName(TunerMode mode);
const char* stereoName(StereoState state);
bool parseMode(int raw, TunerMode* out);

// Signal level display units using the standard FM-DX 75-ohm system reference:
//   dBuV (75 ohm) = dBf - 11.2   (50-ohm reference would be dBf - 9.45)
//   dBm           = dBf - 120.0
enum class SignalUnit {
    Dbf = 0,
    Dbuv = 1,
    Dbm = 2,
};

const char* signalUnitKey(SignalUnit unit);         // "dbf", "dbuv", "dbm"
const char* signalUnitName(SignalUnit unit);        // ASCII: "dBf", "dBuV", "dBm"
const char* signalUnitDisplayName(SignalUnit unit); // UTF-8: "dBf", "dB\xC2\xB5V", "dBm"
bool parseSignalUnit(const std::string& value, SignalUnit* out);
double convertSignalFromDbf(double dbf, SignalUnit unit);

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
std::string commandSeek(int direction);
std::string commandAutoSquelch(std::optional<bool> enabled = std::nullopt);
std::string commandScanSensitivity(int sensitivity);
std::string commandDxScan(std::optional<bool> enabled = std::nullopt);
std::string commandScanHold(int hold);
std::string commandScanFilter(int filter_code);
std::string commandScanAntenna(int antenna);
std::string commandFilterIndex(int index);
std::string commandAlignmentDb(int db);
std::string commandStatusDump();
std::string commandDebugSnapshot();
std::string commandDisconnect();

// Pure C++17 SHA-1 helpers for XDR-GTK / xdrd TCP challenge-response auth.
std::string sha1Hex(const std::string& data);
std::string xdrTcpAuthHash(const std::string& salt, const std::string& password);

// Sanitize arbitrary wire/decoded bytes into valid NUL-free UTF-8 (replacing invalid sequences with '?').
std::string sanitizeUtf8(const std::string& input);

// Decode arbitrary UTF-8 bytes into valid UTF-16 code units for JNI NewString().
// Invalid bytes and embedded NULs map to U+FFFD; supplementary plane code points
// (4-byte UTF-8 emoji) encode as valid UTF-16 surrogate pairs.
std::vector<uint16_t> utf8ToUtf16(const std::string& input);

// Phase 2C @ extension namespace (fully supported FMDX/XDR firmware protocol).
std::string commandExtCap();
std::string commandExtMode(Demod demod);
std::string commandExtDisc(DiscProfile profile);
std::string commandExtModeRaw(RawMode raw_mode, const std::string& disc_profile = "");
std::string commandExtIqLowif12(std::optional<int> bw_khz = std::nullopt);
std::string commandExtIqOffset(int offset_hz, std::optional<int> bw_khz = std::nullopt);
std::string commandExtIqZeroIf(std::optional<int> bw_khz = std::nullopt);
std::string commandExtIqOff();
std::string commandExtBand(Band band);
std::string commandExtTuneHz(uint32_t freq_hz);
std::string commandExtFilterAm(int choice);
std::string commandExtFilterFm(int bw_khz);
std::string commandExtBandwidth(uint32_t hz);
std::string commandExtStep(uint32_t hz);
std::string commandExtMuteTune(bool no_mute);
std::string commandExtSsbAgc(bool fast);
std::string commandExtSamSide(int side);
std::string commandExtPolar(int mode);
std::string commandExtFmsi(std::optional<bool> enabled = std::nullopt);
std::string commandExtDecoder(const std::string& mode, int rtty_mode = 0,
                              bool reverse = false, int pitch_hz = 700);

// Pre-handshake / management command builders from main/xdr_usb.c.
std::string commandVersionInfo();
std::string commandAudioInfo();
std::string commandAudioDiagnostics();
std::string commandAudioProfileSet(const std::string& profile, bool clear = false);
std::string commandTefConfigInfo();
std::string commandTefXtalSet(int xtal_type, bool clear = false);
std::string commandAuthStatus();
std::string commandAuthResetPassword();
std::string commandSettingsInfo();
std::string commandSettingsReset();
std::string commandWifiInfo();
std::string commandWifiPower(int mode);
std::string commandWifiMode(const std::string& mode);
std::string commandWifiCredentials(const std::string& ssid, const std::string& password);
std::string commandWifiClear();
std::string commandBleInfo();
std::string commandBleEnable(bool enabled);
std::string commandNetAudioInfo();
std::string commandTcpInfo();
std::string commandTcpEnable(bool enabled);
std::string commandTcpPassword(const std::string& password);
std::string commandTcpPort(uint16_t port);
std::string commandNetAudioEnable(bool enabled);
std::string commandNetAudioHost(const std::string& host);
std::string commandNetAudioPort(uint16_t port);
std::string commandNetAudioTestTone(bool enabled);
std::string commandRtspInfo();
std::string commandRtspEnable(bool enabled);
std::string commandRtspPort(uint16_t port);

// Parse one inbound line (without trailing newline) into zero or more events.
std::vector<WireEvent> parseLine(const std::string& line);

// Mode-specific bandwidth options from the TEF668X protocol document.
struct BandwidthOption {
    int value = 0;
    const char* label = "";
};

std::vector<BandwidthOption> bandwidthOptions(TunerMode mode);
std::vector<BandwidthOption> bandwidthOptionsForDemod(Demod demod);

// Frequency helpers.
uint32_t defaultFrequencyKhz(TunerMode mode);
uint32_t defaultStepKhz(TunerMode mode);
uint32_t defaultScanFromKhz(TunerMode mode);
uint32_t defaultScanToKhz(TunerMode mode);
uint32_t defaultScanStepKhz(TunerMode mode);
bool fineTuneSupported(TunerMode mode, uint32_t freq_khz);

} // namespace tefconsole::protocol
