#include "tefconsole/engine/operating_mode.h"

#include "tefconsole/engine/controller.h"

#include <algorithm>

namespace tefconsole::engine {

const std::vector<SignalPreset>& signalPresets()
{
    static const std::vector<SignalPreset> presets = {
        {"WFM", "Broadcast", protocol::Demod::WFM, protocol::RawMode::Off},
        {"NFM", "Broadcast", protocol::Demod::NFM, protocol::RawMode::Off},
        {"AM", "Broadcast", protocol::Demod::AM, protocol::RawMode::Off},
        {"SAM", "Broadcast", protocol::Demod::SAM, protocol::RawMode::Off},
        {"USB", "Sideband", protocol::Demod::USB, protocol::RawMode::Off},
        {"LSB", "Sideband", protocol::Demod::LSB, protocol::RawMode::Off},
        {"CW", "Sideband", protocol::Demod::CW, protocol::RawMode::Off},
        {"DISC", "Raw", protocol::Demod::WFM, protocol::RawMode::DISC},
        {"IQ", "Raw", protocol::Demod::WFM, protocol::RawMode::IQ},
    };
    return presets;
}

int signalPresetIndex(protocol::RawMode raw_mode, protocol::Demod demod)
{
    const auto& presets = signalPresets();
    if (raw_mode != protocol::RawMode::Off) {
        for (size_t i = 0; i < presets.size(); ++i) {
            if (presets[i].raw_mode == raw_mode) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }
    for (size_t i = 0; i < presets.size(); ++i) {
        if (presets[i].raw_mode == protocol::RawMode::Off && presets[i].demod == demod) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const std::vector<DecoderPreset>& decoderPresets()
{
    using decode::DecoderMode;
    static const std::vector<DecoderPreset> presets = {
        {DecoderMode::Off, "Off", "None", "No host decoder.",
         false, protocol::Demod::WFM, protocol::RawMode::Off, false, 12,
         false, false, ""},
        {DecoderMode::CW, "CW", "CW/FSK",
         "Morse; routes @MODE,cw (narrow tone filter), host audio decoder.",
         true, protocol::Demod::CW, protocol::RawMode::Off, false, 12,
         false, true, "cw"},
        {DecoderMode::RTTY, "RTTY", "CW/FSK",
         "45/50/75 Bd ITA2 FSK; routes @MODE,rtty.",
         true, protocol::Demod::RTTY, protocol::RawMode::Off, false, 12,
         false, true, "rtty"},
        {DecoderMode::PSK31, "PSK31", "CW/FSK",
         "31.25 Bd BPSK 1000 Hz; routes @MODE,psk.",
         true, protocol::Demod::PSK, protocol::RawMode::Off, false, 12,
         false, true, "psk"},
        {DecoderMode::NAVTEX, "NAVTEX", "HF",
         "518 kHz / 4.2 MHz SITOR-B 100 Bd; routes @MODE,usb.",
         true, protocol::Demod::USB, protocol::RawMode::Off, false, 12,
         false, false, ""},
        {DecoderMode::WSPR, "WSPR", "HF",
         "HF USB 1500 Hz dial, 2 min slots; routes @MODE,usb.",
         true, protocol::Demod::USB, protocol::RawMode::Off, false, 12,
         false, false, ""},
        {DecoderMode::FT8, "FT8", "HF",
         "HF/6m USB 1500 Hz dial, 15 s slots; routes @MODE,usb.",
         true, protocol::Demod::USB, protocol::RawMode::Off, false, 12,
         false, false, ""},
        {DecoderMode::APRS, "APRS", "VHF",
         "144.390 MHz NFM 1200 Bd AFSK; 9600 G3RUH uses @SIG,disc,fm28 externally.",
         true, protocol::Demod::NFM, protocol::RawMode::Off, false, 12,
         false, false, ""},
        {DecoderMode::SSTV, "SSTV", "HF/VHF",
         "HF USB/LSB or VHF NFM; default routes @MODE,usb.",
         true, protocol::Demod::USB, protocol::RawMode::Off, false, 12,
         false, false, ""},
        {DecoderMode::WEFAX, "WEFAX", "HF",
         "HF USB 120/240 LPM; routes @MODE,usb.",
         true, protocol::Demod::USB, protocol::RawMode::Off, false, 12,
         false, false, ""},
        {DecoderMode::DRM, "DRM30", "Wideband",
         "HF 10 kHz OFDM via Low-IF stereo; routes @SIG,if,12. "
         "DRM+ (~96 kHz VHF) needs an external SDR; 48 kHz UAC is insufficient.",
         true, protocol::Demod::WFM, protocol::RawMode::IQ, true, 12,
         true, false, ""},
    };
    return presets;
}

int decoderPresetIndex(decode::DecoderMode mode)
{
    const auto& presets = decoderPresets();
    for (size_t i = 0; i < presets.size(); ++i) {
        if (presets[i].mode == mode) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

const DecoderPreset* findDecoderPreset(decode::DecoderMode mode)
{
    const auto& presets = decoderPresets();
    for (const DecoderPreset& preset : presets) {
        if (preset.mode == mode) {
            return &preset;
        }
    }
    return nullptr;
}

bool decoderPresetMatchesSignal(const DecoderPreset& preset,
                                protocol::RawMode raw_mode,
                                protocol::Demod demod)
{
    if (!preset.route_signal) {
        return true;
    }
    if (preset.raw_mode != protocol::RawMode::Off) {
        return raw_mode == preset.raw_mode;
    }
    return raw_mode == protocol::RawMode::Off && demod == preset.demod;
}

RouteResult applyDecoderPreset(RadioController& radio, decode::DecoderMode mode)
{
    RouteResult result;
    const DecoderPreset* preset = findDecoderPreset(mode);
    if (preset == nullptr) {
        result.ok = false;
        result.message = "unknown decoder preset";
        return result;
    }
    if (!preset->route_signal) {
        return result;
    }
    if (preset->raw_mode == protocol::RawMode::IQ) {
        if (!radio.enterSigIf(preset->iq_bw_khz)) {
            result.ok = false;
            result.message = "failed to send @SIG,if route";
            return result;
        }
        result.message = "route: @SIG,if," + std::to_string(preset->iq_bw_khz);
        return result;
    }
    if (preset->raw_mode == protocol::RawMode::DISC) {
        if (!radio.enterSigDisc(protocol::DiscProfile::Fm28)) {
            result.ok = false;
            result.message = "failed to send @SIG,disc route";
            return result;
        }
        result.message = "route: @SIG,disc,fm28";
        return result;
    }
    if (!radio.setDemodSmart(preset->demod)) {
        result.ok = false;
        result.message = "failed to send mode route";
        return result;
    }
    result.message = radio.isExtendedMode()
                         ? (std::string("route: @MODE,") + protocol::demodAtom(preset->demod))
                         : "route: standard M0/M1";
    return result;
}

ScanContext scanContextFor(protocol::Demod demod, protocol::Band band,
                           protocol::RawMode raw_mode)
{
    (void)raw_mode;
    switch (band) {
    case protocol::Band::LW:
        return {144, 519, 9, 9, "LW 144-519 kHz, 9 kHz scan/tune step"};
    case protocol::Band::MW:
        return {520, 1710, 9, 9, "MW 520-1710 kHz, 9 kHz scan/tune step"};
    case protocol::Band::SW:
        return {2300, 27000, 10, 1, "SW 2.3-27 MHz, 10 kHz scan step"};
    case protocol::Band::OIRT:
        return {65000, 74000, 100, 100, "OIRT 65-74 MHz, 100 kHz step"};
    case protocol::Band::AIR:
        return {108000, 137000, 25, 25,
                "AIR 108-137 MHz, 25 kHz scan; 8.33 kHz channel spacing via @OPT,step 8330"};
    case protocol::Band::FM:
    default:
        if (demod == protocol::Demod::NFM) {
            return {136000, 174000, 25, 25, "VHF NFM 136-174 MHz, 25 kHz scan step"};
        }
        if (demod == protocol::Demod::WFM) {
            return {87000, 108000, 100, 100, "FM broadcast 87-108 MHz, 100 kHz step"};
        }
        return {500, 27000, 10, 1, "HF 0.5-27 MHz, 10 kHz scan step"};
    }
}

std::vector<QuickTunePreset> quickTunePresets(protocol::Band band)
{
    switch (band) {
    case protocol::Band::FM:
        return {{"87.500", 87500}, {"91.000", 91000}, {"98.000", 98000},
                {"105.500", 105500}};
    case protocol::Band::OIRT:
        return {{"67.100", 67100}, {"70.000", 70000}, {"73.000", 73000}};
    case protocol::Band::AIR:
        return {{"118.000", 118000}, {"121.500", 121500}, {"127.000", 127000},
                {"131.000", 131000}};
    case protocol::Band::LW:
        return {{"198", 198}, {"234", 234}, {"252", 252}};
    case protocol::Band::MW:
        return {{"531", 531}, {"639", 639}, {"720", 720}, {"999", 999},
                {"1215", 1215}, {"1593", 1593}};
    case protocol::Band::SW:
    default:
        return {{"5000", 5000}, {"6000", 6000}, {"7200", 7200},
                {"9500", 9500}, {"12000", 12000}, {"15000", 15000}};
    }
}

int narrowPitchForDemod(protocol::Demod demod, int cw_tone_hz, int rtty_mark_hz,
                        int rtty_space_hz, int psk_tone_hz)
{
    int pitch = 700;
    switch (demod) {
    case protocol::Demod::CW:
        pitch = cw_tone_hz;
        break;
    case protocol::Demod::RTTY:
        pitch = (rtty_mark_hz + rtty_space_hz) / 2;
        break;
    case protocol::Demod::PSK:
        pitch = psk_tone_hz;
        break;
    default:
        pitch = 700;
        break;
    }
    return std::clamp(pitch, 200, 5000);
}

uint32_t airBandStepHz()
{
    return 8330U;
}

uint32_t defaultStepHzForBand(protocol::Band band)
{
    switch (band) {
    case protocol::Band::LW:
    case protocol::Band::MW:
        return 9000U;
    case protocol::Band::SW:
        return 5000U;
    case protocol::Band::AIR:
        return airBandStepHz();
    case protocol::Band::OIRT:
    case protocol::Band::FM:
    default:
        return 100000U;
    }
}

} // namespace tefconsole::engine
