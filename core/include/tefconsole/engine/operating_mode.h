#pragma once

#include "tefconsole/decode/decoder.h"
#include "tefconsole/protocol/protocol.h"

#include <string>
#include <vector>

namespace tefconsole::engine {

class RadioController;

// Primary signal-path modes. Data modes (CW/RTTY/PSK31) are data applications
// that route the signal path instead of flat peers next to WFM/AM/USB/LSB.
struct SignalPreset {
    const char* label;
    const char* group;
    protocol::Demod demod;
    protocol::RawMode raw_mode;
};

const std::vector<SignalPreset>& signalPresets();
int signalPresetIndex(protocol::RawMode raw_mode, protocol::Demod demod);

// Data application preset: one user choice drives the firmware signal path
// (demod or raw IQ/DISC) and the matching host decoder.
struct DecoderPreset {
    decode::DecoderMode mode = decode::DecoderMode::Off;
    const char* label = "";
    const char* group = "";
    const char* hint = "";
    bool route_signal = false;
    protocol::Demod demod = protocol::Demod::WFM;
    protocol::RawMode raw_mode = protocol::RawMode::Off;
    bool iq_lowif12 = false;
    int iq_bw_khz = 12;
    bool requires_stereo = false;
    bool firmware_decoder = false;
    const char* firmware_decoder_mode = "";
};

const std::vector<DecoderPreset>& decoderPresets();
int decoderPresetIndex(decode::DecoderMode mode);
const DecoderPreset* findDecoderPreset(decode::DecoderMode mode);

// True when the current tuner signal path matches the preset routing.
bool decoderPresetMatchesSignal(const DecoderPreset& preset,
                                protocol::RawMode raw_mode,
                                protocol::Demod demod);

struct RouteResult {
    bool ok = true;
    std::string message;
};

// Apply the firmware side of a decoder preset (demod or raw IQ route).
RouteResult applyDecoderPreset(RadioController& radio, decode::DecoderMode mode);

// Band/mode context: default scan range/step and tune-step hint.
struct ScanContext {
    uint32_t from_khz = 87500;
    uint32_t to_khz = 108000;
    uint32_t step_khz = 100;
    uint32_t tune_step_khz = 100;
    const char* hint = "";
};

ScanContext scanContextFor(protocol::Demod demod, protocol::Band band,
                           protocol::RawMode raw_mode = protocol::RawMode::Off);

struct QuickTunePreset {
    const char* label;
    uint32_t freq_khz;
};

std::vector<QuickTunePreset> quickTunePresets(protocol::Band band);

// W200 narrow bandwidth helper: CW tone, RTTY mark/space midpoint, PSK tone.
int narrowPitchForDemod(protocol::Demod demod, int cw_tone_hz, int rtty_mark_hz,
                        int rtty_space_hz, int psk_tone_hz);

// AIR band 8.33 kHz channel spacing: firmware @OPT,step uses 8330 Hz.
uint32_t airBandStepHz();
// Default host UI tune step (in Hz) for each band.
uint32_t defaultStepHzForBand(protocol::Band band);

} // namespace tefconsole::engine
