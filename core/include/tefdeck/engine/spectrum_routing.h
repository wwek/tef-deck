#pragma once

#include "tefdeck/protocol/protocol.h"

#include <string>

namespace tefdeck::engine {

// ---------------------------------------------------------------------------
// 频谱自动路由引擎（Desktop / iOS / Android 三端共享的唯一决策真源）
// ---------------------------------------------------------------------------

// 用户可选的频谱来源；Auto 为默认。
enum class SpectrumSource : int {
    Auto = 0,        // 自动（推荐）
    DirectIf40k = 1, // 机内直采 40 kHz（@IQ / DSP Ring，允许点击拖动调台）
    UsbIq48k = 2,    // USB 连续 IQ 48 kHz（@SIG,iq,mem，会接管音频通路）
    AudioFft = 3,    // 音频频谱 AF（0–16 kHz，不哑音，禁止点击调台）
    AudioIq = 4,     // 音频口 IQ（平台可选能力）
};

const char* spectrumSourceKey(SpectrumSource source);
bool parseSpectrumSource(const std::string& text, SpectrumSource* out);

// 手动锁定源不可用时的诚实回退原因。
enum class SpectrumFallbackReason : int {
    None = 0,
    DirectIfUnsupported = 1, // 主机不支持机内直采
    UsbIqUnsupported = 2,    // 主机/平台不支持 USB 连续 IQ
    AudioFftUnsupported = 3, // 平台不支持本地音频 FFT
    AudioIqUnsupported = 4,  // 平台不支持音频口 IQ
};

const char* spectrumFallbackReasonKey(SpectrumFallbackReason reason);

struct SpectrumRoutingInput {
    protocol::Band band = protocol::Band::FM;
    protocol::Demod demod = protocol::Demod::WFM;
    bool has_direct_if_iq = false;      // 支持 @IQ / DSP Ring 机内直采
    bool has_usb_iq = false;            // 支持 @SIG,iq,mem + USB UAC
    bool has_audio_fft = false;         // 本地音频 FFT 可用
    bool has_audio_iq = false;          // 音频口 IQ 可用
    bool audio_stream_running = false;  // 音频流当前是否在播放/采集
    SpectrumSource selection = SpectrumSource::Auto;
};

struct SpectrumRoutingDecision {
    SpectrumSource effective_source = SpectrumSource::AudioFft;
    bool is_auto = true;
    bool allow_tap_to_tune = false;     // 仅 RF 中频/IQ 源为 true
    bool needs_audio_playback = false;  // AudioFft 且音频尚未开启
    SpectrumFallbackReason fallback_reason = SpectrumFallbackReason::None;
    bool uses_direct_if_iq = false;
    bool uses_usb_iq = false;
};

// 窄带场景：LW/MW/SW/CB/AIR 波段，或 AM/SAM/USB/LSB/CW/NFM/RTTY/PSK 解调。
bool isNarrowbandSpectrumScene(protocol::Band band, protocol::Demod demod);

// 主机是否真正支持 @IQ 机内直采（DSP Ring 控制面快照，与 @CAP,sig 的 48 kHz 音频 IQ 是两条通路）。
// - WFM 下固件明确拒绝 @IQ（dsp_ring_iq_requires_non_wfm）；
// - 新固件显式声明 dsp_ring 能力位时以声明为准；
// - 旧固件未声明时按传输/能力特征兼容：XDR TCP + 支持音频 IQ 的 ESP32 视为支持，
//   STM32（USB 串口，cap_iq_supported 同样为 true 但无 @IQ）不视为支持。
bool hostSupportsDirectIfIq(bool connected,
                            bool extended,
                            bool cap_iq_supported,
                            bool cap_dsp_ring_known,
                            bool cap_dsp_ring_iq,
                            bool is_xdr_tcp,
                            protocol::Demod demod);

// 纯函数路由决策：
// 1) Auto 绝不自动选择会劫持音频输出的 UsbIq48k；
// 2) 窄带优先机内直采、否则音频 FFT；FM+WFM 选音频 FFT 并在未播音频时提示；
// 3) 手动锁定跨波段/模式保持不变，仅在物理不支持时回退并返回原因。
SpectrumRoutingDecision resolveSpectrumRoute(const SpectrumRoutingInput& input);

} // namespace tefdeck::engine
