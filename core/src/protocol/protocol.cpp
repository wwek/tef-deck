#include "tefconsole/protocol/protocol.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>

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

std::vector<std::string> split(const std::string& s, char delimiter)
{
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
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

bool parseInt(const std::string& text, int* out)
{
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    long value = std::strtol(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0') {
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
    char* end = nullptr;
    errno = 0;
    unsigned long value = std::strtoul(text.c_str(), &end, 10);
    if (errno != 0 || end == text.c_str() || *end != '\0') {
        return false;
    }
    *out = static_cast<uint32_t>(value);
    return true;
}

bool parseDouble(const std::string& text, double* out)
{
    if (text.empty()) {
        return false;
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
    if (text.empty()) {
        return false;
    }
    size_t digits = std::min(text.size(), max_digits);
    uint32_t value = 0;
    for (size_t i = 0; i < digits; ++i) {
        unsigned char ch = static_cast<unsigned char>(text[i]);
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

bool parseMode(int raw, TunerMode* out)
{
    if (raw < 0 || raw > static_cast<int>(TunerMode::SAM)) {
        return false;
    }
    *out = static_cast<TunerMode>(raw);
    return true;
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
    // Firmware cancels an active scan and restores the pre-scan tuning on x.
    return "x";
}

std::vector<WireEvent> parseLine(const std::string& raw_line)
{
    std::vector<WireEvent> events;
    const std::string line = trim(raw_line);
    if (line.empty()) {
        return events;
    }
    if (line == "OK") {
        events.push_back(eventOf(WireEvent::Type::Ok));
        return events;
    }

    const char code = line[0];
    const std::string rest = line.substr(1);
    const std::string trimmed_rest = trim(rest);

    switch (code) {
    case 'X':
        events.push_back(eventOf(WireEvent::Type::Disconnect));
        return events;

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
        if (parseInt(trimmed_rest, &v) && v == 0) {
            events.push_back(eventOf(WireEvent::Type::Alignment));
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

    case 'C': {
        int v = 0;
        if (parseInt(trimmed_rest, &v) && v == 0) {
            events.push_back(eventOf(WireEvent::Type::SeekDone));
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
