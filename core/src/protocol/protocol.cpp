#include "tefconsole/protocol/protocol.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace tefconsole::protocol {
namespace {

std::string trim(const std::string& s)
{
    size_t begin = 0;
    while (begin < s.size() && std::isspace(static_cast<unsigned char>(s[begin]))) {
        ++begin;
    }
    size_t end = s.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(begin, end - begin);
}

// Bounds for untrusted serial input. Legit protocol lines are well below
// these limits; oversized or hyper-fragmented lines are rejected/skipped so
// a noisy or misbehaving device cannot exhaust host memory.
constexpr size_t kMaxLineLength = 2048;
constexpr size_t kMaxTokens = 64;
constexpr size_t kMaxExtFields = 64;
constexpr size_t kMaxFieldKey = 48;
constexpr size_t kMaxFieldValue = 256;
constexpr size_t kMaxExtText = 1024;

std::vector<std::string> split(const std::string& s, char delimiter)
{
    std::vector<std::string> out;
    out.reserve(8);
    size_t start = 0;
    while (start <= s.size()) {
        if (out.size() >= kMaxTokens) {
            break;
        }
        size_t pos = s.find(delimiter, start);
        if (pos == std::string::npos) {
            out.push_back(s.substr(start));
            break;
        }
        out.push_back(s.substr(start, pos - start));
        start = pos + 1;
    }
    return out;
}

bool isAsciiDigit(char ch)
{
    return ch >= '0' && ch <= '9';
}

bool parseInt(const std::string& text, int* out)
{
    if (text.empty()) {
        return false;
    }
    size_t i = 0;
    if (text[0] == '+' || text[0] == '-') {
        i = 1;
    }
    if (i >= text.size()) {
        return false;
    }
    for (size_t j = i; j < text.size(); ++j) {
        if (!isAsciiDigit(text[j])) {
            return false;
        }
    }
    char* end = nullptr;
    errno = 0;
    long value = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0' ||
        value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max()) {
        return false;
    }
    *out = static_cast<int>(value);
    return true;
}

bool parseUint(const std::string& text, uint32_t* out)
{
    if (text.empty()) {
        return false;
    }
    uint64_t value = 0;
    for (char ch : text) {
        if (!isAsciiDigit(ch)) {
            return false;
        }
        value = value * 10U + static_cast<uint64_t>(ch - '0');
        if (value > std::numeric_limits<uint32_t>::max()) {
            return false;
        }
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

bool parseDouble(const std::string& text, double* out)
{
    if (text.empty()) {
        return false;
    }
    for (char ch : text) {
        if (!(isAsciiDigit(ch) || ch == '+' || ch == '-' || ch == '.' || ch == 'e' || ch == 'E')) {
            return false;
        }
    }
    char* end = nullptr;
    errno = 0;
    double value = std::strtod(text.c_str(), &end);
    if (errno != 0 || end == text.c_str() || *end != '\0' || !std::isfinite(value)) {
        return false;
    }
    *out = value;
    return true;
}

bool parseHexUint(const std::string& text, uint32_t* out, size_t max_digits)
{
    if (text.empty() || text.size() > max_digits) {
        return false;
    }
    uint32_t value = 0;
    for (char ch : text) {
        int nibble = -1;
        if (ch >= '0' && ch <= '9') {
            nibble = ch - '0';
        } else if (ch >= 'a' && ch <= 'f') {
            nibble = 10 + (ch - 'a');
        } else if (ch >= 'A' && ch <= 'F') {
            nibble = 10 + (ch - 'A');
        }
        if (nibble < 0) {
            return false;
        }
        value = (value << 4) | static_cast<uint32_t>(nibble);
    }
    *out = value;
    return true;
}

std::string clampText(const std::string& text, size_t max_len)
{
    return text.size() <= max_len ? text : text.substr(0, max_len);
}

WireEvent eventOf(WireEvent::Type type)
{
    WireEvent event;
    event.type = type;
    return event;
}

} // namespace

const char* modeName(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM: return "FM";
    case TunerMode::AM: return "AM";
    case TunerMode::USB: return "USB";
    case TunerMode::LSB: return "LSB";
    case TunerMode::NFM: return "NFM";
    case TunerMode::SAM: return "SAM";
    default: return "?";
    }
}

const char* modeShortName(TunerMode mode)
{
    return modeName(mode);
}

const char* stereoName(StereoState state)
{
    switch (state) {
    case StereoState::Stereo: return "stereo";
    case StereoState::ForcedMono: return "forced mono";
    case StereoState::StereoForcedMono: return "stereo (forced mono)";
    case StereoState::Mono:
    default: return "mono";
    }
}

const char* triStateName(TriState state)
{
    switch (state) {
    case TriState::False: return "false";
    case TriState::True: return "true";
    case TriState::Unknown:
    default: return "unknown";
    }
}

TriState parseTriState(const std::string& value)
{
    const std::string t = trim(value);
    if (t.empty()) {
        return TriState::Unknown;
    }
    std::string lower;
    lower.reserve(t.size());
    for (char ch : t) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (lower == "1" || lower == "true" || lower == "yes") {
        return TriState::True;
    }
    if (lower == "0" || lower == "false" || lower == "no") {
        return TriState::False;
    }
    return TriState::Unknown;
}

const char* signalFormatName(SignalFormat fmt)
{
    switch (fmt) {
    case SignalFormat::RealAf: return "real_af";
    case SignalFormat::RealDisc: return "real_disc";
    case SignalFormat::RealIf: return "real_if";
    case SignalFormat::ComplexIq: return "complex_iq";
    case SignalFormat::Unknown:
    default: return "unknown";
    }
}

SignalFormat parseSignalFormat(const std::string& value)
{
    const std::string t = trim(value);
    if (t.empty()) {
        return SignalFormat::Unknown;
    }
    std::string lower;
    lower.reserve(t.size());
    for (char ch : t) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (lower == "real_af" || lower == "af" || lower == "audio") {
        return SignalFormat::RealAf;
    }
    if (lower == "real_disc" || lower == "disc") {
        return SignalFormat::RealDisc;
    }
    if (lower == "real_if" || lower == "if12" || lower == "lowif12") {
        return SignalFormat::RealIf;
    }
    if (lower == "complex_iq" || lower == "iq" || lower == "iq40") {
        return SignalFormat::ComplexIq;
    }
    return SignalFormat::Unknown;
}

const char* signalUnitKey(SignalUnit unit)
{
    switch (unit) {
    case SignalUnit::Dbuv: return "dbuv";
    case SignalUnit::Dbm: return "dbm";
    case SignalUnit::Dbf:
    default: return "dbf";
    }
}

const char* signalUnitName(SignalUnit unit)
{
    switch (unit) {
    case SignalUnit::Dbuv: return "dBuV";
    case SignalUnit::Dbm: return "dBm";
    case SignalUnit::Dbf:
    default: return "dBf";
    }
}

const char* signalUnitDisplayName(SignalUnit unit)
{
    switch (unit) {
    case SignalUnit::Dbuv: return "dB\xC2\xB5V";
    case SignalUnit::Dbm: return "dBm";
    case SignalUnit::Dbf:
    default: return "dBf";
    }
}

bool parseSignalUnit(const std::string& value, SignalUnit* out)
{
    if (out == nullptr) {
        return false;
    }
    std::string low = trim(value);
    for (char& c : low) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    if (low == "dbf" || low == "0") {
        *out = SignalUnit::Dbf;
        return true;
    }
    if (low == "dbuv" || low == "db\xc2\xb5v" || low == "1") {
        *out = SignalUnit::Dbuv;
        return true;
    }
    if (low == "dbm" || low == "2") {
        *out = SignalUnit::Dbm;
        return true;
    }
    return false;
}

double convertSignalFromDbf(double dbf, SignalUnit unit)
{
    if (!std::isfinite(dbf)) {
        return 0.0;
    }
    switch (unit) {
    case SignalUnit::Dbuv: return dbf - 11.2; // Standard FM-DX 75-ohm conversion
    case SignalUnit::Dbm: return dbf - 120.0;
    case SignalUnit::Dbf:
    default: return dbf;
    }
}

bool parseMode(int raw, TunerMode* out)
{
    if (raw < 0 || raw > static_cast<int>(TunerMode::SAM)) {
        return false;
    }
    *out = static_cast<TunerMode>(raw);
    return true;
}

const char* demodName(Demod demod)
{
    switch (demod) {
    case Demod::WFM: return "WFM";
    case Demod::AM: return "AM";
    case Demod::USB: return "USB";
    case Demod::LSB: return "LSB";
    case Demod::CW: return "CW";
    case Demod::RTTY: return "RTTY";
    case Demod::PSK: return "PSK31";
    case Demod::SAM: return "SAM";
    case Demod::NFM: return "NFM";
    default: return "?";
    }
}

const char* demodAtom(Demod demod)
{
    switch (demod) {
    case Demod::WFM: return "wfm";
    case Demod::AM: return "am";
    case Demod::USB: return "usb";
    case Demod::LSB: return "lsb";
    case Demod::CW: return "cw";
    case Demod::RTTY: return "rtty";
    case Demod::PSK: return "psk";
    case Demod::SAM: return "sam";
    case Demod::NFM: return "nfm";
    default: return "am";
    }
}

bool parseDemod(const std::string& name, Demod* out)
{
    std::string lower;
    lower.reserve(name.size());
    for (char ch : name) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (lower == "wfm" || lower == "fm") { *out = Demod::WFM; return true; }
    if (lower == "am") { *out = Demod::AM; return true; }
    if (lower == "usb") { *out = Demod::USB; return true; }
    if (lower == "lsb") { *out = Demod::LSB; return true; }
    if (lower == "cw") { *out = Demod::CW; return true; }
    if (lower == "rtty") { *out = Demod::RTTY; return true; }
    if (lower == "psk" || lower == "psk31") { *out = Demod::PSK; return true; }
    if (lower == "sam") { *out = Demod::SAM; return true; }
    if (lower == "nfm") { *out = Demod::NFM; return true; }
    return false;
}

const char* bandName(Band band)
{
    switch (band) {
    case Band::FM: return "FM";
    case Band::LW: return "LW";
    case Band::MW: return "MW";
    case Band::SW: return "SW";
    case Band::OIRT: return "OIRT";
    case Band::AIR: return "AIR";
    default: return "FM";
    }
}

bool parseBand(const std::string& name, Band* out)
{
    if (name == "FM" || name == "fm") { *out = Band::FM; return true; }
    if (name == "LW" || name == "lw") { *out = Band::LW; return true; }
    if (name == "MW" || name == "mw" || name == "AM" || name == "am") {
        *out = Band::MW;
        return true;
    }
    if (name == "SW" || name == "sw") { *out = Band::SW; return true; }
    if (name == "OIRT" || name == "oirt") { *out = Band::OIRT; return true; }
    if (name == "AIR" || name == "air") { *out = Band::AIR; return true; }
    return false;
}

const char* rawModeName(RawMode mode)
{
    switch (mode) {
    case RawMode::IQ: return "iq";
    case RawMode::DISC: return "disc";
    case RawMode::Off:
    default: return "off";
    }
}

bool parseRawMode(const std::string& name, RawMode* out)
{
    std::string lower;
    for (char ch : name) {
        lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(ch))));
    }
    if (lower == "off" || lower == "normal" || lower == "none") {
        *out = RawMode::Off;
        return true;
    }
    if (lower == "iq") { *out = RawMode::IQ; return true; }
    if (lower == "disc") { *out = RawMode::DISC; return true; }
    return false;
}

const char* discProfileName(DiscProfile profile)
{
    switch (profile) {
    case DiscProfile::Auto: return "auto";
    case DiscProfile::Nfm12: return "nfm12";
    case DiscProfile::Nfm17: return "nfm17";
    case DiscProfile::Fm28: return "fm28";
    case DiscProfile::Fm32: return "fm32";
    case DiscProfile::Fm36: return "fm36";
    case DiscProfile::Fm42: return "fm42";
    case DiscProfile::Fm48: return "fm48";
    case DiscProfile::Off:
    default: return "off";
    }
}

bool parseDiscProfile(const std::string& name, DiscProfile* out)
{
    if (name == "off") { *out = DiscProfile::Off; return true; }
    if (name == "auto") { *out = DiscProfile::Auto; return true; }
    if (name == "nfm12") { *out = DiscProfile::Nfm12; return true; }
    if (name == "nfm17") { *out = DiscProfile::Nfm17; return true; }
    if (name == "fm28") { *out = DiscProfile::Fm28; return true; }
    if (name == "fm32") { *out = DiscProfile::Fm32; return true; }
    if (name == "fm36") { *out = DiscProfile::Fm36; return true; }
    if (name == "fm42") { *out = DiscProfile::Fm42; return true; }
    if (name == "fm48") { *out = DiscProfile::Fm48; return true; }
    return false;
}

std::string commandMode(TunerMode mode)
{
    return "M" + std::to_string(static_cast<int>(mode));
}

std::string commandTune(uint32_t freq_khz, std::optional<int> fine_10hz)
{
    std::string line = "T" + std::to_string(freq_khz);
    if (fine_10hz.has_value()) {
        line += "," + std::to_string(*fine_10hz);
    }
    return line;
}

std::string commandFine(int fine_10hz)
{
    return "E" + std::to_string(fine_10hz);
}

std::string commandSsbAgc(bool fast)
{
    return std::string("L") + (fast ? "1" : "0");
}

std::string commandCalibrationPpm(int ppm)
{
    return "O" + std::to_string(ppm);
}

std::string commandNarrowPitch(int hz)
{
    return "N" + std::to_string(hz);
}

std::string commandBandwidth(int value)
{
    return "W" + std::to_string(value);
}

std::string commandVolume(int volume)
{
    return "Y" + std::to_string(volume);
}

std::string commandDeemphasis(int value)
{
    return "D" + std::to_string(value);
}

std::string commandAgc(int agc)
{
    return "A" + std::to_string(agc);
}

std::string commandOutputMode(int mode)
{
    return "B" + std::to_string(mode);
}

std::string commandSquelch(int squelch)
{
    return "Q" + std::to_string(squelch);
}

std::string commandQualityInterval(int ms)
{
    return "I" + std::to_string(ms);
}

std::string commandAntenna(int antenna)
{
    return "Z" + std::to_string(antenna);
}

std::string commandEqIms(bool eq, bool ims, std::optional<bool> nr)
{
    std::string line = "G";
    line += eq ? '1' : '0';
    line += ims ? '1' : '0';
    if (nr.has_value()) {
        line += *nr ? '1' : '0';
    }
    return line;
}

std::string commandScanFrom(uint32_t from_khz)
{
    return "Sa" + std::to_string(from_khz);
}

std::string commandScanTo(uint32_t to_khz)
{
    return "Sb" + std::to_string(to_khz);
}

std::string commandScanStep(uint32_t step_khz)
{
    return "Sc" + std::to_string(step_khz);
}

std::string commandScanBandwidth(int bandwidth_hz)
{
    return "Sw" + std::to_string(bandwidth_hz);
}

std::string commandScanStart(bool repeat)
{
    return repeat ? "Sm" : "S";
}

std::string commandScanStop()
{
    // FMDX / XDR firmware cancels scan/seek on an empty line; the reference
    // web console uses x. RadioController::stopScan sends both compatibly.
    return "";
}

std::string commandSeek(int direction)
{
    if (direction != 1 && direction != 2) {
        return {};
    }
    return "C" + std::to_string(direction);
}

std::string commandAutoSquelch(std::optional<bool> enabled)
{
    if (!enabled.has_value()) {
        return "H";
    }
    return std::string("H") + (*enabled ? "1" : "0");
}

std::string commandScanSensitivity(int sensitivity)
{
    if (sensitivity < 1 || sensitivity > 30) {
        return {};
    }
    return "I" + std::to_string(sensitivity);
}

std::string commandDxScan(std::optional<bool> enabled)
{
    if (!enabled.has_value()) {
        return "J";
    }
    return std::string("J") + (*enabled ? "1" : "0");
}

std::string commandScanHold(int hold)
{
    if (hold < 0 || hold > 30) {
        return {};
    }
    return "K" + std::to_string(hold);
}

std::string commandScanFilter(int filter_code)
{
    return "Sf" + std::to_string(filter_code);
}

std::string commandScanAntenna(int antenna)
{
    return "Sz" + std::to_string(antenna);
}

std::string commandFilterIndex(int index)
{
    return "F" + std::to_string(index);
}

std::string commandAlignmentDb(int db)
{
    if (db < 0) {
        db = 0;
    }
    db = ((db + 3) / 6) * 6;
    if (db > 36) {
        db = 36;
    }
    return "V" + std::to_string(db);
}

std::string commandStatusDump()
{
    return "V?";
}

std::string commandDebugSnapshot()
{
    return "VQ";
}

std::string commandExtCap()
{
    return "@CAP";
}

std::string commandExtMode(Demod demod)
{
    return std::string("@MODE,") + demodAtom(demod);
}

std::string commandExtDisc(DiscProfile profile)
{
    return std::string("@DISC,") + discProfileName(profile);
}

std::string commandExtModeRaw(RawMode raw_mode, const std::string& disc_profile)
{
    if (raw_mode == RawMode::DISC) {
        if (!disc_profile.empty() && disc_profile != "off" && disc_profile != "auto") {
            return "@MODE,disc," + disc_profile;
        }
        return "@MODE,disc";
    }
    if (raw_mode == RawMode::IQ) {
        return "@MODE,iq";
    }
    return "@MODE,am";
}

std::string commandExtIqLowif12(std::optional<int> bw_khz)
{
    std::string line = "@IQ,lowif12";
    if (bw_khz.has_value()) {
        line += "," + std::to_string(*bw_khz);
    }
    return line;
}

std::string commandExtIqOffset(int offset_hz, std::optional<int> bw_khz)
{
    std::string line = "@IQ,offset," + std::to_string(offset_hz);
    if (bw_khz.has_value()) {
        line += "," + std::to_string(*bw_khz);
    }
    return line;
}

std::string commandExtIqZeroIf(std::optional<int> bw_khz)
{
    std::string line = "@IQ,iq0";
    if (bw_khz.has_value()) {
        line += "," + std::to_string(*bw_khz);
    }
    return line;
}

std::string commandExtIqOff()
{
    return "@IQ,off";
}

std::string commandExtBand(Band band)
{
    return std::string("@BAND,") + bandName(band);
}

std::string commandExtTuneHz(uint32_t freq_hz)
{
    return "@TUNE," + std::to_string(freq_hz);
}

std::string commandExtFilterAm(int choice)
{
    return "@FILTER,am:" + std::to_string(choice);
}

std::string commandExtFilterFm(int bw_khz)
{
    return "@FILTER,fm:" + std::to_string(bw_khz);
}

std::string commandExtBandwidth(uint32_t hz)
{
    return "@BW," + std::to_string(hz);
}

std::string commandExtStep(uint32_t hz)
{
    return "@STEP," + std::to_string(hz);
}

std::string commandExtMuteTune(bool no_mute)
{
    return std::string("@MUTE_TUNE,") + (no_mute ? "1" : "0");
}

std::string commandExtSsbAgc(bool fast)
{
    return std::string("@SSB_AGC,") + (fast ? "fast" : "slow");
}

std::string commandExtSamSide(int side)
{
    const char* value = side == 1 ? "usb" : (side == 2 ? "lsb" : "both");
    return std::string("@SAM_SIDE,") + value;
}

std::string commandExtPolar(int mode)
{
    const char* value = mode == 1 ? "1" : (mode == 2 ? "mono" : "0");
    return std::string("@POLAR,") + value;
}

std::string commandExtFmsi(std::optional<bool> enabled)
{
    if (!enabled.has_value()) {
        return "@FMSI";
    }
    return std::string("@FMSI,") + (*enabled ? "1" : "0");
}

std::string commandExtDecoder(const std::string& mode, int rtty_mode, bool reverse,
                              int pitch_hz)
{
    std::string line = "@DECODER," + mode;
    if (mode != "off") {
        line += "," + std::to_string(rtty_mode) + "," + (reverse ? "1" : "0") + "," +
                std::to_string(pitch_hz);
    }
    return line;
}

std::string commandVersionInfo() { return "VI"; }
std::string commandDisconnect() { return "X"; }

namespace {

inline uint32_t rol32(uint32_t value, unsigned bits)
{
    return (value << bits) | (value >> (32U - bits));
}

} // namespace

std::string sha1Hex(const std::string& data)
{
    uint32_t h0 = 0x67452301U;
    uint32_t h1 = 0xEFCDAB89U;
    uint32_t h2 = 0x98BADCFEU;
    uint32_t h3 = 0x10325476U;
    uint32_t h4 = 0xC3D2E1F0U;

    const uint64_t bit_len = static_cast<uint64_t>(data.size()) * 8ULL;
    std::vector<uint8_t> msg(data.begin(), data.end());
    msg.push_back(0x80U);
    while ((msg.size() % 64U) != 56U) {
        msg.push_back(0x00U);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFFU));
    }

    for (size_t chunk = 0; chunk < msg.size(); chunk += 64U) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i) {
            const size_t idx = chunk + static_cast<size_t>(i) * 4U;
            w[i] = (static_cast<uint32_t>(msg[idx]) << 24) |
                   (static_cast<uint32_t>(msg[idx + 1]) << 16) |
                   (static_cast<uint32_t>(msg[idx + 2]) << 8) |
                   static_cast<uint32_t>(msg[idx + 3]);
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1U);
        }

        uint32_t a = h0;
        uint32_t b = h1;
        uint32_t c = h2;
        uint32_t d = h3;
        uint32_t e = h4;

        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0;
            uint32_t k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            const uint32_t temp = rol32(a, 5U) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol32(b, 30U);
            b = a;
            a = temp;
        }

        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    static const char kHex[] = "0123456789abcdef";
    const uint32_t words[5] = {h0, h1, h2, h3, h4};
    std::string out;
    out.reserve(40);
    for (uint32_t word : words) {
        for (int shift = 28; shift >= 0; shift -= 4) {
            out.push_back(kHex[(word >> shift) & 0x0FU]);
        }
    }
    return out;
}

std::string xdrTcpAuthHash(const std::string& salt, const std::string& password)
{
    return sha1Hex(salt + password);
}

std::string sanitizeUtf8(const std::string& input)
{
    std::string out;
    out.reserve(input.size());
    const size_t n = input.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c0 = static_cast<unsigned char>(input[i]);
        if (c0 == 0x00) {
            out.push_back('?');
            ++i;
        } else if (c0 < 0x80) {
            out.push_back(static_cast<char>(c0));
            ++i;
        } else if ((c0 & 0xE0) == 0xC0 && i + 1 < n) {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const uint32_t cp = ((c0 & 0x1FU) << 6) | (c1 & 0x3FU);
            if ((c1 & 0xC0) == 0x80 && cp >= 0x80U) {
                out.push_back(static_cast<char>(c0));
                out.push_back(static_cast<char>(c1));
                i += 2;
            } else {
                out.push_back('?');
                ++i;
            }
        } else if ((c0 & 0xF0) == 0xE0 && i + 2 < n) {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(input[i + 2]);
            const uint32_t cp = ((c0 & 0x0FU) << 12) | ((c1 & 0x3FU) << 6) | (c2 & 0x3FU);
            if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && cp >= 0x800U &&
                !(cp >= 0xD800U && cp <= 0xDFFFU)) {
                out.push_back(static_cast<char>(c0));
                out.push_back(static_cast<char>(c1));
                out.push_back(static_cast<char>(c2));
                i += 3;
            } else {
                out.push_back('?');
                ++i;
            }
        } else if ((c0 & 0xF8) == 0xF0 && i + 3 < n) {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(input[i + 2]);
            const unsigned char c3 = static_cast<unsigned char>(input[i + 3]);
            const uint32_t cp = ((c0 & 0x07U) << 18) | ((c1 & 0x3FU) << 12) |
                                ((c2 & 0x3FU) << 6) | (c3 & 0x3FU);
            if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80 &&
                cp >= 0x10000U && cp <= 0x10FFFFU) {
                out.push_back(static_cast<char>(c0));
                out.push_back(static_cast<char>(c1));
                out.push_back(static_cast<char>(c2));
                out.push_back(static_cast<char>(c3));
                i += 4;
            } else {
                out.push_back('?');
                ++i;
            }
        } else {
            out.push_back('?');
            ++i;
        }
    }
    return out;
}

std::vector<uint16_t> utf8ToUtf16(const std::string& input)
{
    std::vector<uint16_t> out;
    out.reserve(input.size());
    constexpr uint16_t kReplacement = 0xFFFDU;
    const size_t n = input.size();
    size_t i = 0;
    while (i < n) {
        const unsigned char c0 = static_cast<unsigned char>(input[i]);
        if (c0 == 0x00) {
            out.push_back(kReplacement);
            ++i;
        } else if (c0 < 0x80) {
            out.push_back(static_cast<uint16_t>(c0));
            ++i;
        } else if ((c0 & 0xE0) == 0xC0 && i + 1 < n) {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const uint32_t cp = ((c0 & 0x1FU) << 6) | (c1 & 0x3FU);
            if ((c1 & 0xC0) == 0x80 && cp >= 0x80U) {
                out.push_back(static_cast<uint16_t>(cp));
                i += 2;
            } else {
                out.push_back(kReplacement);
                ++i;
            }
        } else if ((c0 & 0xF0) == 0xE0 && i + 2 < n) {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(input[i + 2]);
            const uint32_t cp = ((c0 & 0x0FU) << 12) | ((c1 & 0x3FU) << 6) | (c2 & 0x3FU);
            if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && cp >= 0x800U &&
                !(cp >= 0xD800U && cp <= 0xDFFFU)) {
                out.push_back(static_cast<uint16_t>(cp));
                i += 3;
            } else {
                out.push_back(kReplacement);
                ++i;
            }
        } else if ((c0 & 0xF8) == 0xF0 && i + 3 < n) {
            const unsigned char c1 = static_cast<unsigned char>(input[i + 1]);
            const unsigned char c2 = static_cast<unsigned char>(input[i + 2]);
            const unsigned char c3 = static_cast<unsigned char>(input[i + 3]);
            const uint32_t cp = ((c0 & 0x07U) << 18) | ((c1 & 0x3FU) << 12) |
                                ((c2 & 0x3FU) << 6) | (c3 & 0x3FU);
            if ((c1 & 0xC0) == 0x80 && (c2 & 0xC0) == 0x80 && (c3 & 0xC0) == 0x80 &&
                cp >= 0x10000U && cp <= 0x10FFFFU) {
                const uint32_t v = cp - 0x10000U;
                out.push_back(static_cast<uint16_t>(0xD800U + (v >> 10)));
                out.push_back(static_cast<uint16_t>(0xDC00U + (v & 0x3FFU)));
                i += 4;
            } else {
                out.push_back(kReplacement);
                ++i;
            }
        } else {
            out.push_back(kReplacement);
            ++i;
        }
    }
    return out;
}

std::string commandAudioInfo() { return "AI"; }
std::string commandAudioDiagnostics() { return "AD"; }
std::string commandAudioProfileSet(const std::string& profile, bool clear)
{
    return clear ? "AS," : "AS," + profile;
}
std::string commandTefConfigInfo() { return "TI"; }
std::string commandTefXtalSet(int xtal_type, bool clear)
{
    return clear ? "TS," : "TS," + std::to_string(xtal_type);
}
std::string commandAuthStatus() { return "PI"; }
std::string commandAuthResetPassword() { return "PR"; }
std::string commandSettingsInfo() { return "SI"; }
std::string commandSettingsReset() { return "SR"; }
std::string commandWifiInfo() { return "WI"; }
std::string commandWifiPower(int mode)
{
    return "WE," + std::to_string(mode);
}
std::string commandWifiMode(const std::string& mode)
{
    return "WM," + mode;
}
std::string commandWifiCredentials(const std::string& ssid, const std::string& password)
{
    return "WF," + ssid + "," + password;
}
std::string commandWifiClear() { return "WC"; }
std::string commandBleInfo() { return "BI"; }
std::string commandBleEnable(bool enabled)
{
    return std::string("BE,") + (enabled ? "1" : "0");
}
std::string commandNetAudioInfo() { return "OI"; }
std::string commandTcpInfo() { return "NI"; }
std::string commandTcpEnable(bool enabled)
{
    return std::string("NE,") + (enabled ? "1" : "0");
}
std::string commandTcpPassword(const std::string& password)
{
    return "NP," + password;
}
std::string commandTcpPort(uint16_t port)
{
    return "NT," + std::to_string(port);
}
std::string commandNetAudioEnable(bool enabled)
{
    return std::string("OE,") + (enabled ? "1" : "0");
}
std::string commandNetAudioHost(const std::string& host)
{
    return "OH," + host;
}
std::string commandNetAudioPort(uint16_t port)
{
    return "OP," + std::to_string(port);
}
std::string commandNetAudioTestTone(bool enabled)
{
    return std::string("OT,") + (enabled ? "1" : "0");
}
std::string commandRtspInfo() { return "RI"; }
std::string commandRtspEnable(bool enabled)
{
    return std::string("RE,") + (enabled ? "1" : "0");
}
std::string commandRtspPort(uint16_t port)
{
    return "RP," + std::to_string(port);
}

namespace {

std::vector<WireEvent> parseExtLine(const std::string& line)
{
    std::vector<WireEvent> events;
    auto tokens = split(line, ',');
    if (tokens.empty() || tokens[0].size() < 2) {
        return events;
    }
    std::string cmd = tokens[0];
    for (char& ch : cmd) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }
    WireEvent ev;
    if (cmd == "@CAP") {
        ev.type = WireEvent::Type::ExtCapability;
        ev.text = clampText(line, kMaxExtText);
        size_t start_idx = 1;
        if (tokens.size() >= 2 && tokens[1].find('=') == std::string::npos &&
            !tokens[1].empty()) {
            ev.cap_group = clampText(tokens[1], kMaxFieldKey);
            start_idx = 2;
        }
        for (size_t i = start_idx; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
            size_t eq = tokens[i].find('=');
            if (eq == std::string::npos || eq == 0 || eq > kMaxFieldKey) {
                continue;
            }
            ev.fields.emplace_back(tokens[i].substr(0, eq),
                                   clampText(tokens[i].substr(eq + 1), kMaxFieldValue));
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@MODE") {
        ev.type = WireEvent::Type::ExtMode;
        if (tokens.size() >= 2) {
            ev.text = clampText(tokens[1], kMaxFieldValue);
            if (tokens[1] == "disc" || tokens[1] == "DISC") {
                ev.raw_mode = RawMode::DISC;
                if (tokens.size() >= 3) {
                    DiscProfile profile = DiscProfile::Auto;
                    if (parseDiscProfile(tokens[2], &profile)) {
                        ev.disc_profile = profile;
                    }
                }
            } else if (tokens[1] == "iq" || tokens[1] == "IQ") {
                ev.raw_mode = RawMode::IQ;
                if (tokens.size() >= 3) {
                    int bw = 0;
                    if (parseInt(tokens[2], &bw) && bw > 0 && bw <= 1000) {
                        ev.bw_khz = bw;
                    }
                }
            } else {
                ev.raw_mode = RawMode::Off;
                Demod demod = Demod::WFM;
                if (parseDemod(tokens[1], &demod)) {
                    ev.demod = demod;
                }
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@DISC") {
        ev.type = WireEvent::Type::ExtDisc;
        if (tokens.size() >= 2) {
            ev.text = tokens[1];
            DiscProfile profile = DiscProfile::Off;
            if (parseDiscProfile(tokens[1], &profile)) {
                ev.disc_profile = profile;
                ev.raw_mode = profile == DiscProfile::Off ? RawMode::Off : RawMode::DISC;
                ev.signal_format =
                    profile == DiscProfile::Off ? SignalFormat::RealAf : SignalFormat::RealDisc;
            }
            for (size_t i = 2; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
                size_t eq = tokens[i].find('=');
                if (eq == std::string::npos || eq == 0 || eq > kMaxFieldKey) {
                    continue;
                }
                std::string key = tokens[i].substr(0, eq);
                std::string val = clampText(tokens[i].substr(eq + 1), kMaxFieldValue);
                ev.fields.emplace_back(key, val);
                int v = 0;
                if (key == "fmt") {
                    const SignalFormat sf = parseSignalFormat(val);
                    if (sf != SignalFormat::Unknown) ev.signal_format = sf;
                } else if (key == "fs" && parseInt(val, &v) && v > 0) {
                    ev.sample_rate_hz = v;
                } else if (key == "bw" && parseInt(val, &v) && v > 0) {
                    ev.bw_hz = v <= 100 ? v * 1000 : v;
                    ev.bw_khz = v <= 100 ? v : v / 1000;
                } else if (key == "draft" && parseInt(val, &v)) {
                    ev.flag2 = v != 0;
                }
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@BAND") {
        ev.type = WireEvent::Type::ExtBand;
        if (tokens.size() >= 2) {
            ev.text = tokens[1];
            Band band = Band::FM;
            if (parseBand(tokens[1], &band)) {
                ev.band = band;
            }
        }
        if (tokens.size() >= 3) {
            uint32_t hz = 0;
            if (parseUint(tokens[2], &hz)) {
                ev.freq_hz = hz;
                ev.freq_khz = hz / 1000U;
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@TUNE") {
        ev.type = WireEvent::Type::ExtTune;
        if (tokens.size() >= 2) {
            uint32_t hz = 0;
            if (parseUint(tokens[1], &hz)) {
                ev.freq_hz = hz;
                ev.freq_khz = hz / 1000U;
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@FILTER") {
        ev.type = WireEvent::Type::ExtFilter;
        if (tokens.size() >= 2) {
            std::string kind = tokens[1];
            std::string value_text;
            size_t colon = kind.find(':');
            if (colon != std::string::npos) {
                value_text = kind.substr(colon + 1);
                kind = kind.substr(0, colon);
            } else if (tokens.size() >= 3) {
                value_text = tokens[2];
            }
            ev.text = kind;
            int v = 0;
            if (parseInt(value_text, &v)) {
                ev.value = v;
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@BW" || cmd == "@STEP" || cmd == "@MUTE_TUNE" || cmd == "@FMSI" ||
        cmd == "@SAM_SIDE" || cmd == "@POLAR" || cmd == "@SSB_AGC") {
        if (cmd == "@BW") ev.type = WireEvent::Type::ExtBandwidth;
        else if (cmd == "@STEP") ev.type = WireEvent::Type::ExtStep;
        else if (cmd == "@MUTE_TUNE") ev.type = WireEvent::Type::ExtMuteTune;
        else if (cmd == "@FMSI") ev.type = WireEvent::Type::ExtFmsi;
        else if (cmd == "@SAM_SIDE") ev.type = WireEvent::Type::ExtSamSide;
        else if (cmd == "@POLAR") ev.type = WireEvent::Type::ExtPolar;
        else ev.type = WireEvent::Type::ExtSsbAgc;
        if (tokens.size() >= 2) {
            ev.text = tokens[1];
            int v = 0;
            if (parseInt(tokens[1], &v)) {
                ev.value = v;
            } else if (tokens[1] == "fast") {
                ev.value = 1;
            } else if (tokens[1] == "slow") {
                ev.value = 0;
            } else if (tokens[1] == "usb") {
                ev.value = 1;
            } else if (tokens[1] == "lsb") {
                ev.value = 2;
            } else if (tokens[1] == "mono") {
                ev.value = 2;
            } else if (tokens[1] == "both") {
                ev.value = 0;
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@DECODER") {
        ev.type = WireEvent::Type::ExtDecoder;
        if (tokens.size() >= 2 && !tokens[1].empty()) {
            ev.text = tokens[1];
        } else {
            ev.text = "off";
        }
        int v = 0;
        if (tokens.size() >= 3 && parseInt(tokens[2], &v)) ev.value = v;
        if (tokens.size() >= 4 && parseInt(tokens[3], &v)) ev.value2 = v;
        if (tokens.size() >= 5 && parseInt(tokens[4], &v)) ev.value3 = v;
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@DEC") {
        ev.type = WireEvent::Type::ExtDecoderText;
        size_t first = line.find(',');
        size_t second = first == std::string::npos ? std::string::npos : line.find(',', first + 1);
        if (first != std::string::npos) {
            ev.text = second == std::string::npos
                          ? clampText(line.substr(first + 1), kMaxExtText)
                          : clampText(line.substr(first + 1, second - first - 1), kMaxExtText);
            ev.text2 = second == std::string::npos
                           ? std::string()
                           : clampText(line.substr(second + 1), kMaxExtText);
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@IQ") {
        ev.type = WireEvent::Type::ExtIq;
        if (tokens.size() >= 2) {
            ev.text = tokens[1];
            if (tokens[1] == "off") {
                ev.raw_mode = RawMode::Off;
                ev.signal_format = SignalFormat::RealAf;
            } else {
                ev.raw_mode = RawMode::IQ;
                if (tokens[1] == "lowif12" || tokens[1] == "if12") {
                    ev.signal_format = SignalFormat::RealIf;
                }
            }
            for (size_t i = 2; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
                size_t eq = tokens[i].find('=');
                if (eq == std::string::npos || eq == 0 || eq > kMaxFieldKey) {
                    continue;
                }
                std::string key = tokens[i].substr(0, eq);
                std::string val = clampText(tokens[i].substr(eq + 1), kMaxFieldValue);
                ev.fields.emplace_back(key, val);
                if (key == "fmt") {
                    const SignalFormat sf = parseSignalFormat(val);
                    if (sf != SignalFormat::Unknown) ev.signal_format = sf;
                    continue;
                }
                int v = 0;
                if (!parseInt(val, &v)) {
                    continue;
                }
                if (key == "offset") {
                    ev.offset_hz = v;
                    if (ev.center_hz == 0) ev.center_hz = v;
                } else if (key == "center") {
                    ev.center_hz = v;
                    if (ev.offset_hz == 0) ev.offset_hz = v;
                } else if (key == "fs" && v > 0) {
                    ev.sample_rate_hz = v;
                } else if (key == "bw" && v > 0) {
                    ev.bw_hz = v <= 100 ? v * 1000 : v;
                    ev.bw_khz = v <= 100 ? v : v / 1000;
                } else if (key == "experimental") {
                    ev.flag = v != 0;
                } else if (key == "draft") {
                    ev.flag2 = v != 0;
                }
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@SIG") {
        ev.type = WireEvent::Type::ExtSig;
        if (tokens.size() >= 2) {
            ev.text = clampText(tokens[1], kMaxFieldValue);
            if (tokens[1] == "off") {
                ev.raw_mode = RawMode::Off;
                ev.signal_format = SignalFormat::RealAf;
            } else if (tokens[1] == "disc") {
                ev.raw_mode = RawMode::DISC;
                ev.signal_format = SignalFormat::RealDisc;
            } else if (tokens[1] == "if12" || tokens[1] == "lowif12") {
                ev.raw_mode = RawMode::IQ;
                ev.signal_format = SignalFormat::RealIf;
            } else if (tokens[1] == "iq" || tokens[1] == "iq40") {
                ev.raw_mode = RawMode::IQ;
                ev.signal_format = SignalFormat::ComplexIq;
            }
            for (size_t i = 2; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
                size_t eq = tokens[i].find('=');
                if (eq == std::string::npos || eq == 0 || eq > kMaxFieldKey) {
                    continue;
                }
                std::string key = tokens[i].substr(0, eq);
                std::string val = clampText(tokens[i].substr(eq + 1), kMaxFieldValue);
                ev.fields.emplace_back(key, val);
                if (key == "fmt") {
                    const SignalFormat sf = parseSignalFormat(val);
                    if (sf != SignalFormat::Unknown) ev.signal_format = sf;
                } else if (key == "profile") {
                    DiscProfile prof = DiscProfile::Off;
                    if (parseDiscProfile(val, &prof)) ev.disc_profile = prof;
                } else if (key == "sub") {
                    ev.text2 = val;
                } else {
                    int v = 0;
                    if (!parseInt(val, &v)) continue;
                    if (key == "fs" && v > 0) {
                        ev.sample_rate_hz = v;
                    } else if (key == "center" || key == "offset") {
                        ev.center_hz = v;
                        ev.offset_hz = v;
                    } else if (key == "bw" && v > 0) {
                        ev.bw_hz = v <= 100 ? v * 1000 : v;
                        ev.bw_khz = v <= 100 ? v : v / 1000;
                    } else if (key == "draft") {
                        ev.flag2 = v != 0;
                    } else if (key == "experimental") {
                        ev.flag = v != 0;
                    }
                }
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@ERR") {
        ev.type = WireEvent::Type::ExtError;
        ev.error = tokens.size() >= 2 ? tokens[1] : "unknown";
        events.push_back(std::move(ev));
        return events;
    }
    ev.type = WireEvent::Type::Raw;
    ev.text = line;
    events.push_back(std::move(ev));
    return events;
}

} // namespace

std::vector<WireEvent> parseLine(const std::string& raw_line)
{
    std::vector<WireEvent> events;
    if (raw_line.empty()) {
        return events;
    }
    if (raw_line.find('\0') != std::string::npos) {
        return events;
    }
    if (raw_line.size() > kMaxLineLength) {
        WireEvent ev = eventOf(WireEvent::Type::Raw);
        ev.text = clampText(raw_line, 128);
        events.push_back(std::move(ev));
        return events;
    }
    const std::string line = trim(raw_line);
    if (line.empty()) {
        return events;
    }
    if (line == "OK") {
        events.push_back(eventOf(WireEvent::Type::Ok));
        return events;
    }
    if (line[0] == '@') {
        return parseExtLine(line);
    }

    const char code = line[0];
    const std::string rest = line.substr(1);
    const std::string trimmed_rest = trim(rest);

    switch (code) {
    case 'X':
        events.push_back(eventOf(WireEvent::Type::Disconnect));
        return events;

    case 'a': {
        if (trimmed_rest == "0") {
            events.push_back(eventOf(WireEvent::Type::TcpAuthFailed));
            return events;
        }
        if (trimmed_rest == "1") {
            events.push_back(eventOf(WireEvent::Type::TcpGuestMode));
            return events;
        }
        WireEvent ev = eventOf(WireEvent::Type::Raw);
        ev.text = line;
        events.push_back(ev);
        return events;
    }

    case 'o': {
        auto parts = split(trimmed_rest, ',');
        int auth_users = 0;
        int guest_users = 0;
        if (parts.size() >= 2 && parseInt(trim(parts[0]), &auth_users) &&
            parseInt(trim(parts[1]), &guest_users)) {
            WireEvent ev = eventOf(WireEvent::Type::TcpOnlineUsers);
            ev.value = std::max(0, auth_users);
            ev.value2 = std::max(0, guest_users);
            events.push_back(ev);
            return events;
        }
        WireEvent ev = eventOf(WireEvent::Type::Raw);
        ev.text = line;
        events.push_back(ev);
        return events;
    }

    case 'E': {
        if (!trimmed_rest.empty() && trimmed_rest[0] == '_') {
            WireEvent ev = eventOf(WireEvent::Type::Error);
            ev.error = trimmed_rest.substr(1);
            events.push_back(ev);
            return events;
        }
        int fine = 0;
        if (parseInt(trimmed_rest, &fine)) {
            WireEvent ev = eventOf(WireEvent::Type::Fine);
            ev.fine_10hz = fine;
            events.push_back(ev);
        } else {
            WireEvent ev = eventOf(WireEvent::Type::Error);
            ev.error = trimmed_rest;
            events.push_back(ev);
        }
        return events;
    }

    case 'M': {
        int raw_mode = 0;
        TunerMode mode = TunerMode::FM;
        if (parseInt(trimmed_rest, &raw_mode) && parseMode(raw_mode, &mode)) {
            WireEvent ev = eventOf(WireEvent::Type::Mode);
            ev.mode = mode;
            events.push_back(ev);
        } else {
            WireEvent ev = eventOf(WireEvent::Type::Raw);
            ev.text = line;
            events.push_back(ev);
        }
        return events;
    }

    case 'T': {
        auto parts = split(trimmed_rest, ',');
        uint32_t freq = 0;
        if (!parts.empty() && parseUint(trim(parts[0]), &freq)) {
            WireEvent ev = eventOf(WireEvent::Type::Frequency);
            ev.freq_khz = freq;
            if (parts.size() > 1) {
                uint32_t step = 0;
                if (parseUint(trim(parts[1]), &step) && step > 0) {
                    ev.step_khz = step;
                }
            }
            events.push_back(ev);
        } else {
            WireEvent ev = eventOf(WireEvent::Type::Raw);
            ev.text = line;
            events.push_back(ev);
        }
        return events;
    }

    case 'L': {
        int v = 0;
        if (parseInt(trimmed_rest, &v) && (v == 0 || v == 1)) {
            WireEvent ev = eventOf(WireEvent::Type::SsbAgc);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'O': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Calibration);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'N': {
        int v = 0;
        if (parseInt(trimmed_rest, &v) && v >= 200 && v <= 5000) {
            WireEvent ev = eventOf(WireEvent::Type::NarrowPitch);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'W': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Bandwidth);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'Y': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Volume);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'D': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Deemphasis);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'A': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Agc);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'V': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            if (v == 0) {
                events.push_back(eventOf(WireEvent::Type::Alignment));
            } else {
                WireEvent ev = eventOf(WireEvent::Type::AlignmentValue);
                ev.value = v;
                events.push_back(ev);
            }
        } else {
            WireEvent ev = eventOf(WireEvent::Type::Raw);
            ev.text = line;
            events.push_back(ev);
        }
        return events;
    }

    case 'H': {
        int v = 0;
        WireEvent ev = eventOf(WireEvent::Type::AutoSquelch);
        if (!parseInt(trimmed_rest, &v)) {
            v = 0;
        }
        ev.value = v != 0 ? 1 : 0;
        events.push_back(ev);
        return events;
    }

    case 'J': {
        int v = 0;
        WireEvent ev = eventOf(WireEvent::Type::DxScan);
        if (!parseInt(trimmed_rest, &v)) {
            v = 0;
        }
        ev.value = v != 0 ? 1 : 0;
        events.push_back(ev);
        return events;
    }

    case 'K': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::ScanHold);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'B': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::OutputMode);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'Q': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Squelch);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'I': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::QualityInterval);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'Z': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Antenna);
            ev.value = v;
            events.push_back(ev);
        }
        return events;
    }

    case 'F': {
        WireEvent ev = eventOf(WireEvent::Type::Filter);
        ev.text = trimmed_rest;
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            ev.value = v;
        }
        events.push_back(ev);
        return events;
    }

    case 'C': {
        int v = 0;
        if (parseInt(trimmed_rest, &v)) {
            if (v == 0) {
                events.push_back(eventOf(WireEvent::Type::SeekDone));
            } else if (v == 1 || v == 2) {
                WireEvent ev = eventOf(WireEvent::Type::SeekStart);
                ev.value = v;
                events.push_back(ev);
            }
        }
        return events;
    }

    case 'G': {
        if (trimmed_rest.size() >= 2 && (trimmed_rest[0] == '0' || trimmed_rest[0] == '1') &&
            (trimmed_rest[1] == '0' || trimmed_rest[1] == '1')) {
            WireEvent ev = eventOf(WireEvent::Type::EqIms);
            ev.value = trimmed_rest[0] == '1' ? 1 : 0;
            ev.value2 = trimmed_rest[1] == '1' ? 1 : 0;
            if (trimmed_rest.size() >= 3 && (trimmed_rest[2] == '0' || trimmed_rest[2] == '1')) {
                ev.value3 = trimmed_rest[2] == '1' ? 1 : 0;
            } else {
                ev.value3 = -1;
            }
            events.push_back(ev);
        }
        return events;
    }

    case 'S': {
        if (trimmed_rest.empty()) {
            return events;
        }
        const char stereo_ch = trimmed_rest[0];
        auto fields = split(trimmed_rest.substr(1), ',');
        double level = 0.0;
        if (fields.empty() || !parseDouble(trim(fields[0]), &level)) {
            return events;
        }
        WireEvent ev = eventOf(WireEvent::Type::Signal);
        ev.level = level;
        switch (stereo_ch) {
        case 's': ev.stereo = StereoState::Stereo; break;
        case 'S': ev.stereo = StereoState::StereoForcedMono; break;
        case 'M': ev.stereo = StereoState::ForcedMono; break;
        default: ev.stereo = StereoState::Mono; break;
        }
        int v = 0;
        if (fields.size() > 1 && parseInt(trim(fields[1]), &v)) {
            ev.value = v;
        }
        if (fields.size() > 2 && parseInt(trim(fields[2]), &v)) {
            ev.value2 = v;
        }
        if (fields.size() > 3 && parseInt(trim(fields[3]), &v)) {
            ev.value3 = v;
        }
        events.push_back(ev);
        return events;
    }

    case 'P': {
        uint32_t pi = 0;
        if (trimmed_rest.size() >= 4 && parseHexUint(trimmed_rest, &pi, 4)) {
            WireEvent ev = eventOf(WireEvent::Type::Pi);
            ev.pi_hex = pi;
            events.push_back(ev);
        }
        return events;
    }

    case 'R': {
        // Legacy: R<BBBB><CCCC><DDDD><EE>; new: R<AAAA><BBBB><CCCC><DDDD><EE>.
        if (trimmed_rest.size() != 14 && trimmed_rest.size() != 18) {
            return events;
        }
        const size_t offset = trimmed_rest.size() == 18 ? 4 : 0;
        uint32_t b = 0, c = 0, d = 0, err_raw = 0;
        if (!parseHexUint(trimmed_rest.substr(offset, 4), &b, 4) ||
            !parseHexUint(trimmed_rest.substr(offset + 4, 4), &c, 4) ||
            !parseHexUint(trimmed_rest.substr(offset + 8, 4), &d, 4) ||
            !parseHexUint(trimmed_rest.substr(offset + 12, 2), &err_raw, 2)) {
            return events;
        }
        if (trimmed_rest.size() == 18) {
            err_raw = ((err_raw & 0x30U) >> 4) | (err_raw & 0x0CU) |
                      ((err_raw & 0x03U) << 4);
        }
        WireEvent ev = eventOf(WireEvent::Type::Rds);
        ev.rds_b = static_cast<int>(b & 0xFFFFU);
        ev.rds_c = static_cast<int>(c & 0xFFFFU);
        ev.rds_d = static_cast<int>(d & 0xFFFFU);
        ev.rds_err = static_cast<int>(err_raw & 0x3FU);
        events.push_back(ev);
        return events;
    }

    case 'U': {
        if (trimmed_rest == "B") {
            events.push_back(eventOf(WireEvent::Type::ScanBegin));
            return events;
        }
        if (trimmed_rest == "E") {
            events.push_back(eventOf(WireEvent::Type::ScanEnd));
            return events;
        }
        auto parts = split(trimmed_rest, ',');
        for (const auto& part : parts) {
            size_t eq = part.find('=');
            if (eq == std::string::npos || eq == 0) {
                continue;
            }
            uint32_t freq = 0;
            double level = 0.0;
            if (!parseUint(trim(part.substr(0, eq)), &freq) ||
                !parseDouble(trim(part.substr(eq + 1)), &level)) {
                continue;
            }
            WireEvent ev = eventOf(WireEvent::Type::ScanPoint);
            ev.freq_khz = freq;
            ev.level = level;
            events.push_back(ev);
        }
        return events;
    }

    default: {
        WireEvent ev = eventOf(WireEvent::Type::Raw);
        ev.text = line;
        events.push_back(ev);
        return events;
    }
    }
}

std::vector<BandwidthOption> bandwidthOptions(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM:
        return {
            {0, "Auto"},
            {56000, "56 kHz"}, {64000, "64 kHz"}, {72000, "72 kHz"},
            {84000, "84 kHz"}, {97000, "97 kHz"}, {114000, "114 kHz"},
            {133000, "133 kHz"}, {151000, "151 kHz"}, {168000, "168 kHz"},
            {184000, "184 kHz"}, {200000, "200 kHz"}, {217000, "217 kHz"},
            {236000, "236 kHz"}, {254000, "254 kHz"}, {287000, "287 kHz"},
            {311000, "311 kHz"},
            {48000, "48 kHz (narrow)"}, {42000, "42 kHz (narrow)"},
            {36000, "36 kHz (narrow)"}, {32000, "32 kHz (narrow)"},
            {28000, "28 kHz (narrow)"},
        };
    case TunerMode::AM:
    case TunerMode::NFM:
        return {
            {0, "Auto"},
            {3000, "3 kHz"}, {4000, "4 kHz"}, {6000, "6 kHz"}, {8000, "8 kHz"},
            {1800, "1.8 kHz"}, {2000, "2 kHz"}, {2400, "2.4 kHz"},
            {3500, "3.5 kHz"}, {4700, "4.7 kHz"}, {5100, "5.1 kHz"},
            {7000, "7 kHz"}, {10000, "10 kHz"}, {12000, "12 kHz"}, {17000, "17 kHz"},
        };
    case TunerMode::USB:
    case TunerMode::LSB:
        return {
            {0, "Wide (W0)"}, {200, "200 Hz CW/RTTY (W200)"},
            {1500, "1.5 kHz (W1500)"}, {2100, "2.1 kHz (W2100)"},
            {2700, "2.7 kHz (W2700)"},
        };
    case TunerMode::SAM:
        return {
            {0, "Default 4 kHz"}, {3000, "3 kHz (W3000)"}, {4000, "4 kHz (W4000)"},
            {6000, "6 kHz (W6000)"}, {8000, "8 kHz (W8000)"},
        };
    }
    return {};
}

std::vector<BandwidthOption> bandwidthOptionsForDemod(Demod demod)
{
    switch (demod) {
    case Demod::WFM:
        return bandwidthOptions(TunerMode::FM);
    case Demod::AM:
        return bandwidthOptions(TunerMode::AM);
    case Demod::NFM:
        return bandwidthOptions(TunerMode::NFM);
    case Demod::USB:
    case Demod::CW:
    case Demod::RTTY:
    case Demod::PSK:
        return bandwidthOptions(TunerMode::USB);
    case Demod::LSB:
        return bandwidthOptions(TunerMode::LSB);
    case Demod::SAM:
        return bandwidthOptions(TunerMode::SAM);
    default:
        return {};
    }
}

uint32_t defaultFrequencyKhz(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM: return 87500;
    case TunerMode::AM:
    case TunerMode::USB:
    case TunerMode::LSB:
    case TunerMode::NFM:
    case TunerMode::SAM:
    default: return 7000;
    }
}

uint32_t defaultStepKhz(TunerMode mode)
{
    (void)mode;
    return 1;
}

uint32_t defaultScanFromKhz(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM: return 64000;
    default: return 144;
    }
}

uint32_t defaultScanToKhz(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM: return 108000;
    default: return 32766;
    }
}

uint32_t defaultScanStepKhz(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM: return 100;
    case TunerMode::AM:
    case TunerMode::SAM: return 9;
    default: return 5;
    }
}

bool fineTuneSupported(TunerMode mode, uint32_t freq_khz)
{
    switch (mode) {
    case TunerMode::USB:
    case TunerMode::LSB:
    case TunerMode::SAM:
        return true;
    case TunerMode::NFM:
        return freq_khz >= 108000;
    default:
        return false;
    }
}

} // namespace tefconsole::protocol
