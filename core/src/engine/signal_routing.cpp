#include "tefdeck/engine/signal_routing.h"

#include "tefdeck/audio/net_audio_receiver.h"
#include "tefdeck/engine/controller.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

namespace tefdeck::engine {
namespace {

std::string toLowerAscii(std::string s)
{
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

bool isSsbAudioDecoder(decode::DecoderMode mode)
{
    switch (mode) {
    case decode::DecoderMode::FT8:
    case decode::DecoderMode::WSPR:
    case decode::DecoderMode::WEFAX:
    case decode::DecoderMode::RTTY:
    case decode::DecoderMode::PSK31:
    case decode::DecoderMode::NAVTEX:
    case decode::DecoderMode::CW:
        return true;
    default:
        return false;
    }
}

bool isTunerInBroadcastDemod(protocol::Demod demod, protocol::RawMode raw_mode)
{
    if (raw_mode != protocol::RawMode::Off) {
        return false;
    }
    switch (demod) {
    case protocol::Demod::WFM:
    case protocol::Demod::AM:
    case protocol::Demod::NFM:
    case protocol::Demod::SAM:
        return true;
    default:
        return false;
    }
}

std::string formatIqBwShort(double bw_hz)
{
    char buf[32];
    if (bw_hz >= 1000.0) {
        const double khz = bw_hz / 1000.0;
        if (std::fabs(khz - std::round(khz)) < 0.05) {
            std::snprintf(buf, sizeof(buf), "%.0fk", khz);
        } else {
            std::snprintf(buf, sizeof(buf), "%.1fk", khz);
        }
    } else {
        std::snprintf(buf, sizeof(buf), "%.0fHz", bw_hz);
    }
    return std::string(buf);
}

const char* dataPlaneLabelEn(DataPlane plane)
{
    switch (plane) {
    case DataPlane::UsbUac:
        return "USB Audio";
    case DataPlane::LocalSoundCard:
        return "Sound Card";
    case DataPlane::HttpPull:
        return "HTTP Audio";
    case DataPlane::RtpPush:
        return "RTP Audio";
    case DataPlane::None:
    default:
        return "No Audio";
    }
}

const char* dataPlaneLabelZh(DataPlane plane)
{
    switch (plane) {
    case DataPlane::UsbUac:
        return "USB Audio";
    case DataPlane::LocalSoundCard:
        return "声卡音频";
    case DataPlane::HttpPull:
        return "HTTP 网络音频";
    case DataPlane::RtpPush:
        return "RTP 网络音频";
    case DataPlane::None:
    default:
        return "未接入音频";
    }
}

} // namespace

const char* controlPlaneKey(ControlPlane plane)
{
    switch (plane) {
    case ControlPlane::AudioOnly:
        return "audio_only";
    case ControlPlane::UsbSerial:
        return "usb_serial";
    case ControlPlane::XdrTcp:
        return "xdr_tcp";
    default:
        return "audio_only";
    }
}

const char* dataPlaneKey(DataPlane plane)
{
    switch (plane) {
    case DataPlane::None:
        return "none";
    case DataPlane::LocalSoundCard:
        return "sound_card";
    case DataPlane::UsbUac:
        return "usb_uac";
    case DataPlane::HttpPull:
        return "http_pull";
    case DataPlane::RtpPush:
        return "rtp_push";
    default:
        return "none";
    }
}

const char* signalModeKey(SignalMode mode)
{
    switch (mode) {
    case SignalMode::Audio:
        return "audio";
    case SignalMode::Iq40k:
        return "iq40k";
    case SignalMode::DiscIf:
        return "disc_if";
    default:
        return "audio";
    }
}

const char* signalModeDisplayEn(SignalMode mode)
{
    switch (mode) {
    case SignalMode::Audio:
        return "Audio";
    case SignalMode::Iq40k:
        return "Continuous IQ (48 kHz)";
    case SignalMode::DiscIf:
        return "Disc / IF";
    default:
        return "Audio";
    }
}

const char* signalModeDisplayZh(SignalMode mode)
{
    switch (mode) {
    case SignalMode::Audio:
        return "标准音频";
    case SignalMode::Iq40k:
        return "连续 IQ（48 kHz）";
    case SignalMode::DiscIf:
        return "Disc / IF";
    default:
        return "标准音频";
    }
}

bool parseSignalMode(const std::string& text, SignalMode* out)
{
    if (out == nullptr) {
        return false;
    }
    const std::string lower = toLowerAscii(text);
    if (lower == "audio" || lower == "af" || lower == "0") {
        *out = SignalMode::Audio;
        return true;
    }
    if (lower == "iq" || lower == "iq40k" || lower == "iq_40k" || lower == "1") {
        *out = SignalMode::Iq40k;
        return true;
    }
    if (lower == "disc" || lower == "disc_if" || lower == "discif" || lower == "if" || lower == "2") {
        *out = SignalMode::DiscIf;
        return true;
    }
    return false;
}

const char* hintSeverityKey(HintSeverity severity)
{
    switch (severity) {
    case HintSeverity::Info:
        return "info";
    case HintSeverity::Warning:
        return "warning";
    case HintSeverity::None:
    default:
        return "none";
    }
}

const char* hintActionKey(HintAction action)
{
    switch (action) {
    case HintAction::OpenDataPlane:
        return "open_data_plane";
    case HintAction::SwitchToIq40k:
        return "switch_iq40k";
    case HintAction::SwitchToDiscIf:
        return "switch_disc_if";
    case HintAction::SwitchToAudio:
        return "switch_audio";
    case HintAction::None:
    default:
        return "none";
    }
}

RoutingAdvice SignalRoutingAdvisor::evaluate(const RoutingContext& ctx)
{
    RoutingAdvice out;
    const bool has_decoder = (ctx.active_decoder != decode::DecoderMode::Off);
    const std::string dec_name =
        has_decoder ? std::string(decode::decoderModeName(ctx.active_decoder)) : std::string();

    // 1. Build concise signal flow chain string.
    if (!ctx.data_running || ctx.data_plane == DataPlane::None) {
        if (has_decoder) {
            out.flow_chain_en = "No Audio (Control only) -> " + dec_name + " waiting";
            out.flow_chain_zh = "未接入音频 (仅控台) -> " + dec_name + " 等待中";
        } else {
            out.flow_chain_en = "No Audio (Control only)";
            out.flow_chain_zh = "未接入音频 (仅控台)";
        }
    } else if (ctx.signal_mode == SignalMode::Iq40k) {
        const std::string iq_stage = std::string(dsp::iqDemodModeName(ctx.iq_demod_mode)) + " " +
                                     formatIqBwShort(ctx.iq_bandwidth_hz);
        if (has_decoder) {
            out.flow_chain_en = "Continuous IQ (48 kHz) -> " + iq_stage + " -> " + dec_name;
            out.flow_chain_zh = "连续 IQ（48 kHz） -> " + iq_stage + " -> " + dec_name;
        } else {
            out.flow_chain_en = "Continuous IQ (48 kHz) -> " + iq_stage + " -> Monitor";
            out.flow_chain_zh = "连续 IQ（48 kHz） -> " + iq_stage + " -> 监听";
        }
    } else if (ctx.signal_mode == SignalMode::DiscIf) {
        if (has_decoder) {
            out.flow_chain_en = "Disc / IF -> " + dec_name + " / Wideband";
            out.flow_chain_zh = "Disc / IF -> " + dec_name + " / 宽带频谱";
        } else {
            out.flow_chain_en = "Disc / IF -> Wideband Spectrum";
            out.flow_chain_zh = "Disc / IF -> 宽带频谱";
        }
    } else {
        const std::string src_en = dataPlaneLabelEn(ctx.data_plane);
        const std::string src_zh = dataPlaneLabelZh(ctx.data_plane);
        if (has_decoder) {
            out.flow_chain_en = src_en + " -> " + dec_name;
            out.flow_chain_zh = src_zh + " -> " + dec_name;
        } else {
            out.flow_chain_en = src_en + " -> Spectrum & Monitor";
            out.flow_chain_zh = src_zh + " -> 频谱与监听";
        }
    }

    // 2. Evaluate gentle fallback hint (invisible when everything matches).
    // Priority 1: Hardware explicitly reports i2s=0 and no audio input is active.
    if ((!ctx.data_running || ctx.data_plane == DataPlane::None) &&
        ctx.control_connected &&
        ctx.cap_has_i2s == protocol::TriState::False) {
        out.severity = has_decoder ? HintSeverity::Warning : HintSeverity::Info;
        out.hint_key = "no_i2s_audio";
        out.hint_en =
            "Firmware reports no digital audio input (e.g. DP-666). Connect a 3.5 mm audio cable and select sound card input for waterfall, recording, or decoding.";
        out.hint_zh =
            "当前固件无数字音频输入（如 DP-666）；如需瀑布图、录音或解码，请接 3.5mm 音频线并选择声卡输入。";
        out.action = HintAction::OpenDataPlane;
        out.action_label_en = "Select Audio";
        out.action_label_zh = "选择声卡输入";
        return out;
    }

    // Priority 2: Decoder is active, but no audio data plane is running.
    if ((!ctx.data_running || ctx.data_plane == DataPlane::None) && has_decoder) {
        out.severity = HintSeverity::Warning;
        out.hint_key = "no_audio_for_decoder";
        out.hint_en =
            "No audio data source active. Pick a local sound card or start companion network audio to decode.";
        out.hint_zh =
            "当前未接入音频数据面，请选择本机声卡或开启网络音频以开始解码。";
        out.action = HintAction::OpenDataPlane;
        out.action_label_en = "Audio Input";
        out.action_label_zh = "配置音频源";
        return out;
    }

    // If no audio is running and no decoder is active (e.g. pure control console with unknown/true I2S), stay quiet.
    if (!ctx.data_running || ctx.data_plane == DataPlane::None) {
        return out;
    }

    // Priority 3: DRM30 selected while in standard Audio mode -> needs 12 kHz IF (Disc/IF) or 40 kHz IQ.
    if (ctx.active_decoder == decode::DecoderMode::DRM && ctx.signal_mode == SignalMode::Audio) {
        out.severity = HintSeverity::Warning;
        out.hint_key = "drm_needs_if_or_iq";
        out.hint_en =
            "DRM30 requires 12 kHz IF (Disc / IF) or Continuous IQ (48 kHz) input; standard demodulated audio cannot decode OFDM.";
        out.hint_zh =
            "DRM30 需要 12 kHz 中频（Disc / IF）或连续 IQ（48 kHz）输入，标准已解调音频无法解调 OFDM。";
        // Only recommend 40 kHz complex IQ when firmware explicitly advertises complex IQ;
        // real 12 kHz Low-IF (lowif12) belongs in Disc / IF passthrough.
        if (ctx.cap_iq_complex_supported) {
            out.action = HintAction::SwitchToIq40k;
            out.action_label_en = "Switch to Continuous IQ (48 kHz)";
            out.action_label_zh = "切到连续 IQ（48 kHz）";
        } else {
            out.action = HintAction::SwitchToDiscIf;
            out.action_label_en = "Switch to Disc / IF";
            out.action_label_zh = "切到 Disc / IF";
        }
        return out;
    }

    // Priority 4: Standard Audio mode + connected TEF6686 in broadcast AM/FM/NFM/SAM + SSB digital decoder.
    // Crucially stays silent in Audio-Only mode (Case 6: external SSB transceiver on sound card).
    if (ctx.signal_mode == SignalMode::Audio &&
        ctx.control_plane != ControlPlane::AudioOnly &&
        ctx.control_connected &&
        isSsbAudioDecoder(ctx.active_decoder) &&
        isTunerInBroadcastDemod(ctx.tuner_demod, ctx.tuner_raw_mode)) {
        out.severity = HintSeverity::Warning;
        out.hint_key = "ssb_decoder_on_am_fm";
        out.hint_en =
            "Needs USB single-sideband audio or Continuous IQ (48 kHz); ignore if your sound card is fed by an external SSB radio.";
        out.hint_zh =
            "需要 USB 单边带音频或连续 IQ（48 kHz）；若声卡接外置 SSB 电台请忽略。";
        out.action = HintAction::SwitchToIq40k;
        out.action_label_en = "Switch to Continuous IQ (48 kHz)";
        out.action_label_zh = "切到连续 IQ（48 kHz）";
        return out;
    }

    // Priority 5: Disc / IF passthrough active while user selects a standard mono AF decoder.
    if (ctx.signal_mode == SignalMode::DiscIf &&
        has_decoder &&
        ctx.active_decoder != decode::DecoderMode::DRM) {
        out.severity = HintSeverity::Info;
        out.hint_key = "disc_if_with_af_decoder";
        out.hint_en =
            "Signal mode is Disc / IF passthrough; standard decoders usually expect demodulated Audio or Continuous IQ (48 kHz).";
        out.hint_zh =
            "当前为 Disc / IF 宽带直通形态，常规数字解码器通常需要标准音频或连续 IQ（48 kHz）软解。";
        out.action = HintAction::SwitchToAudio;
        out.action_label_en = "Switch to Audio";
        out.action_label_zh = "切回标准音频";
        return out;
    }

    return out;
}

IqDecoderRecommendation recommendedIqForDecoder(decode::DecoderMode decoder)
{
    switch (decoder) {
    case decode::DecoderMode::CW:
        return {true, dsp::IqDemodMode::CW, 500.0};
    case decode::DecoderMode::FT8:
    case decode::DecoderMode::WSPR:
    case decode::DecoderMode::WEFAX:
    case decode::DecoderMode::PSK31:
    case decode::DecoderMode::RTTY:
    case decode::DecoderMode::NAVTEX:
    case decode::DecoderMode::SSTV:
        return {true, dsp::IqDemodMode::USB, 2700.0};
    default:
        return {false, dsp::IqDemodMode::USB, 2700.0};
    }
}

std::optional<SignalMode> recommendedSignalModeForFormat(protocol::SignalFormat fmt)
{
    switch (fmt) {
    case protocol::SignalFormat::ComplexIq:
        return SignalMode::Iq40k;
    case protocol::SignalFormat::RealIf:
    case protocol::SignalFormat::RealDisc:
        return SignalMode::DiscIf;
    case protocol::SignalFormat::RealAf:
        return SignalMode::Audio;
    case protocol::SignalFormat::Unknown:
    default:
        return std::nullopt;
    }
}

std::string buildCompanionHttpAudioUrl(const std::string& host, const RadioState& cap_state)
{
    if (host.empty()) {
        return {};
    }
    auto hasUnsafeChars = [](const std::string& s) {
        for (unsigned char ch : s) {
            if (ch <= 0x20U || ch == 0x7FU || ch == '@') {
                return true;
            }
        }
        return false;
    };
    if (hasUnsafeChars(host) || host.find('/') != std::string::npos) {
        return {};
    }

    std::string bare_host = host;
    if (bare_host.size() >= 2 && bare_host.front() == '[' && bare_host.back() == ']') {
        bare_host = bare_host.substr(1, bare_host.size() - 2);
    }
    if (bare_host.empty()) {
        return {};
    }
    const std::string norm_host = toLowerAscii(bare_host);
    const bool is_ipv6 = bare_host.find(':') != std::string::npos;
    const std::string host_part = is_ipv6 ? ("[" + bare_host + "]") : bare_host;

    std::string candidate;
    if (cap_state.cap_has_net) {
        const std::string& raw = cap_state.cap_net_audio_http;
        if (raw.empty()) {
            // Firmware explicitly advertised @CAP,net with no HTTP audio endpoint.
            return {};
        }
        if (hasUnsafeChars(raw)) {
            return {};
        }
        const std::string raw_lower = toLowerAscii(raw);
        if (raw_lower.rfind("http://", 0) == 0) {
            // Only permit an absolute http:// URL if it strictly matches the connected XDR host
            // (prevents cross-host / loopback / link-local SSRF from untrusted servers).
            audio::ParsedAudioUrl parsed;
            if (!audio::parseSafeHttpAudioUrl(raw, &parsed)) {
                return {};
            }
            if (toLowerAscii(parsed.host) != norm_host) {
                return {};
            }
            candidate = raw;
        } else {
            // Reject https://, any other scheme, protocol-relative //host, or non-root paths.
            if (raw.find("://") != std::string::npos || raw.rfind("//", 0) == 0 ||
                raw.front() != '/') {
                return {};
            }
            const int port =
                (cap_state.cap_net_http_port > 0 && cap_state.cap_net_http_port <= 65535)
                    ? cap_state.cap_net_http_port
                    : 80;
            if (port == 80) {
                candidate = "http://" + host_part + raw;
            } else {
                candidate = "http://" + host_part + ":" + std::to_string(port) + raw;
            }
        }
    } else {
        // Legacy fallback when peer did not advertise @CAP,net.
        candidate = "http://" + host_part + "/audio";
    }

    // Final egress gate: must pass strict HTTP audio URL validation and stay on the same host.
    audio::ParsedAudioUrl verified;
    if (!audio::parseSafeHttpAudioUrl(candidate, &verified) ||
        toLowerAscii(verified.host) != norm_host) {
        return {};
    }
    return candidate;
}

uint16_t companionRtpPort(const RadioState& cap_state, uint16_t fallback)
{
    if (cap_state.cap_has_net && cap_state.cap_net_rtp_port > 0 &&
        cap_state.cap_net_rtp_port <= 65535) {
        return static_cast<uint16_t>(cap_state.cap_net_rtp_port);
    }
    return fallback;
}

DataPlane classifyLocalInputDataPlane(const std::string& active_input_name,
                                      protocol::TriState cap_has_i2s)
{
    if (active_input_name == "Network Audio") {
        return DataPlane::None;
    }
    const std::string lower = toLowerAscii(active_input_name);
    const bool explicit_tef_uac = lower.find("tef") != std::string::npos ||
                                lower.find("uac") != std::string::npos ||
                                lower.find("esp32") != std::string::npos ||
                                lower.find("fmdx") != std::string::npos;
    if (explicit_tef_uac) {
        return DataPlane::UsbUac;
    }
    if (cap_has_i2s == protocol::TriState::False) {
        return DataPlane::LocalSoundCard;
    }
    if (cap_has_i2s == protocol::TriState::True &&
        lower.find("usb") != std::string::npos) {
        return DataPlane::UsbUac;
    }
    return DataPlane::LocalSoundCard;
}

const char* iqSourceKindKey(IqSourceKind kind)
{
    switch (kind) {
    case IqSourceKind::UsbUacMem:
        return "usb_uac_mem";
    case IqSourceKind::XdrDspRing:
        return "xdr_dsp_ring";
    case IqSourceKind::None:
    default:
        return "none";
    }
}

IqSourceKind resolveActiveIqSource(SignalMode signal_mode, bool dsp_ring_iq_view)
{
    if (dsp_ring_iq_view) {
        return IqSourceKind::XdrDspRing;
    }
    if (signal_mode == SignalMode::Iq40k) {
        return IqSourceKind::UsbUacMem;
    }
    return IqSourceKind::None;
}

bool isDspMemoryIqFormat(protocol::SignalFormat sig_format, const std::string& iq_mode,
                         const std::string& sig_tap)
{
    if (sig_format != protocol::SignalFormat::ComplexIq) {
        return false;
    }
    return toLowerAscii(iq_mode) == "mem" || toLowerAscii(sig_tap) == "i2s_mem";
}

std::string resolveEffectiveSigTap(protocol::RawMode raw_mode,
                                   protocol::SignalFormat sig_format,
                                   const std::string& iq_mode,
                                   const std::string& sig_tap)
{
    if (!sig_tap.empty()) {
        return sig_tap;
    }
    if (raw_mode == protocol::RawMode::IQ &&
        sig_format == protocol::SignalFormat::ComplexIq &&
        toLowerAscii(iq_mode) == "mem") {
        return "i2s_mem";
    }
    return {};
}

bool canRequestDspMemoryIq(const RadioState& state)
{
    if (!state.connected || !state.session_ready ||
        state.auth_role == AuthRole::Guest ||
        state.protocol_mode != protocol::ProtocolMode::Extended) {
        return false;
    }
    if (isDspMemoryIqFormat(state.sig_format, state.iq_mode, state.sig_tap)) {
        return true;
    }
    if (!state.cap_iq_complex_supported) {
        return false;
    }
    for (const auto& mode : state.cap_iq_modes_list) {
        if (toLowerAscii(mode) == "mem") {
            return true;
        }
    }
    return false;
}

std::string formatDataPlaneSlotLabel(DataPlane plane, SignalMode mode,
                                     bool dsp_memory_iq, bool chinese)
{
    const std::string mode_lbl =
        chinese ? signalModeDisplayZh(mode) : signalModeDisplayEn(mode);
    (void)dsp_memory_iq;
    switch (plane) {
    case DataPlane::UsbUac:
        if (mode == SignalMode::Iq40k) {
            return chinese ? "USB 连续 IQ（48 kHz）" : "USB IQ (48 kHz)";
        }
        return (chinese ? "USB 音频 · " : "USB Audio · ") + mode_lbl;
    case DataPlane::HttpPull:
        return (chinese ? "HTTP 网络音频 · " : "HTTP Audio · ") + mode_lbl;
    case DataPlane::RtpPush:
        return (chinese ? "RTP 网络音频 · " : "RTP Audio · ") + mode_lbl;
    case DataPlane::LocalSoundCard:
        return (chinese ? "声卡输入 · " : "Sound Card · ") + mode_lbl;
    case DataPlane::None:
    default:
        return chinese ? "未接入音频 (仅控台)" : "No Audio (Control only)";
    }
}

std::string formatRawSignalLabel(protocol::RawMode raw_mode,
                                 protocol::SignalFormat sig_format,
                                 int sig_bw_hz,
                                 int iq_bw_khz,
                                 const std::string& iq_mode)
{
    const int bw_hz = sig_bw_hz > 0 ? sig_bw_hz : (iq_bw_khz > 0 ? iq_bw_khz * 1000 : 0);
    const std::string bw_str = bw_hz > 0 ? protocol::formatBandwidthLabel(bw_hz) : "";
    const std::string mode_lower = toLowerAscii(iq_mode);
    if (sig_format == protocol::SignalFormat::ComplexIq ||
        (raw_mode == protocol::RawMode::IQ &&
         sig_format != protocol::SignalFormat::RealIf &&
         mode_lower != "if" && mode_lower != "off" && !mode_lower.empty())) {
        return bw_str.empty() ? "IQ Raw" : ("IQ " + bw_str);
    }
    if (sig_format == protocol::SignalFormat::RealIf ||
        (raw_mode == protocol::RawMode::IQ &&
         (mode_lower == "if" || mode_lower.empty()))) {
        return bw_str.empty() ? "IF Raw" : ("IF " + bw_str);
    }
    if (sig_format == protocol::SignalFormat::RealDisc ||
        raw_mode == protocol::RawMode::DISC) {
        return bw_str.empty() ? "Disc Raw" : ("Disc " + bw_str);
    }
    if (!bw_str.empty()) {
        return "IF " + bw_str;
    }
    return "Disc / IF";
}

const std::vector<DecoderQuickPreset>& decoderQuickPresets()
{
    using decode::DecoderMode;
    using dsp::IqDemodMode;
    using protocol::Band;
    using protocol::Demod;

    static const std::vector<DecoderQuickPreset> presets = {
        // FT8 & FT4
        {DecoderMode::FT8, "ft8_40m", "40m FT8 · 7.074", "40m FT8 · 7.074 MHz",
         7074, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "40m FT8 dial (USB)", "40m FT8 常用频点 (USB)"},
        {DecoderMode::FT8, "ft8_20m", "20m FT8 · 14.074", "20m FT8 · 14.074 MHz",
         14074, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "20m FT8 dial (USB)", "20m FT8 常用频点 (USB)"},
        {DecoderMode::FT8, "ft8_15m", "15m FT8 · 21.074", "15m FT8 · 21.074 MHz",
         21074, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "15m FT8 dial (USB)", "15m FT8 常用频点 (USB)"},
        {DecoderMode::FT8, "ft8_10m", "10m FT8 · 28.074", "10m FT8 · 28.074 MHz",
         28074, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "10m FT8 dial (USB)", "10m FT8 常用频点 (USB)"},
        {DecoderMode::FT8, "ft4_40m", "40m FT4 · 7.047", "40m FT4 · 7.047 MHz",
         7047, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "40m FT4 calling frequency (7.0475 MHz USB)", "40m FT4 频点 (7.0475 MHz USB)"},
        {DecoderMode::FT8, "ft4_20m", "20m FT4 · 14.080", "20m FT4 · 14.080 MHz",
         14080, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "20m FT4 calling frequency (USB)", "20m FT4 常用频点 (USB)"},

        // WSPR
        {DecoderMode::WSPR, "wspr_40m", "40m WSPR · 7.038", "40m WSPR · 7.038 MHz",
         7038, Band::SW, Demod::USB, IqDemodMode::USB, 2500.0, false,
         "40m WSPR dial (7.0386 MHz USB)", "40m WSPR 频点 (7.0386 MHz USB)"},
        {DecoderMode::WSPR, "wspr_20m", "20m WSPR · 14.095", "20m WSPR · 14.095 MHz",
         14095, Band::SW, Demod::USB, IqDemodMode::USB, 2500.0, false,
         "20m WSPR dial (14.0956 MHz USB)", "20m WSPR 频点 (14.0956 MHz USB)"},
        {DecoderMode::WSPR, "wspr_15m", "15m WSPR · 21.094", "15m WSPR · 21.094 MHz",
         21094, Band::SW, Demod::USB, IqDemodMode::USB, 2500.0, false,
         "15m WSPR dial (21.0946 MHz USB)", "15m WSPR 频点 (21.0946 MHz USB)"},

        // APRS
        {DecoderMode::APRS, "aprs_cn", "APRS CN · 144.640", "APRS 中国 · 144.640 MHz",
         144640, Band::FM, Demod::NFM, IqDemodMode::AM, 12000.0, false,
         "China / Asia VHF APRS 1200 Bd NFM", "中国常用 VHF APRS 1200 Bd NFM"},
        {DecoderMode::APRS, "aprs_eu", "APRS EU · 144.800", "APRS 欧洲 · 144.800 MHz",
         144800, Band::FM, Demod::NFM, IqDemodMode::AM, 12000.0, false,
         "Europe / Region 1 VHF APRS 1200 Bd NFM", "欧洲 1 区 APRS 1200 Bd NFM"},
        {DecoderMode::APRS, "aprs_na", "APRS NA · 144.390", "APRS 北美 · 144.390 MHz",
         144390, Band::FM, Demod::NFM, IqDemodMode::AM, 12000.0, false,
         "North America VHF APRS 1200 Bd NFM", "北美常用 APRS 1200 Bd NFM"},

        // WEFAX
        {DecoderMode::WEFAX, "wefax_jmh_3", "JMH Tokyo · 3.622", "JMH 东京气象 · 3.622 MHz",
         3622, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "JMH Tokyo night HF WEFAX (120 LPM, USB)", "东京气象传真夜间频点 (120 LPM, USB)"},
        {DecoderMode::WEFAX, "wefax_jmh_7", "JMH Tokyo · 7.795", "JMH 东京气象 · 7.795 MHz",
         7795, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "JMH Tokyo primary HF WEFAX (120 LPM, USB)", "东京气象传真主频点 (120 LPM, USB)"},
        {DecoderMode::WEFAX, "wefax_jmh_13", "JMH Tokyo · 13.988", "JMH 东京气象 · 13.988 MHz",
         13988, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "JMH Tokyo daytime HF WEFAX (120 LPM, USB)", "东京气象传真白天频点 (120 LPM, USB)"},
        {DecoderMode::WEFAX, "wefax_ddh47", "DDH47 · 7.880", "DDH47 汉堡气象 · 7.880 MHz",
         7880, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "DWD Hamburg HF WEFAX (120 LPM, USB)", "汉堡气象传真频点 (120 LPM, USB)"},

        // NAVTEX
        {DecoderMode::NAVTEX, "navtex_518", "NAVTEX Intl · 518 kHz", "国际 NAVTEX · 518 kHz",
         518, Band::MW, Demod::USB, IqDemodMode::USB, 2000.0, false,
         "International English NAVTEX (518 kHz)", "国际英文航海警告 (518 kHz)"},
        {DecoderMode::NAVTEX, "navtex_490", "NAVTEX Local · 490 kHz", "本地 NAVTEX · 490 kHz",
         490, Band::MW, Demod::USB, IqDemodMode::USB, 2000.0, false,
         "National / local language NAVTEX (490 kHz)", "本国语言航海警告 (490 kHz)"},
        {DecoderMode::NAVTEX, "navtex_4209", "HF NAVTEX · 4.209", "短波 NAVTEX · 4.209 MHz",
         4209, Band::SW, Demod::USB, IqDemodMode::USB, 2000.0, false,
         "HF NAVTEX tropical channel (4209.5 kHz)", "短波航海警告频道 (4209.5 kHz)"},

        // CW
        {DecoderMode::CW, "cw_40m", "40m CW · 7.020", "40m CW · 7.020 MHz",
         7020, Band::SW, Demod::CW, IqDemodMode::CW, 500.0, false,
         "40m CW DX sub-band", "40m CW 常用呼叫频段"},
        {DecoderMode::CW, "cw_20m", "20m CW · 14.020", "20m CW · 14.020 MHz",
         14020, Band::SW, Demod::CW, IqDemodMode::CW, 500.0, false,
         "20m CW DX sub-band", "20m CW 常用呼叫频段"},

        // RTTY
        {DecoderMode::RTTY, "rtty_40m", "40m RTTY · 7.040", "40m RTTY · 7.040 MHz",
         7040, Band::SW, Demod::RTTY, IqDemodMode::USB, 2000.0, false,
         "40m amateur RTTY", "40m 业余 RTTY 频点"},
        {DecoderMode::RTTY, "rtty_20m", "20m RTTY · 14.085", "20m RTTY · 14.085 MHz",
         14085, Band::SW, Demod::RTTY, IqDemodMode::USB, 2000.0, false,
         "20m amateur RTTY", "20m 业余 RTTY 频点"},

        // PSK31
        {DecoderMode::PSK31, "psk_40m", "40m PSK31 · 7.070", "40m PSK31 · 7.070 MHz",
         7070, Band::SW, Demod::PSK, IqDemodMode::USB, 2400.0, false,
         "40m PSK31 calling frequency", "40m PSK31 常用频点"},
        {DecoderMode::PSK31, "psk_20m", "20m PSK31 · 14.070", "20m PSK31 · 14.070 MHz",
         14070, Band::SW, Demod::PSK, IqDemodMode::USB, 2400.0, false,
         "20m PSK31 calling frequency", "20m PSK31 常用频点"},

        // SSTV
        {DecoderMode::SSTV, "sstv_20m", "20m SSTV · 14.230", "20m SSTV · 14.230 MHz",
         14230, Band::SW, Demod::USB, IqDemodMode::USB, 2700.0, false,
         "20m HF SSTV calling frequency (USB)", "20m 短波慢扫描电视主频点 (USB)"},
        {DecoderMode::SSTV, "sstv_iss", "ISS SSTV · 145.800", "空间站 SSTV · 145.800 MHz",
         145800, Band::FM, Demod::NFM, IqDemodMode::AM, 12000.0, false,
         "ISS VHF SSTV downlink (NFM)", "国际空间站 SSTV 下行频点 (NFM)"},

        // DRM30
        {DecoderMode::DRM, "drm_31m", "DRM30 31m · 9.655", "DRM30 31m · 9.655 MHz",
         9655, Band::SW, Demod::WFM, IqDemodMode::AM, 10000.0, true,
         "HF DRM30 broadcast (needs 12 kHz IF / IQ)", "短波 DRM30 频点（需 12 kHz 中频或 IQ）"},
        {DecoderMode::DRM, "drm_19m", "DRM30 19m · 15.720", "DRM30 19m · 15.720 MHz",
         15720, Band::SW, Demod::WFM, IqDemodMode::AM, 10000.0, true,
         "HF DRM30 broadcast (needs 12 kHz IF / IQ)", "短波 DRM30 频点（需 12 kHz 中频或 IQ）"},
    };
    return presets;
}

std::vector<DecoderQuickPreset> decoderQuickPresetsFor(decode::DecoderMode mode)
{
    std::vector<DecoderQuickPreset> result;
    const auto& all = decoderQuickPresets();
    if (mode == decode::DecoderMode::Off) {
        // Return a curated cross-mode quick-launch strip when no decoder is selected yet.
        static const char* const kFeatured[] = {
            "ft8_20m", "ft8_40m", "wspr_20m", "aprs_cn", "wefax_jmh_7", "navtex_518",
        };
        for (const char* id : kFeatured) {
            for (const auto& p : all) {
                if (std::string(p.id) == id) {
                    result.push_back(p);
                    break;
                }
            }
        }
        return result;
    }
    for (const auto& p : all) {
        if (p.decoder == mode) {
            result.push_back(p);
        }
    }
    return result;
}

bool applyDecoderQuickPresetLocal(dsp::IqDemodulator* iq_demod,
                                  decode::DecoderEngine* decoders,
                                  SignalMode* signal_mode,
                                  const DecoderQuickPreset& preset)
{
    if (preset.freq_khz == 0 || preset.decoder == decode::DecoderMode::Off) {
        return false;
    }

    if (decoders != nullptr) {
        decoders->selectMode(preset.decoder);
    }

    if (signal_mode != nullptr) {
        if (*signal_mode == SignalMode::Iq40k && iq_demod != nullptr) {
            iq_demod->setMode(preset.iq_mode);
            iq_demod->setBandwidthHz(preset.iq_bw_hz);
        } else if (preset.prefer_disc_if && *signal_mode == SignalMode::Audio) {
            *signal_mode = SignalMode::DiscIf;
            if (iq_demod != nullptr) {
                iq_demod->setEnabled(false);
            }
        }
    }
    return true;
}

void applyDecoderQuickPresetRadio(RadioController* radio,
                                  SignalMode active_signal_mode,
                                  const DecoderQuickPreset& preset,
                                  bool control_writable)
{
    if (radio == nullptr || !control_writable || preset.freq_khz == 0) {
        return;
    }
    const auto st = radio->snapshot();
    if (!st.connected || st.auth_role == AuthRole::Guest) {
        return;
    }

    (void)radio->setBandSmart(preset.band);
    (void)radio->tuneSmartKhz(preset.freq_khz);

    if (preset.prefer_disc_if) {
        if (st.protocol_mode == protocol::ProtocolMode::Extended) {
            if (st.cap_iq_lowif12 || st.cap_iq_supported) {
                (void)radio->enterSigIf(12);
            } else if (st.cap_disc_supported) {
                (void)radio->enterSigDisc(protocol::DiscProfile::Fm28);
            }
        }
    } else if (active_signal_mode != SignalMode::Iq40k) {
        // Never emit firmware @MODE / M while 40 kHz IQ output is active;
        // software IqDemodulator already handles sideband & bandwidth.
        (void)radio->setDemodSmart(preset.demod);
    }
}

bool applyDecoderQuickPreset(RadioController* radio,
                             dsp::IqDemodulator* iq_demod,
                             decode::DecoderEngine* decoders,
                             SignalMode* signal_mode,
                             const DecoderQuickPreset& preset,
                             bool control_writable)
{
    if (!applyDecoderQuickPresetLocal(iq_demod, decoders, signal_mode, preset)) {
        return false;
    }
    const SignalMode effective_mode =
        signal_mode != nullptr ? *signal_mode : SignalMode::Audio;
    applyDecoderQuickPresetRadio(radio, effective_mode, preset, control_writable);
    return true;
}

} // namespace tefdeck::engine
