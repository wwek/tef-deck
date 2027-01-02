#include "tefdeck/protocol/protocol.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace tefdeck::protocol {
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
constexpr size_t kMaxScanLineLength = 65536;
constexpr size_t kMaxScanPointsPerLine = 8192;
constexpr size_t kMaxTokens = 64;
constexpr size_t kMaxExtFields = 64;
constexpr size_t kMaxFieldKey = 48;
constexpr size_t kMaxFieldValue = 256;
constexpr size_t kMaxExtText = 1024;

std::string stripControlChars(const std::string& input)
{
    std::string out;
    out.reserve(input.size());
    for (unsigned char ch : input) {
        if (ch >= 0x01U && ch <= 0x1FU) {
            continue;
        }
        out.push_back(static_cast<char>(ch));
    }
    return out;
}

bool isScanSweepLine(const std::string& raw_line)
{
    for (unsigned char ch : raw_line) {
        if (std::isspace(ch)) {
            continue;
        }
        return ch == 'U';
    }
    return false;
}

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

const char* protocolModeName(ProtocolMode mode)
{
    switch (mode) {
    case ProtocolMode::StandardXdr: return "standard_xdr";
    case ProtocolMode::Extended: return "extended";
    case ProtocolMode::Probing:
    default: return "probing";
    }
}

const char* modeName(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM: return "FM";
    case TunerMode::AM: return "AM";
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
    if (lower == "real_af" || lower == "af" || lower == "audio" || lower == "off") {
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
    // Layer A strictly accepts M0 (FM) and M1 (AM); M2..M5 are rejected per spec.
    if (raw != 0 && raw != 1) {
        return false;
    }
    *out = (raw == 0) ? TunerMode::FM : TunerMode::AM;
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
    // Layer A strictly emits M0 (FM) or M1 (AM).
    const int code = (mode == TunerMode::FM) ? 0 : 1;
    return "M" + std::to_string(code);
}

std::string commandTune(uint32_t freq_khz, std::optional<int> fine_10hz)
{
    std::string line = "T" + std::to_string(freq_khz);
    if (fine_10hz.has_value()) {
        line += "," + std::to_string(*fine_10hz);
    }
    return line;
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

std::string commandEqIms(bool eq, bool ims, std::optional<bool> /*nr*/)
{
    // Layer A strictly emits 2 binary digits G<eq><ims> (3-digit G<EQ><MPH><NR> is rejected).
    std::string line = "G";
    line += eq ? '1' : '0';
    line += ims ? '1' : '0';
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

std::string commandExtCap()
{
    return "@CAP";
}

std::string commandExtInfo()
{
    return "@INFO";
}

std::string commandExtDiag()
{
    return "@DIAG";
}

std::string commandExtMode(Demod demod)
{
    return std::string("@MODE,") + demodAtom(demod);
}

std::string commandExtSigOff()
{
    return "@SIG,off";
}

std::string commandExtSigDisc(DiscProfile profile)
{
    if (profile == DiscProfile::Off) {
        return "@SIG,off";
    }
    if (profile == DiscProfile::Auto) {
        return "@SIG,disc,fm28";
    }
    return std::string("@SIG,disc,") + discProfileName(profile);
}

std::string commandExtSigIf(std::optional<int> bw_khz)
{
    std::string line = "@SIG,if";
    if (bw_khz.has_value() && *bw_khz > 0) {
        line += "," + std::to_string(*bw_khz);
    }
    return line;
}

std::string commandExtSigIq(const std::string& submode, std::optional<int> bw_khz)
{
    const std::string sub = submode.empty() ? "zero_if" : submode;
    std::string line = "@SIG,iq," + sub;
    // mem 模式由固件自行决定带宽，禁止附带第 4 个带宽参数（否则回 @ERR,arg）。
    if (sub != "mem" && bw_khz.has_value() && *bw_khz > 0) {
        line += "," + std::to_string(*bw_khz);
    }
    return line;
}

std::string commandExtIqRead(std::optional<int> pairs)
{
    if (!pairs.has_value()) {
        return "@IQ,read";
    }
    if (*pairs < 1 || *pairs > 128) {
        return {};
    }
    return "@IQ,read," + std::to_string(*pairs);
}

std::string commandExtIqStream(std::optional<int> blocks)
{
    if (!blocks.has_value()) {
        return "@IQ,stream";
    }
    if (*blocks < 1 || *blocks > 64) {
        return {};
    }
    return "@IQ,stream," + std::to_string(*blocks);
}

std::string commandExtIqStop()
{
    return "@IQ,stop";
}

std::string commandExtBand(Band band)
{
    return std::string("@BAND,") + bandName(band);
}

std::string commandExtTuneHz(uint32_t freq_hz)
{
    return "@TUNE," + std::to_string(freq_hz);
}

std::string commandExtBandwidth(uint32_t hz)
{
    return "@BW," + std::to_string(hz);
}

std::string commandExtOpt(const std::string& key,
                          std::optional<std::string> value)
{
    if (!value.has_value() || value->empty()) {
        return "@OPT," + key;
    }
    return "@OPT," + key + "," + *value;
}

std::string commandExtDecoder(const std::string& mode, int rtty_mode, bool reverse,
                              int pitch_hz)
{
    std::string value = mode;
    if (mode != "off") {
        value += "," + std::to_string(rtty_mode) + "," + (reverse ? "1" : "0") + "," +
                 std::to_string(pitch_hz);
    }
    return commandExtOpt("decoder", value);
}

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
    if (cmd == "@INFO") {
        // @INFO,band=<BAND>,mode=<demod>,freq=<hz>,bw=<hz>,sig=<off|disc|if|iq>,
        //       fmt=<off|real_disc|real_if|complex_iq>,draft=<0|1>[,stage=<n>][,snr=<num>]
        ev.type = WireEvent::Type::ExtInfo;
        ev.text = clampText(line, kMaxExtText);
        for (size_t i = 1; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
            size_t eq = tokens[i].find('=');
            if (eq == std::string::npos || eq == 0 || eq > kMaxFieldKey) {
                continue;
            }
            std::string key = tokens[i].substr(0, eq);
            std::string val = clampText(tokens[i].substr(eq + 1), kMaxFieldValue);
            ev.fields.emplace_back(key, val);
            if (key == "band") {
                Band b = Band::FM;
                if (parseBand(val, &b)) ev.band = b;
            } else if (key == "mode") {
                Demod d = Demod::WFM;
                if (parseDemod(val, &d)) ev.demod = d;
            } else if (key == "freq") {
                uint32_t hz = 0;
                if (parseUint(val, &hz)) {
                    ev.freq_hz = hz;
                    ev.freq_khz = hz / 1000U;
                }
            } else if (key == "bw") {
                int bw = 0;
                if (parseInt(val, &bw) && bw >= 0) {
                    ev.bw_hz = bw;
                }
            } else if (key == "sig") {
                if (val == "off") {
                    ev.raw_mode = RawMode::Off;
                } else if (val == "disc") {
                    ev.raw_mode = RawMode::DISC;
                } else if (val == "if" || val == "iq") {
                    ev.raw_mode = RawMode::IQ;
                }
            } else if (key == "fmt") {
                const SignalFormat sf = parseSignalFormat(val);
                if (sf != SignalFormat::Unknown) ev.signal_format = sf;
            } else if (key == "tap") {
                ev.sig_tap = val;
            } else if (key == "draft") {
                int v = 0;
                if (parseInt(val, &v)) ev.flag2 = (v != 0);
            } else if (key == "stage") {
                int v = 0;
                if (parseInt(val, &v)) ev.value = v;
            } else if (key == "snr") {
                double v = 0.0;
                if (parseDouble(val, &v) && v >= 0.0) {
                    ev.snr_db = v;
                    ev.has_snr = true;
                }
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@DIAG") {
        ev.type = WireEvent::Type::ExtDiag;
        ev.text = clampText(line, kMaxExtText);
        for (size_t i = 1; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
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
        // Pure demod only; obsolete @MODE,iq|disc are rejected as Raw.
        if (tokens.size() >= 2) {
            Demod demod = Demod::WFM;
            if (parseDemod(tokens[1], &demod)) {
                ev.type = WireEvent::Type::ExtMode;
                ev.text = clampText(tokens[1], kMaxFieldValue);
                ev.raw_mode = RawMode::Off;
                ev.demod = demod;
                events.push_back(std::move(ev));
                return events;
            }
        }
        ev.type = WireEvent::Type::Raw;
        ev.text = clampText(line, kMaxExtText);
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
    if (cmd == "@BW") {
        ev.type = WireEvent::Type::ExtBandwidth;
        if (tokens.size() >= 2) {
            ev.text = tokens[1];
            int v = 0;
            if (parseInt(tokens[1], &v)) {
                ev.value = v;
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@OPT") {
        // Unified optional runtime parameter echo and decoder push:
        //   @OPT,decoder,<off|cw|rtty|psk>[,<rtty_mode>,<reverse>,<pitch_hz>]
        //   @OPT,decoder_text,<mode>,<text>
        //   @OPT,<key>[,<applied_val>]
        std::string opt_key_lower = tokens.size() >= 2 ? tokens[1] : std::string();
        for (char& ch : opt_key_lower) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        if (tokens.size() >= 2 && opt_key_lower == "decoder") {
            ev.type = WireEvent::Type::ExtDecoder;
            if (tokens.size() >= 3 && !tokens[2].empty()) {
                ev.text = clampText(tokens[2], kMaxFieldValue);
            } else {
                ev.text = "off";
            }
            int v = 0;
            if (tokens.size() >= 4 && parseInt(tokens[3], &v)) ev.value = v;
            if (tokens.size() >= 5 && parseInt(tokens[4], &v)) ev.value2 = v;
            if (tokens.size() >= 6 && parseInt(tokens[5], &v)) ev.value3 = v;
            events.push_back(std::move(ev));
            return events;
        }
        if (tokens.size() >= 2 && opt_key_lower == "decoder_text") {
            ev.type = WireEvent::Type::ExtDecoderText;
            const size_t first = line.find(',');
            const size_t second = first == std::string::npos ? std::string::npos : line.find(',', first + 1);
            const size_t third = second == std::string::npos ? std::string::npos : line.find(',', second + 1);
            if (second != std::string::npos) {
                ev.text = third == std::string::npos
                              ? clampText(stripControlChars(line.substr(second + 1)), kMaxExtText)
                              : clampText(stripControlChars(line.substr(second + 1, third - second - 1)), kMaxExtText);
                ev.text2 = third == std::string::npos
                               ? std::string()
                               : clampText(stripControlChars(line.substr(third + 1)), kMaxExtText);
            }
            events.push_back(std::move(ev));
            return events;
        }
        ev.type = WireEvent::Type::ExtOpt;
        if (tokens.size() >= 2) {
            ev.text = clampText(tokens[1], kMaxFieldKey);
        }
        if (tokens.size() >= 3) {
            ev.flag = true;
            ev.text2 = clampText(tokens[2], kMaxFieldValue);
            int v = 0;
            if (parseInt(tokens[2], &v)) {
                ev.value = v;
                ev.flag2 = true;
            } else if (tokens[2] == "fast") {
                ev.value = 1;
                ev.flag2 = true;
            } else if (tokens[2] == "slow") {
                ev.value = 0;
                ev.flag2 = true;
            } else if (tokens[2] == "usb") {
                ev.value = 1;
                ev.flag2 = true;
            } else if (tokens[2] == "lsb") {
                ev.value = 2;
                ev.flag2 = true;
            } else if (tokens[2] == "mono") {
                ev.value = 2;
                ev.flag2 = true;
            } else if (tokens[2] == "both") {
                ev.value = 0;
                ev.flag2 = true;
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@SIG") {
        // Unified flat syntax (at most 3 positional segments before key=value echo):
        //   @SIG,off[,fmt=off,...]
        //   @SIG,disc,<profile>[,fmt=real_disc,fs=<hz>,center=<hz>,bw=<hz>,draft=<0|1>]
        //   @SIG,if[,<bw_khz>][,fmt=real_if,fs=<hz>,center=<hz>,bw=<hz>,draft=<0|1>]
        //   @SIG,iq,<zero_if|offset6|offset8|offset12>[,<bw_khz>][,fmt=complex_iq,...]
        ev.type = WireEvent::Type::ExtSig;
        size_t field_start = 2;
        if (tokens.size() >= 2) {
            const std::string& kind = tokens[1];
            ev.text = clampText(kind, kMaxFieldValue);
            if (kind == "off") {
                ev.raw_mode = RawMode::Off;
                ev.signal_format = SignalFormat::RealAf;
            } else if (kind == "disc") {
                ev.raw_mode = RawMode::DISC;
                ev.signal_format = SignalFormat::RealDisc;
                if (tokens.size() >= 3 && tokens[2].find('=') == std::string::npos) {
                    DiscProfile prof = DiscProfile::Off;
                    if (parseDiscProfile(tokens[2], &prof)) {
                        ev.disc_profile = prof;
                    }
                    ev.text2 = clampText(tokens[2], kMaxFieldValue);
                    field_start = 3;
                }
            } else if (kind == "if") {
                ev.raw_mode = RawMode::IQ;
                ev.signal_format = SignalFormat::RealIf;
                ev.text2 = "if";
                if (tokens.size() >= 3 && tokens[2].find('=') == std::string::npos) {
                    int bw = 0;
                    if (parseInt(tokens[2], &bw) && bw > 0 && bw <= 1000) {
                        ev.bw_khz = bw;
                        ev.bw_hz = bw * 1000;
                    }
                    field_start = 3;
                }
            } else if (kind == "iq") {
                ev.raw_mode = RawMode::IQ;
                ev.signal_format = SignalFormat::ComplexIq;
                if (tokens.size() >= 3 && tokens[2].find('=') == std::string::npos) {
                    ev.text2 = clampText(tokens[2], kMaxFieldValue);
                    field_start = 3;
                    if (tokens.size() >= 4 && tokens[3].find('=') == std::string::npos) {
                        int bw = 0;
                        if (parseInt(tokens[3], &bw) && bw > 0 && bw <= 1000) {
                            ev.bw_khz = bw;
                            ev.bw_hz = bw * 1000;
                        }
                        field_start = 4;
                    }
                }
            }
            for (size_t i = field_start; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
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
                } else if (key == "tap") {
                    // 按固件回显值保存 @SIG 采样点（如 tap=i2s_mem）
                    ev.sig_tap = val;
                } else {
                    int v = 0;
                    if (!parseInt(val, &v)) continue;
                    if (key == "fs" && v > 0) {
                        ev.sample_rate_hz = v;
                    } else if (key == "center") {
                        ev.center_hz = v;
                        ev.offset_hz = v;
                    } else if (key == "bw" && v > 0) {
                        // Spec requires @SIG echoes to report bw= strictly in Hz.
                        ev.bw_hz = v;
                        ev.bw_khz = v / 1000;
                    } else if (key == "draft") {
                        ev.flag2 = v != 0;
                    }
                }
            }
            // 向后兼容兜底：老固件回显 @SIG,iq,mem 但未携带 tap= 时自动推断为 i2s_mem
            if (kind == "iq" && ev.signal_format == SignalFormat::ComplexIq &&
                ev.sig_tap.empty()) {
                std::string sub_lower = ev.text2;
                for (char& ch : sub_lower) {
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                }
                if (sub_lower == "mem") {
                    ev.sig_tap = "i2s_mem";
                }
            }
        }
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@IQ") {
        if (tokens.size() < 2) {
            ev.type = WireEvent::Type::Raw;
            ev.text = clampText(line, kMaxExtText);
            events.push_back(std::move(ev));
            return events;
        }
        const std::string& sub = tokens[1];
        if (sub == "meta") {
            bool have_seq = false;
            for (size_t i = 2; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
                const size_t eq = tokens[i].find('=');
                if (eq == std::string::npos || eq == 0 || eq > kMaxFieldKey) {
                    continue;
                }
                const std::string key = tokens[i].substr(0, eq);
                const std::string val = clampText(tokens[i].substr(eq + 1), kMaxFieldValue);
                ev.fields.emplace_back(key, val);
                uint32_t u = 0;
                int v = 0;
                if (key == "seq") {
                    if (parseUint(val, &u)) {
                        ev.iq_seq = u;
                        have_seq = true;
                    }
                } else if (key == "tap") {
                    ev.iq_tap = val;
                } else if (key == "mode") {
                    ev.iq_mode = val;
                    ev.iq_stream = (val == "stream");
                } else if (key == "block") {
                    if (parseInt(val, &v) && v >= 0) ev.iq_block = v;
                } else if (key == "blocks") {
                    if (parseInt(val, &v) && v >= 0) ev.iq_blocks = v;
                } else if (key == "t_ms") {
                    if (parseInt(val, &v) && v >= 0) ev.iq_t_ms = v;
                } else if (key == "pairs") {
                    if (parseInt(val, &v) && v > 0) ev.iq_pairs = v;
                } else if (key == "fs") {
                    if (parseInt(val, &v) && v > 0) ev.iq_fs_hz = v;
                } else if (key == "center") {
                    if (parseInt(val, &v)) ev.iq_center_hz = v;
                } else if (key == "inverted") {
                    if (parseInt(val, &v)) ev.iq_inverted = (v != 0);
                }
            }
            if (!have_seq) {
                ev.type = WireEvent::Type::Raw;
                ev.fields.clear();
                ev.text = clampText(line, kMaxExtText);
                events.push_back(std::move(ev));
                return events;
            }
            ev.type = WireEvent::Type::ExtIqMeta;
            events.push_back(std::move(ev));
            return events;
        }
        if (sub == "data") {
            uint32_t seq = 0;
            int chunk = -1;
            if (tokens.size() >= 5 && parseUint(tokens[2], &seq) &&
                parseInt(tokens[3], &chunk) && chunk >= 0) {
                ev.type = WireEvent::Type::ExtIqData;
                ev.iq_seq = seq;
                ev.iq_chunk = chunk;
                ev.iq_hex = clampText(tokens[4], 512U);
                events.push_back(std::move(ev));
                return events;
            }
            ev.type = WireEvent::Type::Raw;
            ev.text = clampText(line, kMaxExtText);
            events.push_back(std::move(ev));
            return events;
        }
        if (sub == "END") {
            uint32_t seq = 0;
            if (tokens.size() >= 3 && parseUint(tokens[2], &seq)) {
                ev.type = WireEvent::Type::ExtIqEnd;
                ev.iq_seq = seq;
                events.push_back(std::move(ev));
                return events;
            }
            ev.type = WireEvent::Type::Raw;
            ev.text = clampText(line, kMaxExtText);
            events.push_back(std::move(ev));
            return events;
        }
        if (sub == "stream" && tokens.size() >= 3 && tokens[2] == "end") {
            ev.type = WireEvent::Type::ExtIqStreamEnd;
            for (size_t i = 3; i < tokens.size() && ev.fields.size() < kMaxExtFields; ++i) {
                const size_t eq = tokens[i].find('=');
                if (eq == std::string::npos || eq == 0 || eq > kMaxFieldKey) {
                    continue;
                }
                const std::string key = tokens[i].substr(0, eq);
                const std::string val = clampText(tokens[i].substr(eq + 1), kMaxFieldValue);
                ev.fields.emplace_back(key, val);
                int v = 0;
                if (key == "ok") {
                    if (parseInt(val, &v) && v >= 0) ev.iq_ok = v;
                } else if (key == "failed") {
                    if (parseInt(val, &v) && v >= 0) ev.iq_failed = v;
                } else if (key == "elapsed_ms") {
                    if (parseInt(val, &v) && v >= 0) ev.iq_elapsed_ms = v;
                } else if (key == "blocks") {
                    if (parseInt(val, &v) && v >= 0) ev.iq_blocks = v;
                } else if (key == "avg_block_ms") {
                    double d = 0.0;
                    if (parseDouble(val, &d) && d >= 0.0) ev.iq_avg_block_ms = d;
                }
            }
            events.push_back(std::move(ev));
            return events;
        }
        // Command echoes (@IQ,read/N, @IQ,stream/N, @IQ,stop) and retired @IQ
        // audio-path syntax stay Raw for forward compatibility.
        ev.type = WireEvent::Type::Raw;
        ev.text = clampText(line, kMaxExtText);
        events.push_back(std::move(ev));
        return events;
    }
    if (cmd == "@ERR") {
        // @ERR,<code>[,<detail>]
        ev.type = WireEvent::Type::ExtError;
        ev.error = tokens.size() >= 2 ? clampText(tokens[1], kMaxFieldValue) : "unknown";
        if (tokens.size() >= 3) {
            std::string detail = tokens[2];
            for (size_t i = 3; i < tokens.size(); ++i) {
                detail += "," + tokens[i];
            }
            ev.text = clampText(detail, kMaxFieldValue);
        }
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
    const size_t max_len = isScanSweepLine(raw_line) ? kMaxScanLineLength : kMaxLineLength;
    if (raw_line.size() > max_len) {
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
        if (trimmed_rest.empty()) {
            events.push_back(eventOf(WireEvent::Type::Disconnect));
        } else {
            WireEvent ev = eventOf(WireEvent::Type::Raw);
            ev.text = line;
            events.push_back(std::move(ev));
        }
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
        // Ghost single-letter command 'E<num>' is retired; treat as Raw.
        WireEvent ev = eventOf(WireEvent::Type::Raw);
        ev.text = line;
        events.push_back(ev);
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
        if (!parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Raw);
            ev.text = line;
            events.push_back(std::move(ev));
            return events;
        }
        WireEvent ev = eventOf(WireEvent::Type::AutoSquelch);
        ev.value = v != 0 ? 1 : 0;
        events.push_back(ev);
        return events;
    }

    case 'J': {
        int v = 0;
        if (!parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Raw);
            ev.text = line;
            events.push_back(std::move(ev));
            return events;
        }
        WireEvent ev = eventOf(WireEvent::Type::DxScan);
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
        // Layer A reserves I strictly for push interval (31..1000 ms); reject I<1..30>.
        if (parseInt(trimmed_rest, &v) && v >= 31 && v <= 1000) {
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
        int v = 0;
        if (!parseInt(trimmed_rest, &v)) {
            WireEvent ev = eventOf(WireEvent::Type::Raw);
            ev.text = line;
            events.push_back(std::move(ev));
            return events;
        }
        WireEvent ev = eventOf(WireEvent::Type::Filter);
        ev.text = trimmed_rest;
        ev.value = v;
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
        // Layer A strictly accepts 2 binary digits G<eq><ims>; reject GDFU, G?, and 3-digit G.
        if (trimmed_rest.size() == 2 &&
            (trimmed_rest[0] == '0' || trimmed_rest[0] == '1') &&
            (trimmed_rest[1] == '0' || trimmed_rest[1] == '1')) {
            WireEvent ev = eventOf(WireEvent::Type::EqIms);
            ev.value = trimmed_rest[0] == '1' ? 1 : 0;
            ev.value2 = trimmed_rest[1] == '1' ? 1 : 0;
            ev.value3 = -1;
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
        // Legacy UB/UE markers are retired per Layer C; only parse U<freq>=<level> streams.
        // Stream directly across commas without split()'s kMaxTokens=64 cap so 206/411+
        // point FM sweeps and wide AM/SW/AIR sweeps never truncate.
        size_t start = 0;
        size_t parsed_count = 0;
        while (start <= trimmed_rest.size() && parsed_count < kMaxScanPointsPerLine) {
            const size_t comma = trimmed_rest.find(',', start);
            const size_t part_len = (comma == std::string::npos)
                                        ? (trimmed_rest.size() - start)
                                        : (comma - start);
            const std::string part = trimmed_rest.substr(start, part_len);
            const size_t eq = part.find('=');
            if (eq != std::string::npos && eq > 0) {
                uint32_t freq = 0;
                double level = 0.0;
                if (parseUint(trim(part.substr(0, eq)), &freq) &&
                    parseDouble(trim(part.substr(eq + 1)), &level)) {
                    WireEvent ev = eventOf(WireEvent::Type::ScanPoint);
                    ev.freq_khz = freq;
                    ev.level = level;
                    events.push_back(ev);
                    ++parsed_count;
                }
            }
            if (comma == std::string::npos) {
                break;
            }
            start = comma + 1;
        }
        if (parsed_count == 0 && (trimmed_rest == "B" || trimmed_rest == "E")) {
            WireEvent ev = eventOf(WireEvent::Type::Raw);
            ev.text = line;
            events.push_back(std::move(ev));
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
        return {
            {0, "Auto"},
            {3000, "3 kHz"}, {4000, "4 kHz"}, {6000, "6 kHz"}, {8000, "8 kHz"},
            {1800, "1.8 kHz"}, {2000, "2 kHz"}, {2400, "2.4 kHz"},
            {3500, "3.5 kHz"}, {4700, "4.7 kHz"}, {5100, "5.1 kHz"},
            {7000, "7 kHz"}, {10000, "10 kHz"}, {12000, "12 kHz"}, {17000, "17 kHz"},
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
    case Demod::NFM:
        return bandwidthOptions(TunerMode::AM);
    case Demod::USB:
    case Demod::LSB:
    case Demod::CW:
    case Demod::RTTY:
    case Demod::PSK:
        return {
            {0, "Wide (Auto)"}, {500, "500 Hz CW"},
            {1800, "1.8 kHz"}, {2000, "2 kHz"}, {2400, "2.4 kHz"},
            {3000, "3 kHz"}, {3500, "3.5 kHz"},
        };
    case Demod::SAM:
        return {
            {0, "Default 4 kHz"}, {3000, "3 kHz"}, {4000, "4 kHz"},
            {6000, "6 kHz"}, {8000, "8 kHz"},
        };
    default:
        return {};
    }
}

std::string formatBandwidthLabel(int bw_hz)
{
    if (bw_hz <= 0) {
        return "Auto";
    }
    char buf[32];
    if (bw_hz < 1000) {
        std::snprintf(buf, sizeof(buf), "%d Hz", bw_hz);
        return std::string(buf);
    }
    if (bw_hz % 1000 == 0) {
        std::snprintf(buf, sizeof(buf), "%d kHz", bw_hz / 1000);
        return std::string(buf);
    }
    if (bw_hz % 100 == 0) {
        std::snprintf(buf, sizeof(buf), "%.1f kHz", static_cast<double>(bw_hz) / 1000.0);
        return std::string(buf);
    }
    std::snprintf(buf, sizeof(buf), "%.2f kHz", static_cast<double>(bw_hz) / 1000.0);
    return std::string(buf);
}

int findBandwidthOptionIndex(const std::vector<BandwidthOption>& options, int bw_hz)
{
    for (int i = 0; i < static_cast<int>(options.size()); ++i) {
        if (options[static_cast<size_t>(i)].value == bw_hz) {
            return i;
        }
    }
    return -1;
}

uint32_t defaultFrequencyKhz(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM: return 87500;
    case TunerMode::AM:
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
    default: return 27000;
    }
}

uint32_t defaultScanStepKhz(TunerMode mode)
{
    switch (mode) {
    case TunerMode::FM: return 100;
    case TunerMode::AM: return 9;
    default: return 5;
    }
}

uint32_t minFreqKhz(TunerMode mode, bool extended)
{
    if (mode == TunerMode::FM) {
        return extended ? 46000U : 64000U;
    }
    return extended ? 5U : 144U;
}

uint32_t maxFreqKhz(TunerMode mode, bool extended)
{
    if (mode == TunerMode::FM) {
        return extended ? 327100U : 108000U;
    }
    return extended ? 32766U : 27000U;
}

uint32_t minFreqHz(Band band, bool extended)
{
    switch (band) {
    case Band::LW:
        return extended ? 5000U : 144000U;
    case Band::MW:
        return extended ? 5000U : 520000U;
    case Band::SW:
        return extended ? 5000U : 1711000U;
    case Band::OIRT:
        return extended ? 46000000U : 65000000U;
    case Band::AIR:
        return 108000000U;
    case Band::FM:
    default:
        return extended ? 46000000U : 64000000U;
    }
}

uint32_t maxFreqHz(Band band, bool extended)
{
    switch (band) {
    case Band::LW:
    case Band::MW:
    case Band::SW:
        return extended ? 32766000U : 27000000U;
    case Band::OIRT:
        return extended ? 327100000U : 74000000U;
    case Band::AIR:
        return extended ? 327100000U : 137000000U;
    case Band::FM:
    default:
        return extended ? 327100000U : 108000000U;
    }
}

FreqClassification classifyFrequencyHz(uint32_t freq_hz, Band current_band)
{
    FreqClassification res;
    if (freq_hz < 144000U) {
        res.is_ext = true;
        res.suggested_band = Band::LW;
        res.sub_band_label = "VLF / Sub-LW";
        return res;
    }
    if (freq_hz <= 519999U) {
        res.is_ext = false;
        res.suggested_band = Band::LW;
        res.sub_band_label = "LW";
        return res;
    }
    if (freq_hz <= 1710999U) {
        res.is_ext = false;
        res.suggested_band = Band::MW;
        res.sub_band_label = "MW";
        return res;
    }
    if (freq_hz <= 27000000U) {
        res.is_ext = false;
        res.suggested_band = Band::SW;
        res.sub_band_label = "SW";
        return res;
    }
    if (freq_hz <= 32766000U) {
        res.is_ext = true;
        res.suggested_band = Band::SW;
        if (freq_hz >= 28000000U && freq_hz <= 29700000U) {
            res.sub_band_label = "10m Ham";
        } else if (freq_hz < 28000000U) {
            res.sub_band_label = "11m / CB";
        } else {
            res.sub_band_label = "Ext HF";
        }
        return res;
    }
    if (freq_hz < 64000000U) {
        res.is_ext = true;
        res.suggested_band = Band::FM;
        res.sub_band_label = (freq_hz >= 50000000U && freq_hz <= 54000000U) ? "6m Ham" : "Low VHF";
        return res;
    }
    if (freq_hz <= 74000000U) {
        res.is_ext = false;
        res.suggested_band = (current_band == Band::OIRT) ? Band::OIRT : Band::FM;
        res.sub_band_label = (current_band == Band::OIRT) ? "OIRT" : "FM";
        return res;
    }
    if (freq_hz < 108000000U || (freq_hz == 108000000U && current_band == Band::FM)) {
        res.is_ext = false;
        res.suggested_band = Band::FM;
        res.sub_band_label = "FM";
        return res;
    }
    if (freq_hz <= 137000000U) {
        res.is_ext = false;
        res.suggested_band = Band::AIR;
        res.sub_band_label = "AIR";
        return res;
    }
    if (freq_hz < 225000000U) {
        res.is_ext = true;
        res.suggested_band = Band::AIR;
        res.sub_band_label = "2m VHF";
        return res;
    }
    res.is_ext = true;
    res.suggested_band = Band::AIR;
    res.sub_band_label = "UHF Mil";
    return res;
}

Band inferBandForFrequencyHz(uint32_t freq_hz, Band current_band)
{
    return classifyFrequencyHz(freq_hz, current_band).suggested_band;
}

std::optional<uint32_t> parseFrequencyInputHz(const std::string& raw, Band band, bool extended)
{
    std::string text = trim(raw);
    if (text.empty()) {
        return std::nullopt;
    }
    char* endp = nullptr;
    errno = 0;
    const double v = std::strtod(text.c_str(), &endp);
    if (endp == text.c_str() || errno != 0 || !std::isfinite(v) || v <= 0.0) {
        return std::nullopt;
    }
    std::string unit = trim(std::string(endp));
    for (char& ch : unit) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    bool has_explicit_unit = false;
    double scale = 0.0;
    if (unit == "m" || unit == "mhz") {
        has_explicit_unit = true;
        scale = 1000000.0;
    } else if (unit == "k" || unit == "khz") {
        has_explicit_unit = true;
        scale = 1000.0;
    } else if (unit == "hz") {
        has_explicit_unit = true;
        scale = 1.0;
    } else if (!unit.empty()) {
        return std::nullopt;
    }

    const std::string num_part = text.substr(0, static_cast<size_t>(endp - text.c_str()));
    const bool has_dot = num_part.find('.') != std::string::npos;
    const bool is_khz_band = (band == Band::LW || band == Band::MW);
    if (!has_explicit_unit) {
        if (is_khz_band) {
            // LW/MW always treat unitless values (including decimals like 198.5) as kHz.
            scale = 1000.0;
        } else if (has_dot ||
                   (v < 500.0 && (band == Band::FM || band == Band::OIRT || band == Band::AIR))) {
            scale = 1000000.0;
        } else {
            scale = 1000.0;
        }
    }

    const double scaled = v * scale;
    const double max_u32 = static_cast<double>(std::numeric_limits<uint32_t>::max());
    if (!std::isfinite(scaled) || scaled <= 0.0 || scaled > max_u32) {
        return std::nullopt;
    }
    const double raw_hz = std::round(scaled);
    if (!std::isfinite(raw_hz) || raw_hz <= 0.0 || raw_hz > max_u32) {
        return std::nullopt;
    }
    uint64_t hz_u64 = static_cast<uint64_t>(raw_hz);
    if (extended) {
        if (hz_u64 < 5000ULL) {
            hz_u64 = 5000ULL;
        } else if (hz_u64 > 32766000ULL && hz_u64 < 46000000ULL) {
            hz_u64 = (hz_u64 < 39383000ULL) ? 32766000ULL : 46000000ULL;
        } else if (hz_u64 > 327100000ULL) {
            hz_u64 = 327100000ULL;
        }
    } else {
        const uint64_t min_hz = static_cast<uint64_t>(minFreqHz(band, false));
        const uint64_t max_hz = static_cast<uint64_t>(maxFreqHz(band, false));
        hz_u64 = std::clamp<uint64_t>(hz_u64, min_hz, max_hz);
    }
    return static_cast<uint32_t>(hz_u64);
}

bool fineTuneSupported(TunerMode mode, uint32_t freq_khz)
{
    if (mode == TunerMode::AM) {
        return true;
    }
    return mode == TunerMode::FM && freq_khz >= 108000;
}

} // namespace tefdeck::protocol
