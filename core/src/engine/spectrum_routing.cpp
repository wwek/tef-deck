#include "tefdeck/engine/spectrum_routing.h"

#include <cctype>

namespace tefdeck::engine {
namespace {

std::string toLowerAsciiRouting(std::string s)
{
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

SpectrumRoutingDecision finalizeRoute(SpectrumSource effective,
                                      bool is_auto,
                                      bool audio_stream_running,
                                      SpectrumFallbackReason fallback)
{
    SpectrumRoutingDecision out;
    out.effective_source = effective;
    out.is_auto = is_auto;
    out.allow_tap_to_tune =
        (effective == SpectrumSource::DirectIf40k || effective == SpectrumSource::UsbIq48k);
    out.needs_audio_playback =
        (effective == SpectrumSource::AudioFft && !audio_stream_running);
    out.fallback_reason = fallback;
    out.uses_direct_if_iq = (effective == SpectrumSource::DirectIf40k);
    out.uses_usb_iq = (effective == SpectrumSource::UsbIq48k);
    return out;
}

SpectrumSource pickAvailableFallback(const SpectrumRoutingInput& in,
                                     SpectrumSource preferred)
{
    if (preferred == SpectrumSource::DirectIf40k && in.has_direct_if_iq) {
        return SpectrumSource::DirectIf40k;
    }
    if (preferred == SpectrumSource::AudioFft && in.has_audio_fft) {
        return SpectrumSource::AudioFft;
    }
    if (in.has_audio_fft) {
        return SpectrumSource::AudioFft;
    }
    if (in.has_direct_if_iq) {
        return SpectrumSource::DirectIf40k;
    }
    if (in.has_audio_iq) {
        return SpectrumSource::AudioIq;
    }
    // 平台没有任何本地频谱能力时仍落到 AudioFft 并标记 needs_audio_playback，
    // 让 UI 诚实显示空态引导而不是静默黑屏；绝不自动回退到 UsbIq48k。
    return SpectrumSource::AudioFft;
}

} // namespace

const char* spectrumSourceKey(SpectrumSource source)
{
    switch (source) {
    case SpectrumSource::DirectIf40k:
        return "direct_if_40k";
    case SpectrumSource::UsbIq48k:
        return "usb_iq_48k";
    case SpectrumSource::AudioFft:
        return "audio_fft";
    case SpectrumSource::AudioIq:
        return "audio_iq";
    case SpectrumSource::Auto:
    default:
        return "auto";
    }
}

bool parseSpectrumSource(const std::string& text, SpectrumSource* out)
{
    if (out == nullptr) {
        return false;
    }
    const std::string lower = toLowerAsciiRouting(text);
    if (lower == "auto" || lower == "0" || lower.empty()) {
        *out = SpectrumSource::Auto;
        return true;
    }
    if (lower == "direct_if_40k" || lower == "direct" || lower == "direct_if" ||
        lower == "iq_ring" || lower == "dsp_ring" || lower == "1") {
        *out = SpectrumSource::DirectIf40k;
        return true;
    }
    if (lower == "usb_iq_48k" || lower == "usb_iq" || lower == "usb" || lower == "2") {
        *out = SpectrumSource::UsbIq48k;
        return true;
    }
    if (lower == "audio_fft" || lower == "audio" || lower == "af" || lower == "3") {
        *out = SpectrumSource::AudioFft;
        return true;
    }
    if (lower == "audio_iq" || lower == "4") {
        *out = SpectrumSource::AudioIq;
        return true;
    }
    return false;
}

const char* spectrumFallbackReasonKey(SpectrumFallbackReason reason)
{
    switch (reason) {
    case SpectrumFallbackReason::DirectIfUnsupported:
        return "direct_if_unsupported";
    case SpectrumFallbackReason::UsbIqUnsupported:
        return "usb_iq_unsupported";
    case SpectrumFallbackReason::AudioFftUnsupported:
        return "audio_fft_unsupported";
    case SpectrumFallbackReason::AudioIqUnsupported:
        return "audio_iq_unsupported";
    case SpectrumFallbackReason::None:
    default:
        return "none";
    }
}

bool isNarrowbandSpectrumScene(protocol::Band band, protocol::Demod demod)
{
    switch (band) {
    case protocol::Band::LW:
    case protocol::Band::MW:
    case protocol::Band::SW:
    case protocol::Band::AIR:
        return true;
    case protocol::Band::FM:
    case protocol::Band::OIRT:
    default:
        break;
    }
    switch (demod) {
    case protocol::Demod::AM:
    case protocol::Demod::SAM:
    case protocol::Demod::USB:
    case protocol::Demod::LSB:
    case protocol::Demod::CW:
    case protocol::Demod::RTTY:
    case protocol::Demod::PSK:
    case protocol::Demod::NFM:
        return true;
    case protocol::Demod::WFM:
    default:
        return false;
    }
}

bool hostSupportsDirectIfIq(bool connected,
                            bool extended,
                            bool cap_iq_supported,
                            bool cap_dsp_ring_known,
                            bool cap_dsp_ring_iq,
                            bool is_xdr_tcp,
                            protocol::Demod demod)
{
    if (!connected || !extended) {
        return false;
    }
    // @IQ 机内直采在 WFM 下会被固件拒绝（dsp_ring_iq_requires_non_wfm）。
    if (demod == protocol::Demod::WFM) {
        return false;
    }
    if (cap_dsp_ring_known) {
        return cap_dsp_ring_iq;
    }
    return is_xdr_tcp && cap_iq_supported;
}

SpectrumRoutingDecision resolveSpectrumRoute(const SpectrumRoutingInput& input)
{
    const bool audio_running = input.audio_stream_running;

    if (input.selection == SpectrumSource::Auto) {
        const bool narrow = isNarrowbandSpectrumScene(input.band, input.demod);
        SpectrumSource chosen = SpectrumSource::AudioFft;
        SpectrumFallbackReason fallback = SpectrumFallbackReason::None;
        if (narrow) {
            if (input.has_direct_if_iq) {
                chosen = SpectrumSource::DirectIf40k;
            } else {
                chosen = SpectrumSource::AudioFft;
                if (!input.has_audio_fft) {
                    fallback = SpectrumFallbackReason::AudioFftUnsupported;
                }
            }
        } else {
            // 宽带调频（FM + WFM）：优先 0–16 kHz 音频频谱
            if (input.has_audio_fft) {
                chosen = SpectrumSource::AudioFft;
            } else if (input.has_direct_if_iq) {
                chosen = SpectrumSource::DirectIf40k;
                fallback = SpectrumFallbackReason::AudioFftUnsupported;
            } else {
                chosen = SpectrumSource::AudioFft;
                fallback = SpectrumFallbackReason::AudioFftUnsupported;
            }
        }
        return finalizeRoute(chosen, true, audio_running, fallback);
    }

    // 手动锁定：物理支持则保持锁定，不因切波段/切模式擅自切回。
    bool available = false;
    switch (input.selection) {
    case SpectrumSource::DirectIf40k:
        available = input.has_direct_if_iq;
        break;
    case SpectrumSource::UsbIq48k:
        available = input.has_usb_iq;
        break;
    case SpectrumSource::AudioFft:
        available = input.has_audio_fft;
        break;
    case SpectrumSource::AudioIq:
        available = input.has_audio_iq;
        break;
    case SpectrumSource::Auto:
    default:
        available = false;
        break;
    }
    if (available) {
        return finalizeRoute(input.selection, false, audio_running, SpectrumFallbackReason::None);
    }

    SpectrumFallbackReason reason = SpectrumFallbackReason::None;
    SpectrumSource fallback_source = SpectrumSource::AudioFft;
    switch (input.selection) {
    case SpectrumSource::DirectIf40k:
        reason = SpectrumFallbackReason::DirectIfUnsupported;
        fallback_source = pickAvailableFallback(input, SpectrumSource::AudioFft);
        break;
    case SpectrumSource::UsbIq48k:
        reason = SpectrumFallbackReason::UsbIqUnsupported;
        fallback_source = pickAvailableFallback(input, SpectrumSource::AudioFft);
        break;
    case SpectrumSource::AudioFft:
        reason = SpectrumFallbackReason::AudioFftUnsupported;
        fallback_source = pickAvailableFallback(input, SpectrumSource::DirectIf40k);
        break;
    case SpectrumSource::AudioIq:
        reason = SpectrumFallbackReason::AudioIqUnsupported;
        fallback_source = pickAvailableFallback(input, SpectrumSource::AudioFft);
        break;
    case SpectrumSource::Auto:
    default:
        break;
    }
    return finalizeRoute(fallback_source, false, audio_running, reason);
}

} // namespace tefdeck::engine
