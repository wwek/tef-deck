#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tefdeck::protocol {

// Layer A M<mode> selector strictly supports M0 (FM) and M1 (AM).
enum class TunerMode : int {
    FM = 0,
    AM = 1,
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

enum class ProtocolMode {
    Probing = 0,
    StandardXdr,
    Extended,
};

const char* protocolModeName(ProtocolMode mode);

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

// Explicit baseband signal format advertised in @SIG echoes so clients
// never misroute real Low-IF into a complex IQ demodulator.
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
        ScanPoint,
        SeekStart,
        SeekDone,
        AutoSquelch,
        DxScan,
        ScanHold,
        AlignmentValue,
        ExtCapability,
        ExtInfo,
        ExtDiag,
        ExtMode,
        ExtBand,
        ExtTune,
        ExtBandwidth,
        ExtOpt,
        ExtDecoder,
        ExtDecoderText,
        ExtSig,
        ExtIqMeta,
        ExtIqData,
        ExtIqEnd,
        ExtIqStreamEnd,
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
    std::string sig_tap; // @SIG 可选采样点标识（如 i2s_mem）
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
    double snr_db = 0.0;
    bool has_snr = false;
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
    // @IQ,meta / @IQ,data / @IQ,END / @IQ,stream,end frame fields.
    uint32_t iq_seq = 0;
    int iq_block = -1;
    int iq_blocks = -1;
    int iq_chunk = -1;
    int iq_t_ms = 0;
    int iq_pairs = 0;
    int iq_fs_hz = 0;
    int iq_center_hz = 0;
    bool iq_inverted = false;
    bool iq_stream = false;
    int iq_ok = 0;
    int iq_failed = 0;
    int iq_elapsed_ms = 0;
    double iq_avg_block_ms = 0.0;
    std::string iq_tap;
    std::string iq_mode;
    std::string iq_hex;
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

// Wire command builders (Layer A standard XDR): returned lines do NOT include the trailing '\n'.
std::string commandMode(TunerMode mode);
std::string commandTune(uint32_t freq_khz, std::optional<int> fine_10hz = std::nullopt);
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
std::string commandDxScan(std::optional<bool> enabled = std::nullopt);
std::string commandScanHold(int hold);
std::string commandScanFilter(int filter_code);
std::string commandScanAntenna(int antenna);
std::string commandFilterIndex(int index);
std::string commandAlignmentDb(int db);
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

// Layer B @ extension namespace (7 Core + Optional clean-slate protocol).
std::string commandExtCap();
std::string commandExtInfo();
std::string commandExtDiag();
std::string commandExtBand(Band band);
std::string commandExtMode(Demod demod);
std::string commandExtTuneHz(uint32_t freq_hz);
std::string commandExtBandwidth(uint32_t hz);
std::string commandExtSigOff();
std::string commandExtSigDisc(DiscProfile profile);
std::string commandExtSigIf(std::optional<int> bw_khz = std::nullopt);
std::string commandExtSigIq(const std::string& submode,
                            std::optional<int> bw_khz = std::nullopt);
// DSP Ring IQ direct-read commands (ESP32 @IQ,read / @IQ,stream / @IQ,stop).
std::string commandExtIqRead(std::optional<int> pairs = std::nullopt);
std::string commandExtIqStream(std::optional<int> blocks = std::nullopt);
std::string commandExtIqStop();
std::string commandExtOpt(const std::string& key,
                          std::optional<std::string> value = std::nullopt);
std::string commandExtDecoder(const std::string& mode, int rtty_mode = 0,
                              bool reverse = false, int pitch_hz = 700);

// Parse one inbound line (without trailing newline) into zero or more events.
std::vector<WireEvent> parseLine(const std::string& line);

// Mode-specific bandwidth options from the TEF668X protocol document.
struct BandwidthOption {
    int value = 0;
    const char* label = "";
};

std::vector<BandwidthOption> bandwidthOptions(TunerMode mode);
std::vector<BandwidthOption> bandwidthOptionsForDemod(Demod demod);
// Format IF bandwidth in Hz cleanly (e.g. 500 -> "500 Hz", 2000 -> "2 kHz", 2400 -> "2.4 kHz").
std::string formatBandwidthLabel(int bw_hz);
// Return exact matching option index, or -1 if bw_hz is not listed.
int findBandwidthOptionIndex(const std::vector<BandwidthOption>& options, int bw_hz);

// Frequency helpers.
uint32_t defaultFrequencyKhz(TunerMode mode);
uint32_t defaultStepKhz(TunerMode mode);
uint32_t defaultScanFromKhz(TunerMode mode);
uint32_t defaultScanToKhz(TunerMode mode);
uint32_t defaultScanStepKhz(TunerMode mode);
uint32_t minFreqKhz(TunerMode mode, bool extended = false);
uint32_t maxFreqKhz(TunerMode mode, bool extended = false);
uint32_t minFreqHz(Band band, bool extended = false);
uint32_t maxFreqHz(Band band, bool extended = false);

struct FreqClassification {
    bool is_ext = false;
    Band suggested_band = Band::FM;
    const char* sub_band_label = "";
};

FreqClassification classifyFrequencyHz(uint32_t freq_hz, Band current_band = Band::FM);
Band inferBandForFrequencyHz(uint32_t freq_hz, Band current_band = Band::FM);
// Parse user-entered frequency text (supports optional k/kHz/M/MHz suffix).
// On LW/MW, plain decimal numbers (e.g. "198.5") remain kHz unless suffixed M/MHz.
std::optional<uint32_t> parseFrequencyInputHz(const std::string& raw, Band band,
                                              bool extended = false);
bool fineTuneSupported(TunerMode mode, uint32_t freq_khz);

} // namespace tefdeck::protocol
