#include "tefconsole/engine/operating_mode.h"

#include "tefconsole/engine/controller.h"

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
         "144.390 MHz NFM 1200 Bd AFSK; 9600 G3RUH uses @DISC,fm28 externally.",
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
         "HF 10 kHz OFDM via IQ/IF stereo; routes @IQ,lowif12,12. "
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
        if (!radio.enterIqLowif12(preset->iq_bw_khz)) {
            result.ok = false;
            result.message = "failed to send @IQ route";
            return result;
        }
        result.message = "route: @IQ,lowif12," + std::to_string(preset->iq_bw_khz);
        return result;
    }
    if (preset->raw_mode == protocol::RawMode::DISC) {
        if (!radio.sendRaw(protocol::commandExtModeRaw(protocol::RawMode::DISC))) {
            result.ok = false;
            result.message = "failed to send @MODE,disc route";
            return result;
        }
        result.message = "route: @MODE,disc";
        return result;
    }
    if (!radio.setExtMode(preset->demod)) {
        result.ok = false;
        result.message = "failed to send @MODE route";
        return result;
    }
    result.message = std::string("route: @MODE,") + protocol::demodAtom(preset->demod);
    return result;
}

} // namespace tefconsole::engine
