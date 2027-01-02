#pragma once

#include "tefconsole/decode/decoder.h"
#include "tefconsole/dsp/iq_demodulator.h"
#include "tefconsole/protocol/protocol.h"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace tefconsole::engine {

class RadioController;
struct RadioState;

// Control plane: how tuning / radio commands are driven.
enum class ControlPlane : int {
    AudioOnly = 0,
    UsbSerial = 1,
    XdrTcp = 2,
};

// Data plane: where 48 kHz audio / IQ / IF samples come from.
enum class DataPlane : int {
    None = 0,
    LocalSoundCard = 1,
    UsbUac = 2,
    HttpPull = 3,
    RtpPush = 4,
};

// Three signal morphologies carried over the data plane.
enum class SignalMode : int {
    Audio = 0,  // Standard demodulated audio (FM/AM/external SSB line-in)
    Iq40k = 1,  // 48 kHz complex I/Q stream (+/-24 kHz waterfall + software demod; 40 kHz nominal mode)
    DiscIf = 2, // Discriminator / 12 kHz IF unfiltered passthrough (wideband + raw WAV for Dream)
};

const char* controlPlaneKey(ControlPlane plane);
const char* dataPlaneKey(DataPlane plane);
const char* signalModeKey(SignalMode mode);
const char* signalModeDisplayEn(SignalMode mode);
const char* signalModeDisplayZh(SignalMode mode);
bool parseSignalMode(const std::string& text, SignalMode* out);

enum class HintSeverity : int {
    None = 0,
    Info = 1,
    Warning = 2,
};

enum class HintAction : int {
    None = 0,
    OpenDataPlane = 1,
    SwitchToIq40k = 2,
    SwitchToDiscIf = 3,
    SwitchToAudio = 4,
};

const char* hintSeverityKey(HintSeverity severity);
const char* hintActionKey(HintAction action);

struct RoutingContext {
    ControlPlane control_plane = ControlPlane::AudioOnly;
    bool control_connected = false;
    DataPlane data_plane = DataPlane::None;
    bool data_running = false;
    SignalMode signal_mode = SignalMode::Audio;
    decode::DecoderMode active_decoder = decode::DecoderMode::Off;
    protocol::TriState cap_has_i2s = protocol::TriState::Unknown;
    protocol::Band tuner_band = protocol::Band::FM;
    protocol::Demod tuner_demod = protocol::Demod::WFM;
    protocol::RawMode tuner_raw_mode = protocol::RawMode::Off;
    dsp::IqDemodMode iq_demod_mode = dsp::IqDemodMode::USB;
    double iq_bandwidth_hz = 2800.0;
    bool cap_ssb = false;
    bool cap_iq_supported = false;
    bool cap_iq_complex_supported = false;
    bool cap_disc_supported = false;
};

struct RoutingAdvice {
    // Concise signal flow chain shown in the 24px decoder pill.
    std::string flow_chain_en;
    std::string flow_chain_zh;

    // Gentle single-line fallback hint (empty and HintSeverity::None when matched).
    HintSeverity severity = HintSeverity::None;
    std::string hint_key;
    std::string hint_en;
    std::string hint_zh;
    HintAction action = HintAction::None;
    std::string action_label_en;
    std::string action_label_zh;
};

// Stateless dual-plane routing advisor. Never disables decoder buttons; surfaces
// a gentle single-line hint only when the active signal path mismatches the decoder.
class SignalRoutingAdvisor {
public:
    static RoutingAdvice evaluate(const RoutingContext& ctx);
};

// Recommended software IQ demodulation sideband + bandwidth when SignalMode::Iq40k
// is active and the user switches decoders.
struct IqDecoderRecommendation {
    bool should_apply = false;
    dsp::IqDemodMode mode = dsp::IqDemodMode::USB;
    double bandwidth_hz = 2700.0;
};

IqDecoderRecommendation recommendedIqForDecoder(decode::DecoderMode decoder);

// Map firmware-reported baseband SignalFormat (@SIG fmt=...) to the
// matching host SignalMode. Real 12 kHz IF / Disc routes to DiscIf; only
// ComplexIq routes to Iq40k.
std::optional<SignalMode> recommendedSignalModeForFormat(protocol::SignalFormat fmt);

// Resolve companion HTTP Pull audio URL from @CAP,net metadata for an XDR-TCP host.
// Returns empty string when @CAP,net explicitly advertises audio_http="" (no HTTP stream);
// falls back to http://<host>/audio only when no @CAP,net section was received.
std::string buildCompanionHttpAudioUrl(const std::string& host, const RadioState& cap_state);

// Resolve preferred companion RTP Push port from @CAP,net (falls back to 5004).
uint16_t companionRtpPort(const RadioState& cap_state, uint16_t fallback = 5004);

// Classify an active local audio capture input deterministically.
// Returns DataPlane::None for empty monitor-only placeholders ("Network Audio"),
// always maps explicit TEF/UAC/ESP32/FMDX device names to UsbUac (even when
// firmware reports i2s=0/unknown, e.g. STM32 TEF I2S -> USB UAC bridge), never
// promotes generic USB devices when i2s=0, and honors i2s=1 + "usb".
DataPlane classifyLocalInputDataPlane(const std::string& active_input_name,
                                      protocol::TriState cap_has_i2s);

// 统一 IQ 源类型：用于频谱页在非 IQ / USB UAC 内存 I2S IQ / XDR 串口 DSP Ring IQ 间切换与判定。
enum class IqSourceKind : int {
    None = 0,       // 非 IQ 视图（标准音频或 Disc / IF）
    UsbUacMem = 1,  // USB UAC · DSP Memory I2S (tap=i2s_mem，48 kHz 连续流)
    XdrDspRing = 2, // XDR · DSP Ring (tap=dsp_ring，控制面快照/间歇流)
};

const char* iqSourceKindKey(IqSourceKind kind);

// 根据当前信号形态与 DSP Ring 视图开关判定激活的 IQ 源（XDR DSP Ring 优先于音频态）。
IqSourceKind resolveActiveIqSource(SignalMode signal_mode, bool dsp_ring_iq_view);

// 判断是否为 TEF DSP 内存 IQ（经 TEF I2S -> STM32 -> USB UAC 48 kHz 立体声流，tap=i2s_mem）。
bool isDspMemoryIqFormat(protocol::SignalFormat sig_format, const std::string& iq_mode,
                         const std::string& sig_tap = {});

// 解析当前有效的 @SIG 采样点名称：显式 sig_tap 优先；若为 @SIG,iq,mem 且未携带 tap= 则兜底返回 "i2s_mem"。
std::string resolveEffectiveSigTap(protocol::RawMode raw_mode,
                                   protocol::SignalFormat sig_format,
                                   const std::string& iq_mode,
                                   const std::string& sig_tap);

// 判断当前连接的固件会话是否支持一键下发 @SIG,iq,mem（需已连接、非访客、Extended 且支持 mem 模式）。
bool canRequestDspMemoryIq(const RadioState& state);

// Data-plane slot label shown in the toolbar / status pill, e.g.
// "USB UAC · IQ (DSP Memory I2S)" when a TEF DSP memory IQ stream is active.
std::string formatDataPlaneSlotLabel(DataPlane plane, SignalMode mode,
                                     bool dsp_memory_iq, bool chinese);

// Format an active raw baseband signal label dynamically from firmware state
// (e.g. "IF 17 kHz", "IQ 40 kHz", "Disc 28 kHz", or "Disc / IF" when unspecified).
std::string formatRawSignalLabel(protocol::RawMode raw_mode,
                                 protocol::SignalFormat sig_format,
                                 int sig_bw_hz,
                                 int iq_bw_khz,
                                 const std::string& iq_mode);

// Curated frequency + mode quick preset for digital decoders.
struct DecoderQuickPreset {
    decode::DecoderMode decoder = decode::DecoderMode::Off;
    const char* id = "";
    const char* label_en = "";
    const char* label_zh = "";
    uint32_t freq_khz = 0;
    protocol::Band band = protocol::Band::SW;
    protocol::Demod demod = protocol::Demod::USB;
    dsp::IqDemodMode iq_mode = dsp::IqDemodMode::USB;
    double iq_bw_hz = 2700.0;
    bool prefer_disc_if = false;
    const char* note_en = "";
    const char* note_zh = "";
};

const std::vector<DecoderQuickPreset>& decoderQuickPresets();
std::vector<DecoderQuickPreset> decoderQuickPresetsFor(decode::DecoderMode mode);

// Split helpers so JNI / audio threads can apply local decoder & IQ state under
// audio_mutex and release the lock before issuing controller serial/TCP I/O.
bool applyDecoderQuickPresetLocal(dsp::IqDemodulator* iq_demod,
                                  decode::DecoderEngine* decoders,
                                  SignalMode* signal_mode,
                                  const DecoderQuickPreset& preset);

void applyDecoderQuickPresetRadio(RadioController* radio,
                                  SignalMode active_signal_mode,
                                  const DecoderQuickPreset& preset,
                                  bool control_writable);

// One-click preset execution: applies local decoder/IQ state and tunes radio
// (never sends firmware @MODE while in SignalMode::Iq40k).
bool applyDecoderQuickPreset(RadioController* radio,
                             dsp::IqDemodulator* iq_demod,
                             decode::DecoderEngine* decoders,
                             SignalMode* signal_mode,
                             const DecoderQuickPreset& preset,
                             bool control_writable);

} // namespace tefconsole::engine
