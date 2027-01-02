#import "TEFDeckCoreBridge.h"

#include "tefdeck/audio/net_audio_receiver.h"
#include "tefdeck/dsp/dsp_ring_iq.h"
#include "tefdeck/dsp/spectrum.h"
#include "tefdeck/engine/controller.h"
#include "tefdeck/engine/favorites.h"
#include "tefdeck/engine/server_profiles.h"
#include "tefdeck/engine/spectrum_routing.h"
#include "tefdeck/protocol/protocol.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using json = nlohmann::json;

namespace {

constexpr size_t kAudioFftSize = 1024;
constexpr size_t kAudioFftHopSamples = 2048;
// 0–16 kHz 显示区间：1024 点 FFT @48 kHz 每格 46.875 Hz，前 342 格覆盖 0–15.98 kHz。
constexpr int kAudioFftDisplayBins = 342;

int64_t nowMs()
{
    return static_cast<int64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::string nsToUtf8(NSString* value)
{
    if (value == nil) {
        return {};
    }
    const char* raw = value.UTF8String;
    return raw != nullptr ? std::string(raw) : std::string();
}

NSString* utf8ToNs(const std::string& value)
{
    if (value.empty()) {
        return @"";
    }
    NSString* out = [[NSString alloc] initWithBytes:value.data()
                                             length:value.size()
                                           encoding:NSUTF8StringEncoding];
    return out != nil ? out : @"";
}

json metaToJson(const tefdeck::dsp::DspRingIqMeta& m)
{
    return {
        {"seq", m.seq},
        {"tap", m.tap},
        {"mode", m.mode},
        {"stream", m.stream},
        {"block", m.block},
        {"blocks", m.blocks},
        {"t_ms", m.t_ms},
        {"pairs", m.pairs},
        {"fs_hz", m.fs_hz},
        {"center_hz", m.center_hz},
        {"inverted", m.inverted},
    };
}

struct IosSession {
    tefdeck::engine::RadioController controller;
    tefdeck::dsp::DspRingIqSpectrum iq_spectrum;
    tefdeck::dsp::SpectrumAnalyzer audio_spectrum;
    tefdeck::audio::NetAudioReceiver net_audio;
    tefdeck::engine::FavoritesStore favorites;
    tefdeck::engine::ServerProfileStore servers;
    std::string storage_dir;

    std::mutex store_mutex;
    std::mutex iq_mutex;
    std::mutex audio_fifo_mutex;
    std::vector<float> audio_pending;
    size_t audio_pending_pos = 0;

    // 实时音频频谱（0–16 kHz）状态
    std::mutex audio_fft_mutex;
    std::vector<float> audio_mono_ring;
    size_t audio_mono_write = 0;
    size_t audio_mono_fill = 0;
    size_t audio_fft_since = 0;
    std::vector<float> audio_fft_scratch;
    std::vector<float> audio_wf_trimmed;
    int audio_wf_rows = 0;
    int audio_wf_cols = 0;
    std::atomic<int64_t> last_audio_read_ms {0};
    std::atomic<int> spectrum_selection {0};
    // 主机明确返回 @ERR,unsupported 后持久降级，直到切换连接端点再重新探测。
    std::string direct_if_endpoint_seen;
    bool direct_if_iq_unsupported = false;

    IosSession() : audio_mono_ring(kAudioFftSize, 0.0f), audio_fft_scratch(kAudioFftSize, 0.0f)
    {
        tefdeck::dsp::DspRingIqSpectrumConfig cfg;
        cfg.waterfall_rows = 512;
        cfg.min_db = -110.0f;
        cfg.max_db = 0.0f;
        iq_spectrum.configure(cfg);

        tefdeck::dsp::SpectrumConfig audio_cfg;
        audio_cfg.fft_size = static_cast<int>(kAudioFftSize);
        audio_cfg.sample_rate = 48000.0f;
        audio_cfg.waterfall_rows = 512;
        audio_cfg.min_db = -100.0f;
        audio_cfg.max_db = 0.0f;
        audio_spectrum.configure(audio_cfg);
    }
};

// 低开销单声道混音 + 1024 点 Hann 窗自适应频谱，按 ~23 fps（2048 样本）节流送分析器。
void feedAudioFft(IosSession& session, const float* interleaved_stereo, size_t frames)
{
    if (interleaved_stereo == nullptr || frames == 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(session.audio_fft_mutex);
    for (size_t i = 0; i < frames; ++i) {
        float l = interleaved_stereo[i * 2U];
        float r = interleaved_stereo[i * 2U + 1U];
        if (!std::isfinite(l)) l = 0.0f;
        if (!std::isfinite(r)) r = 0.0f;
        const float mono = 0.5f * (l + r);
        session.audio_mono_ring[session.audio_mono_write] = mono;
        session.audio_mono_write = (session.audio_mono_write + 1U) % kAudioFftSize;
        if (session.audio_mono_fill < kAudioFftSize) {
            ++session.audio_mono_fill;
        }
        ++session.audio_fft_since;
        if (session.audio_fft_since >= kAudioFftHopSamples &&
            session.audio_mono_fill >= kAudioFftSize) {
            for (size_t k = 0; k < kAudioFftSize; ++k) {
                const size_t idx = (session.audio_mono_write + k) % kAudioFftSize;
                session.audio_fft_scratch[k] = session.audio_mono_ring[idx];
            }
            session.audio_spectrum.process(session.audio_fft_scratch.data(), kAudioFftSize);
            session.audio_fft_since = 0;
        }
    }
}

} // namespace

@interface TEFDeckCoreBridge () {
    IosSession _session;
    BOOL _seeded;
}
@end

@implementation TEFDeckCoreBridge

+ (instancetype)shared
{
    static TEFDeckCoreBridge* instance = nil;
    static dispatch_once_t onceToken;
    dispatch_once(&onceToken, ^{
        instance = [[TEFDeckCoreBridge alloc] init];
    });
    return instance;
}

- (instancetype)init
{
    self = [super init];
    if (self == nil) {
        return nil;
    }
    NSArray<NSString*>* dirs =
        NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES);
    NSString* base = [dirs.firstObject stringByAppendingPathComponent:@"TEFDeck"];
    if (base != nil) {
        [[NSFileManager defaultManager] createDirectoryAtPath:base
                                  withIntermediateDirectories:YES
                                                   attributes:nil
                                                        error:nil];
        _session.storage_dir = nsToUtf8(base);
        _session.favorites.load(_session.storage_dir + "/tefdeck-favorites.json");
        _session.servers.load(_session.storage_dir + "/tefdeck-servers.json");
    }
    if (_session.servers.profiles().empty()) {
        tefdeck::engine::ServerProfile profile;
        profile.id = "srv_default_esp32";
        profile.name = "ESP32 · 10.8.8.56";
        profile.host = "10.8.8.56";
        profile.port = 7373;
        profile.password = "tef6686";
        profile.guest_only = false;
        profile.auto_reconnect = true;
        profile.note = "TEF6686 · XDR TCP 7373 · WebSocket /ws/audio";
        profile.audio_mode = "ws_pull";
        profile.audio_stream_url = "ws://10.8.8.56/ws/audio";
        profile.rtp_port = 5004;
        _session.servers.addProfile(profile, nullptr);
        if (!_session.storage_dir.empty()) {
            _session.servers.save(_session.storage_dir + "/tefdeck-servers.json", true);
        }
    } else if (auto* preset = _session.servers.findProfile("srv_default_esp32")) {
        // 平滑升级旧预置：补齐默认密码并移除旧版中文默认名称/备注，避免英文界面残留中文
        bool changed = false;
        if (preset->password.empty()) {
            preset->password = "tef6686";
            changed = true;
        }
        if (preset->name == "ESP32 本地 · 10.8.8.56") {
            preset->name = "ESP32 · 10.8.8.56";
            changed = true;
        }
        if (preset->note == "本地 ESP32 TEF6686（XDR TCP 7373 / HTTP 音频 /audio）" ||
            preset->note == "TEF6686 · XDR TCP 7373 · HTTP /audio") {
            preset->note = "TEF6686 · XDR TCP 7373 · WebSocket /ws/audio";
            changed = true;
        }
        if (preset->audio_mode == "http_pull" || preset->audio_stream_url.empty() ||
            preset->audio_stream_url.find("http://10.8.8.56/audio") == 0) {
            if (preset->audio_mode != "ws_pull" ||
                preset->audio_stream_url != "ws://10.8.8.56/ws/audio") {
                preset->audio_mode = "ws_pull";
                preset->audio_stream_url = "ws://10.8.8.56/ws/audio";
                changed = true;
            }
        }
        // 已保存的其他主机配置由 core 归一化自动迁移；此处统一落盘确保启动即持久化。
        if (!_session.storage_dir.empty()) {
            _session.servers.save(_session.storage_dir + "/tefdeck-servers.json", true);
        }
    }
    return self;
}

#pragma mark - Snapshot

- (void)pumpDspRingBlocks
{
    auto blocks = _session.controller.takeDspRingIqBlocks();
    if (blocks.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(_session.iq_mutex);
    for (const auto& block : blocks) {
        _session.iq_spectrum.processBlock(block, block.arrival_ms);
    }
}

- (NSString *)snapshotJSON
{
    try {
        [self pumpDspRingBlocks];
        // 模拟器/后台无 AVAudioEngine 渲染回调时，由快照轮询节流拉取网络音频帧喂音频 FFT。
        if (nowMs() - _session.last_audio_read_ms.load() > 400) {
            auto frames = _session.net_audio.takeFrames();
            if (!frames.empty()) {
                feedAudioFft(_session, frames.data(), frames.size() / 2U);
            }
        }
        const auto state = _session.controller.snapshot();
        const auto dsp_status = _session.controller.dspRingIqStatus();
        tefdeck::dsp::DspRingIqSpectrumSnapshot dsp_spec;
        {
            std::lock_guard<std::mutex> lock(_session.iq_mutex);
            dsp_spec = _session.iq_spectrum.snapshot();
        }

        // 实时音频频谱快照：裁剪到 0–16 kHz + 自适应噪底 SNR。
        tefdeck::dsp::SpectrumSnapshot audio_spec;
        float audio_noise_floor = -100.0f;
        std::vector<float> audio_snr_bins;
        int audio_cols = 0;
        int audio_rows = 0;
        {
            std::lock_guard<std::mutex> lock(_session.audio_fft_mutex);
            audio_spec = _session.audio_spectrum.snapshot();
            audio_cols = std::min<int>(kAudioFftDisplayBins,
                                       static_cast<int>(audio_spec.bins_db.size()));
            audio_rows = audio_spec.waterfall_rows;
            if (audio_cols > 0) {
                std::vector<float> sorted;
                sorted.reserve(static_cast<size_t>(audio_cols));
                for (int i = 0; i < audio_cols; ++i) {
                    const float v = audio_spec.bins_db[static_cast<size_t>(i)];
                    if (std::isfinite(v)) sorted.push_back(v);
                }
                if (!sorted.empty()) {
                    std::sort(sorted.begin(), sorted.end());
                    audio_noise_floor = sorted[sorted.size() * 15U / 100U];
                }
                audio_snr_bins.resize(static_cast<size_t>(audio_cols));
                for (int i = 0; i < audio_cols; ++i) {
                    const float v = audio_spec.bins_db[static_cast<size_t>(i)];
                    audio_snr_bins[static_cast<size_t>(i)] =
                        std::isfinite(v) ? std::max(0.0f, v - audio_noise_floor) : 0.0f;
                }
            }
            _session.audio_wf_trimmed.clear();
            _session.audio_wf_rows = 0;
            _session.audio_wf_cols = audio_cols;
            if (audio_rows > 0 && audio_cols > 0 &&
                audio_spec.waterfall_db.size() >=
                    static_cast<size_t>(audio_rows) * static_cast<size_t>(audio_spec.waterfall_cols)) {
                _session.audio_wf_trimmed.reserve(static_cast<size_t>(audio_rows) *
                                                  static_cast<size_t>(audio_cols));
                for (int r = 0; r < audio_rows; ++r) {
                    const size_t base = static_cast<size_t>(r) * static_cast<size_t>(audio_spec.waterfall_cols);
                    for (int c = 0; c < audio_cols; ++c) {
                        const float v = audio_spec.waterfall_db[base + static_cast<size_t>(c)];
                        _session.audio_wf_trimmed.push_back(
                            std::isfinite(v) ? std::max(0.0f, v - audio_noise_floor) : 0.0f);
                    }
                }
                _session.audio_wf_rows = audio_rows;
            }
        }

        json root;
        root["connected"] = state.connected;
        root["session_ready"] = state.session_ready;
        root["conn_phase"] = tefdeck::engine::connectionPhaseName(state.conn_phase);
        root["transport_kind"] = tefdeck::engine::transportKindName(state.transport_kind);
        root["auth_role"] = tefdeck::engine::authRoleName(state.auth_role);
        root["endpoint_label"] = state.endpoint_label;
        root["active_profile_id"] = state.active_profile_id;
        root["rtt_ms"] = state.rtt_ms;
        root["reconnect_attempt"] = state.reconnect_attempt;
        root["last_error"] = state.last_error;
        root["last_error_code"] = state.last_error_code;
        root["last_error_detail"] = state.last_error_detail;
        root["protocol_mode"] = tefdeck::protocol::protocolModeName(state.protocol_mode);
        root["has_capabilities"] = state.has_capabilities;
        root["chip_model"] = state.chip_model;
        root["chip_version"] = state.chip_version;
        root["board_id"] = state.board_id;
        root["firmware_version"] = state.firmware_version;
        root["band"] = tefdeck::protocol::bandName(state.band);
        root["demod"] = tefdeck::protocol::demodName(state.demod);
        root["demod_atom"] = tefdeck::protocol::demodAtom(state.demod);
        root["raw_mode"] = tefdeck::protocol::rawModeName(state.raw_mode);
        root["freq_khz"] = state.freq_khz;
        root["freq_hz"] = state.freq_hz;
        root["step_khz"] = state.step_khz;
        root["step_hz"] = state.step_hz;
        root["fine_10hz"] = state.fine_10hz;
        root["volume"] = state.volume;
        root["deemphasis"] = state.deemphasis;
        root["agc"] = state.agc;
        root["bandwidth"] = state.bandwidth;
        root["bandwidth_hz"] = state.bandwidth_hz;
        root["bw_khz"] = state.bw_khz;
        root["squelch"] = state.squelch;
        root["output_mode"] = state.output_mode;
        root["antenna"] = state.antenna;
        root["eq_enabled"] = state.eq_enabled;
        root["ims_enabled"] = state.ims_enabled;
        root["nr_enabled"] = state.nr_enabled;
        root["no_mute_tuning"] = state.no_mute_tuning;
        root["sam_side"] = state.sam_side;
        root["polar_mode"] = state.polar_mode;
        root["ssb_agc_fast"] = state.ssb_agc_fast;
        root["auto_squelch"] = state.auto_squelch_enabled;
        root["dx_scan"] = state.dx_scan_enabled;
        root["scan_hold"] = state.scan_hold;
        root["stereo"] = tefdeck::protocol::stereoName(state.stereo);
        root["has_level"] = state.has_level;
        root["level_dbf"] = state.level_dbf;
        root["has_snr"] = state.has_snr;
        root["snr_db"] = state.snr_db;
        root["wam"] = state.wam;
        root["usn"] = state.usn;

        root["caps"] = {
            {"has_capabilities", state.has_capabilities},
            {"ssb", state.cap_ssb},
            {"cw", state.cap_cw},
            {"sam", state.cap_sam},
            {"nfm", state.cap_nfm},
            {"air", state.cap_air},
            {"oirt", state.cap_oirt},
            {"polar", state.cap_polar},
            {"fmsi", state.cap_fmsi},
            {"decoder", state.cap_decoder},
            {"iq_supported", state.cap_iq_supported},
            {"iq_complex", state.cap_iq_complex_supported},
            {"dsp_ring_iq_known", state.cap_dsp_ring_iq_known},
            {"dsp_ring_iq", state.cap_dsp_ring_iq},
            {"am_filters", state.cap_am_filters},
            {"fm_own_filters", state.cap_fm_own_filters},
            {"sig_bw_options", state.cap_sig_bw_options},
            {"bands", state.cap_bands},
            {"demods", state.cap_demods},
            {"has_net", state.cap_has_net},
            {"net_http_port", state.cap_net_http_port},
            {"net_audio_http", state.cap_net_audio_http},
            {"net_audio_ws", state.cap_net_audio_ws},
            {"net_rtp_push", state.cap_net_rtp_push},
            {"net_rtp_port", state.cap_net_rtp_port},
            {"net_rtp_fmt", state.cap_net_rtp_fmt},
        };

        root["rds"] = {
            {"pi", state.rds.pi},
            {"pty", state.rds.pty},
            {"ecc", state.rds.ecc},
            {"tp", state.rds.tp},
            {"ta", state.rds.ta},
            {"ms", state.rds.ms},
            {"ps_ready", state.rds.ps_ready},
            {"rt_ready", state.rds.rt_ready},
            {"ps", state.rds.ps},
            {"rt", state.rds.rt},
            {"pty_label", state.rds.pty_label},
            {"ecc_entity", state.rds.ecc_entity},
            {"ct_valid", state.rds.ct_valid},
            {"ct_local", state.rds.ct_local},
            {"rtplus_active", state.rds.rtplus_active},
            {"rtplus_title", state.rds.rtplus_title},
            {"rtplus_artist", state.rds.rtplus_artist},
        };

        json scan_points = json::array();
        for (const auto& pt : state.scan_points) {
            scan_points.push_back({{"freq_khz", pt.freq_khz}, {"level", pt.level}});
        }
        root["scan"] = {
            {"active", state.scan_active},
            {"repeat", state.scan_repeat},
            {"max_hold", state.scan_max_hold},
            {"from_khz", state.scan_from_khz},
            {"to_khz", state.scan_to_khz},
            {"step_khz", state.scan_step_khz},
            {"round_points", state.scan_round_points},
            {"total_points", state.scan_total_points},
            {"last_freq_khz", state.scan_last_freq_khz},
            {"last_level", state.scan_last_level},
            {"has_peak", state.has_scan_peak},
            {"peak", {{"freq_khz", state.scan_peak.freq_khz}, {"level", state.scan_peak.level}}},
            {"points", scan_points},
        };

        const auto& st = dsp_status;
        root["dsp"] = {
            {"request_pending", st.request_pending},
            {"stream_active", st.stream_active},
            {"last_request_stream", st.last_request_stream},
            {"requested_pairs", st.requested_pairs},
            {"requested_blocks", st.requested_blocks},
            {"has_meta", st.has_meta},
            {"last_meta", metaToJson(st.last_meta)},
            {"has_last_block", st.has_last_block},
            {"last_block_meta", metaToJson(st.last_block_meta)},
            {"last_block_samples", st.last_block_samples},
            {"last_block_chunks", st.last_block_chunks},
            {"last_block_complete", st.last_block_complete},
            {"has_summary", st.has_summary},
            {"last_summary",
             {
                 {"valid", st.last_summary.valid},
                 {"ok", st.last_summary.ok},
                 {"failed", st.last_summary.failed},
                 {"elapsed_ms", st.last_summary.elapsed_ms},
                 {"avg_block_ms", st.last_summary.avg_block_ms},
                 {"blocks", st.last_summary.blocks},
             }},
            {"stats",
             {
                 {"blocks_completed", st.stats.blocks_completed},
                 {"blocks_short", st.stats.blocks_short},
                 {"chunks_received", st.stats.chunks_received},
                 {"chunks_dropped", st.stats.chunks_dropped},
                 {"orphan_chunks", st.stats.orphan_chunks},
                 {"seq_gaps", st.stats.seq_gaps},
                 {"out_of_order_chunks", st.stats.out_of_order_chunks},
                 {"malformed_lines", st.stats.malformed_lines},
                 {"last_gap_ms", st.stats.last_gap_ms},
                 {"avg_gap_ms", st.stats.avg_gap_ms},
                 {"last_period_ms", st.stats.last_period_ms},
                 {"avg_period_ms", st.stats.avg_period_ms},
                 {"last_arrival_period_ms", st.stats.last_arrival_period_ms},
                 {"avg_arrival_period_ms", st.stats.avg_arrival_period_ms},
                 {"last_t_ms", st.stats.last_t_ms},
             }},
            {"last_error_code", st.last_error_code},
            {"last_error_detail", st.last_error_detail},
        };

        json freqs = json::array();
        json bins = json::array();
        json snr_bins = json::array();
        const auto& spec = dsp_spec.spectrum;
        for (float v : spec.frequencies_hz) {
            freqs.push_back(std::round(v * 10.0f) / 10.0f);
        }
        for (float v : spec.bins_db) {
            bins.push_back(std::round(v * 100.0f) / 100.0f);
        }
        for (float v : spec.snr_bins_db) {
            snr_bins.push_back(std::round(v * 100.0f) / 100.0f);
        }
        json gap_rows = json::array();
        for (uint8_t g : spec.waterfall_gap_flags) {
            gap_rows.push_back(static_cast<int>(g));
        }
        json profile = json::array();
        for (uint8_t v : spec.profile) {
            profile.push_back(static_cast<int>(v));
        }
        root["dsp_spectrum"] = {
            {"has_frame", dsp_spec.has_block},
            {"has_meta", dsp_spec.has_meta},
            {"data_rows", dsp_spec.data_rows},
            {"gap_rows", dsp_spec.gap_rows},
            {"blocks_analyzed", dsp_spec.blocks_analyzed},
            {"blocks_skipped", dsp_spec.blocks_skipped},
            {"sample_ms", dsp_spec.sample_ms},
            {"last_period_ms", dsp_spec.last_period_ms},
            {"avg_period_ms", dsp_spec.avg_period_ms},
            {"last_gap_ms", dsp_spec.last_gap_ms},
            {"avg_gap_ms", dsp_spec.avg_gap_ms},
            {"last_arrival_period_ms", dsp_spec.last_arrival_period_ms},
            {"center_hz", spec.center_hz},
            {"inverted", spec.inverted},
            {"dsp_ring_iq", spec.dsp_ring_iq},
            {"fft_size", spec.fft_size},
            {"fft_detail_size", spec.fft_detail_size},
            {"fft_pairs", spec.fft_pairs},
            {"sample_rate", spec.sample_rate},
            {"min_freq_hz", spec.min_freq_hz},
            {"max_freq_hz", spec.max_freq_hz},
            {"peak_db", spec.peak_db},
            {"peak_freq_hz", spec.peak_freq_hz},
            {"display_peak_db", spec.display_peak_db},
            {"peak_snr_db", spec.peak_snr_db},
            {"profile_points", spec.profile_points},
            {"profile_min_freq_hz", spec.profile_min_freq_hz},
            {"profile_max_freq_hz", spec.profile_max_freq_hz},
            {"auto_min_db", spec.auto_min_db},
            {"auto_max_db", spec.auto_max_db},
            {"noise_floor_db", spec.noise_floor_db},
            {"snr_min_db", spec.snr_min_db},
            {"snr_max_db", spec.snr_max_db},
            {"waterfall_rows", spec.waterfall_rows},
            {"waterfall_cols", spec.waterfall_cols},
            {"frequencies", freqs},
            {"bins", bins},
            {"snr_bins", snr_bins},
            {"profile", profile},
            {"gap_flags", gap_rows},
            {"meta", metaToJson(dsp_spec.meta)},
        };

        // 实时音频频谱（0–16 kHz，复用频谱与瀑布展示层）。
        json a_freqs = json::array();
        json a_bins = json::array();
        json a_snr = json::array();
        json a_gaps = json::array();
        for (int i = 0; i < audio_cols; ++i) {
            const float f = static_cast<size_t>(i) < audio_spec.frequencies_hz.size()
                                ? audio_spec.frequencies_hz[static_cast<size_t>(i)]
                                : static_cast<float>(i) * 48000.0f / static_cast<float>(kAudioFftSize);
            a_freqs.push_back(std::round(f * 10.0f) / 10.0f);
            a_bins.push_back(i < static_cast<int>(audio_spec.bins_db.size())
                                 ? std::round(audio_spec.bins_db[static_cast<size_t>(i)] * 100.0f) / 100.0f
                                 : -100.0f);
            a_snr.push_back(std::round(audio_snr_bins[static_cast<size_t>(i)] * 100.0f) / 100.0f);
        }
        for (int r = 0; r < audio_rows; ++r) {
            a_gaps.push_back(0);
        }
        root["audio_spectrum"] = {
            {"has_frame", audio_spec.frames_analyzed > 0 && audio_cols > 0},
            {"has_meta", false},
            {"data_rows", audio_rows},
            {"gap_rows", 0},
            {"blocks_analyzed", audio_spec.frames_analyzed},
            {"blocks_skipped", 0},
            {"sample_ms", 0.0},
            {"last_period_ms", 0.0},
            {"avg_period_ms", 0.0},
            {"last_gap_ms", 0.0},
            {"avg_gap_ms", 0.0},
            {"last_arrival_period_ms", 0.0},
            {"center_hz", 0.0},
            {"inverted", false},
            {"dsp_ring_iq", false},
            {"fft_size", audio_spec.fft_size > 0 ? audio_spec.fft_size : static_cast<int>(kAudioFftSize)},
            {"sample_rate", audio_spec.sample_rate > 0.0 ? audio_spec.sample_rate : 48000.0},
            {"min_freq_hz", 0.0},
            {"max_freq_hz", 16000.0},
            {"peak_db", audio_spec.peak_db},
            {"peak_freq_hz", audio_spec.peak_freq_hz},
            {"auto_min_db", audio_spec.auto_min_db},
            {"auto_max_db", audio_spec.auto_max_db},
            {"noise_floor_db", audio_noise_floor},
            {"snr_min_db", 1.5},
            {"snr_max_db", 36.0},
            {"waterfall_rows", audio_rows},
            {"waterfall_cols", audio_cols},
            {"frequencies", a_freqs},
            {"bins", a_bins},
            {"snr_bins", a_snr},
            {"gap_flags", a_gaps},
        };

        auto na = _session.net_audio.status();

        // 共享 core 单一真源的频谱自动路由决策。
        {
            if (state.endpoint_label != _session.direct_if_endpoint_seen) {
                _session.direct_if_endpoint_seen = state.endpoint_label;
                _session.direct_if_iq_unsupported = false;
            }
            const std::string err_code_lower = [](std::string s) {
                for (char& c : s) {
                    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                }
                return s;
            }(dsp_status.last_error_code + " " + dsp_status.last_error_detail);
            if (err_code_lower.find("unsupported") != std::string::npos) {
                _session.direct_if_iq_unsupported = true;
            }
            bool direct_cap = tefdeck::engine::hostSupportsDirectIfIq(
                state.connected,
                state.protocol_mode == tefdeck::protocol::ProtocolMode::Extended,
                state.cap_iq_supported,
                state.cap_dsp_ring_iq_known,
                state.cap_dsp_ring_iq,
                state.transport_kind == tefdeck::engine::TransportKind::XdrTcp,
                state.demod);
            if (err_code_lower.find("non_wfm") != std::string::npos ||
                _session.direct_if_iq_unsupported) {
                direct_cap = false;
            }
            tefdeck::engine::SpectrumRoutingInput rin;
            rin.band = state.band;
            rin.demod = state.demod;
            rin.has_direct_if_iq = direct_cap;
            // 与 core::canRequestDspMemoryIq 等价的能力判定（iOS 不链接整套 signal_routing.cpp）。
            bool has_mem_iq = false;
            for (const auto& m : state.cap_iq_modes_list) {
                if (m == "mem" || m == "MEM") {
                    has_mem_iq = true;
                    break;
                }
            }
            rin.has_usb_iq = state.connected && state.session_ready &&
                             state.auth_role != tefdeck::engine::AuthRole::Guest &&
                             state.protocol_mode == tefdeck::protocol::ProtocolMode::Extended &&
                             state.cap_iq_complex_supported && has_mem_iq;
            rin.has_audio_fft = true;
            rin.has_audio_iq = false;
            rin.audio_stream_running = na.running || na.connected;
            rin.selection = static_cast<tefdeck::engine::SpectrumSource>(
                std::clamp<int>(_session.spectrum_selection.load(), 0, 4));
            const auto route = tefdeck::engine::resolveSpectrumRoute(rin);
            root["spectrum_route"] = {
                {"selection", tefdeck::engine::spectrumSourceKey(rin.selection)},
                {"effective_source", tefdeck::engine::spectrumSourceKey(route.effective_source)},
                {"is_auto", route.is_auto},
                {"allow_tap_to_tune", route.allow_tap_to_tune},
                {"needs_audio_playback", route.needs_audio_playback},
                {"fallback_reason", tefdeck::engine::spectrumFallbackReasonKey(route.fallback_reason)},
                {"uses_direct_if_iq", route.uses_direct_if_iq},
                {"uses_usb_iq", route.uses_usb_iq},
                {"has_direct_if_iq", rin.has_direct_if_iq},
                {"has_usb_iq", rin.has_usb_iq},
                {"has_audio_fft", rin.has_audio_fft},
            };
        }
        size_t pending_frames = 0;
        {
            std::lock_guard<std::mutex> lock(_session.audio_fifo_mutex);
            if (_session.audio_pending_pos < _session.audio_pending.size()) {
                pending_frames =
                    (_session.audio_pending.size() - _session.audio_pending_pos) / 2U;
            }
        }
        const size_t display_buffer_frames = std::max(na.buffered_frames, pending_frames);
        const int audio_bitrate_kbps =
            na.connected
                ? static_cast<int>(na.bitrate_kbps > 0
                                       ? na.bitrate_kbps
                                       : (na.sample_rate * na.channels * 16U / 1000U))
                : 0;
        root["net_audio"] = {
            {"mode", tefdeck::audio::netAudioModeName(na.mode)},
            {"running", na.running},
            {"connected", na.connected},
            {"sample_rate", na.sample_rate},
            {"channels", na.channels},
            {"packets_received", na.packets_received},
            {"packets_lost", na.packets_lost},
            {"dropped_packets", na.dropped_packets},
            {"bad_packets", na.bad_packets},
            {"frames_received", na.frames_received},
            {"buffer_overruns", na.buffer_overruns},
            {"buffered_frames", display_buffer_frames},
            {"bitrate_kbps", audio_bitrate_kbps},
            {"codec", na.codec},
            {"taken_over", na.taken_over},
            {"bound_rtp_port", na.bound_rtp_port},
            {"endpoint", na.endpoint},
            {"last_error", na.last_error},
        };

        json bw_opts = json::array();
        for (const auto& opt : tefdeck::protocol::bandwidthOptionsForDemod(state.demod)) {
            bw_opts.push_back({{"value", opt.value}, {"label", opt.label}});
        }
        root["bandwidth_options"] = bw_opts;

        {
            std::lock_guard<std::mutex> lock(_session.store_mutex);
            json favs = json::array();
            for (const auto& fav : _session.favorites.items()) {
                favs.push_back({
                    {"id", fav.id},
                    {"name", fav.name},
                    {"category", fav.category},
                    {"freq_khz", fav.freq_khz},
                    {"demod", tefdeck::protocol::demodAtom(fav.demod)},
                    {"bandwidth", fav.bandwidth},
                });
            }
            root["favorites"] = favs;

            json srvs = json::array();
            for (const auto& srv : _session.servers.profiles()) {
                srvs.push_back({
                    {"id", srv.id},
                    {"name", srv.name},
                    {"host", srv.host},
                    {"port", srv.port},
                    {"password", srv.password},
                    {"guest_only", srv.guest_only},
                    {"auto_reconnect", srv.auto_reconnect},
                    {"note", srv.note},
                    {"audio_mode", srv.audio_mode},
                    {"audio_stream_url", srv.audio_stream_url},
                    {"rtp_port", srv.rtp_port},
                    {"last_rtt_ms", srv.last_rtt_ms},
                    {"last_connected_ms", srv.last_connected_ms},
                });
            }
            root["servers"] = srvs;
        }

        const std::string dumped = root.dump(-1, ' ', false, json::error_handler_t::replace);
        return utf8ToNs(dumped);
    } catch (...) {
        return @"{}";
    }
}

- (NSData *)dspWaterfallData
{
    tefdeck::dsp::SpectrumSnapshot spec;
    {
        std::lock_guard<std::mutex> lock(_session.iq_mutex);
        spec = _session.iq_spectrum.spectrumSnapshot();
    }
    if (!spec.waterfall_snr_db.empty() &&
        spec.waterfall_snr_db.size() == spec.waterfall_db.size()) {
        return [NSData dataWithBytes:spec.waterfall_snr_db.data()
                              length:spec.waterfall_snr_db.size() * sizeof(float)];
    }
    if (spec.waterfall_db.empty()) {
        return [NSData data];
    }
    return [NSData dataWithBytes:spec.waterfall_db.data()
                          length:spec.waterfall_db.size() * sizeof(float)];
}

- (NSData *)dspWaterfallNormData
{
    tefdeck::dsp::SpectrumSnapshot spec;
    {
        std::lock_guard<std::mutex> lock(_session.iq_mutex);
        spec = _session.iq_spectrum.spectrumSnapshot();
    }
    if (spec.waterfall_norm.empty()) {
        return [NSData data];
    }
    return [NSData dataWithBytes:spec.waterfall_norm.data()
                          length:spec.waterfall_norm.size() * sizeof(uint8_t)];
}

- (NSData *)audioWaterfallData
{
    std::lock_guard<std::mutex> lock(_session.audio_fft_mutex);
    if (_session.audio_wf_trimmed.empty()) {
        return [NSData data];
    }
    return [NSData dataWithBytes:_session.audio_wf_trimmed.data()
                          length:_session.audio_wf_trimmed.size() * sizeof(float)];
}

- (void)setSpectrumSourceSelection:(NSString *)selection
{
    tefdeck::engine::SpectrumSource parsed = tefdeck::engine::SpectrumSource::Auto;
    if (!tefdeck::engine::parseSpectrumSource(nsToUtf8(selection), &parsed)) {
        parsed = tefdeck::engine::SpectrumSource::Auto;
    }
    _session.spectrum_selection.store(static_cast<int>(parsed));
}

- (void)clearSpectrumHistory
{
    {
        std::lock_guard<std::mutex> lock(_session.iq_mutex);
        _session.iq_spectrum.clear();
    }
    std::lock_guard<std::mutex> lock(_session.audio_fft_mutex);
    _session.audio_spectrum.clear();
    _session.audio_wf_trimmed.clear();
    _session.audio_wf_rows = 0;
    _session.audio_wf_cols = 0;
    _session.audio_mono_write = 0;
    _session.audio_mono_fill = 0;
    _session.audio_fft_since = 0;
    std::fill(_session.audio_mono_ring.begin(), _session.audio_mono_ring.end(), 0.0f);
}

#pragma mark - Connection

- (BOOL)connectHost:(NSString *)host
               port:(NSInteger)port
           password:(NSString *)password
          guestOnly:(BOOL)guestOnly
      autoReconnect:(BOOL)autoReconnect
          profileId:(NSString *)profileId
        profileName:(NSString *)profileName
{
    tefdeck::engine::TcpConnectOptions opts;
    opts.host = nsToUtf8(host);
    opts.port = static_cast<uint16_t>(std::clamp<int>(port > 0 ? static_cast<int>(port) : 7373, 1, 65535));
    opts.password = nsToUtf8(password);
    opts.guest_only = guestOnly;
    opts.auto_reconnect = autoReconnect;
    opts.profile_id = nsToUtf8(profileId);
    opts.profile_name = nsToUtf8(profileName);
    return _session.controller.connectTcp(opts) ? YES : NO;
}

- (void)reconnectNow
{
    _session.controller.reconnectNow();
}

- (void)cancelReconnect
{
    _session.controller.cancelReconnect();
}

- (void)disconnect
{
    _session.controller.disconnect();
}

- (void)requestStop
{
    _session.controller.requestStop();
}

#pragma mark - Tuning & controls

- (BOOL)tuneHz:(int64_t)hz
{
    if (hz <= 0 || hz > 0xFFFFFFFFLL) {
        return NO;
    }
    return _session.controller.tuneSmartHz(static_cast<uint32_t>(hz)) ? YES : NO;
}

- (BOOL)tuneKhz:(int32_t)khz
{
    if (khz <= 0) {
        return NO;
    }
    return _session.controller.tuneSmartKhz(static_cast<uint32_t>(khz)) ? YES : NO;
}

- (int64_t)parseFrequencyInput:(NSString *)text band:(NSString *)band extended:(BOOL)extended
{
    tefdeck::protocol::Band b = tefdeck::protocol::Band::FM;
    tefdeck::protocol::parseBand(nsToUtf8(band), &b);
    const auto parsed = tefdeck::protocol::parseFrequencyInputHz(nsToUtf8(text), b, extended);
    if (!parsed.has_value()) {
        return 0;
    }
    return static_cast<int64_t>(*parsed);
}

- (BOOL)setBandName:(NSString *)name
{
    tefdeck::protocol::Band band = tefdeck::protocol::Band::FM;
    if (!tefdeck::protocol::parseBand(nsToUtf8(name), &band)) {
        return NO;
    }
    return _session.controller.setBandSmart(band) ? YES : NO;
}

- (BOOL)setDemodName:(NSString *)name
{
    tefdeck::protocol::Demod demod = tefdeck::protocol::Demod::WFM;
    if (!tefdeck::protocol::parseDemod(nsToUtf8(name), &demod)) {
        return NO;
    }
    return _session.controller.setDemodSmart(demod) ? YES : NO;
}

- (BOOL)setBandwidthHz:(NSInteger)hz
{
    if (hz < 0) {
        return NO;
    }
    return _session.controller.setBandwidthSmart(static_cast<int>(hz)) ? YES : NO;
}

- (BOOL)setVolume:(NSInteger)volume
{
    return _session.controller.setVolume(static_cast<int>(std::clamp<NSInteger>(volume, 0, 100))) ? YES : NO;
}

- (BOOL)setDeemphasis:(NSInteger)value
{
    return _session.controller.setDeemphasis(static_cast<int>(std::clamp<NSInteger>(value, 0, 2))) ? YES : NO;
}

- (BOOL)setSquelch:(NSInteger)value
{
    return _session.controller.setSquelch(static_cast<int>(std::clamp<NSInteger>(value, 0, 100))) ? YES : NO;
}

- (BOOL)setAgc:(NSInteger)value
{
    return _session.controller.setAgc(static_cast<int>(std::clamp<NSInteger>(value, 0, 3))) ? YES : NO;
}

- (BOOL)setOutputMode:(NSInteger)mode
{
    return _session.controller.setOutputMode(static_cast<int>(std::clamp<NSInteger>(mode, 0, 2))) ? YES : NO;
}

- (BOOL)setSsbAgcFast:(BOOL)fast
{
    return _session.controller.setSsbAgcSmart(fast) ? YES : NO;
}

- (BOOL)setPolarMode:(NSInteger)mode
{
    return _session.controller.setExtPolar(static_cast<int>(mode)) ? YES : NO;
}

- (BOOL)setSamSide:(NSInteger)side
{
    return _session.controller.setExtSamSide(static_cast<int>(side)) ? YES : NO;
}

- (BOOL)setAutoSquelch:(BOOL)enabled
{
    return _session.controller.setAutoSquelch(enabled) ? YES : NO;
}

- (BOOL)setMuteTuning:(BOOL)noMute
{
    return _session.controller.setExtMuteTune(noMute) ? YES : NO;
}

- (BOOL)setStepHz:(NSInteger)hz
{
    if (hz < 0) {
        return NO;
    }
    return _session.controller.setExtStep(static_cast<uint32_t>(hz)) ? YES : NO;
}

- (BOOL)seekDirection:(NSInteger)direction
{
    if (direction != 1 && direction != 2) {
        return NO;
    }
    return _session.controller.seek(static_cast<int>(direction)) ? YES : NO;
}

- (BOOL)sendRaw:(NSString *)line
{
    return _session.controller.sendRaw(nsToUtf8(line)) ? YES : NO;
}

#pragma mark - Scan

- (BOOL)startScanFrom:(int32_t)fromKhz
                   to:(int32_t)toKhz
                 step:(int32_t)stepKhz
          bandwidthHz:(NSInteger)bwHz
               repeat:(BOOL)repeat
{
    return _session.controller.startScan(static_cast<uint32_t>(std::max(0, fromKhz)),
                                         static_cast<uint32_t>(std::max(0, toKhz)),
                                         static_cast<uint32_t>(std::max(0, stepKhz)),
                                         static_cast<int>(bwHz),
                                         repeat)
               ? YES
               : NO;
}

- (BOOL)stopScan
{
    return _session.controller.stopScan() ? YES : NO;
}

- (void)clearScanData
{
    _session.controller.clearScanData();
}

- (BOOL)tuneToScanFrequency:(int32_t)freqKhz
{
    if (freqKhz <= 0) {
        return NO;
    }
    return _session.controller.tuneToScanFrequency(static_cast<uint32_t>(freqKhz)) ? YES : NO;
}

- (void)setScanMaxHold:(BOOL)enabled
{
    _session.controller.setScanMaxHold(enabled);
}

#pragma mark - DSP Ring IQ

- (BOOL)requestIqRead:(NSInteger)pairs
{
    // DSP Ring IQ 要求非 WFM 且 @SIG,off，先发送幂等的 @SIG,off 再请求。
    (void)_session.controller.enterSigOff();
    if (pairs > 0) {
        return _session.controller.requestExtIqRead(static_cast<int>(std::clamp<NSInteger>(pairs, 1, 128)))
                   ? YES
                   : NO;
    }
    return _session.controller.requestExtIqRead(std::nullopt) ? YES : NO;
}

- (BOOL)requestIqStream:(NSInteger)blocks
{
    (void)_session.controller.enterSigOff();
    if (blocks > 0) {
        return _session.controller.requestExtIqStream(
                   static_cast<int>(std::clamp<NSInteger>(blocks, 1, 64)))
                   ? YES
                   : NO;
    }
    return _session.controller.requestExtIqStream(std::nullopt) ? YES : NO;
}

- (BOOL)requestIqStop
{
    return _session.controller.requestExtIqStop() ? YES : NO;
}

#pragma mark - Network audio

- (BOOL)startNetAudioMode:(NSInteger)mode
                      url:(NSString *)url
                  rtpPort:(NSInteger)rtpPort
                 password:(NSString *)password
{
    tefdeck::audio::NetAudioConfig cfg;
    cfg.mode = static_cast<tefdeck::audio::NetAudioMode>(std::clamp<NSInteger>(mode, 0, 3));
    cfg.http_url = nsToUtf8(url);
    cfg.password = nsToUtf8(password);
    cfg.rtp_port = static_cast<uint16_t>(std::clamp<NSInteger>(rtpPort > 0 ? rtpPort : 5004, 1, 65535));
    {
        std::lock_guard<std::mutex> lock(_session.audio_fifo_mutex);
        _session.audio_pending.clear();
        _session.audio_pending_pos = 0;
    }
    return _session.net_audio.start(cfg) ? YES : NO;
}

- (void)requestStopNetAudio
{
    _session.net_audio.requestStop();
}

- (void)stopNetAudio
{
    _session.net_audio.stop();
    std::lock_guard<std::mutex> lock(_session.audio_fifo_mutex);
    _session.audio_pending.clear();
    _session.audio_pending_pos = 0;
}

- (NSInteger)readNetAudioFrames:(float *)out maxFrames:(NSInteger)maxFrames
{
    if (out == nullptr || maxFrames <= 0) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(_session.audio_fifo_mutex);
    if (_session.audio_pending_pos >= _session.audio_pending.size()) {
        _session.audio_pending = _session.net_audio.takeFrames();
        _session.audio_pending_pos = 0;
    }
    const size_t available_frames =
        (_session.audio_pending.size() - _session.audio_pending_pos) / 2U;
    const size_t frames = std::min<size_t>(available_frames, static_cast<size_t>(maxFrames));
    std::vector<float> copied;
    if (frames > 0) {
        std::memcpy(out, _session.audio_pending.data() + _session.audio_pending_pos,
                    frames * 2U * sizeof(float));
        copied.assign(out, out + frames * 2U);
        _session.audio_pending_pos += frames * 2U;
    }
    _session.last_audio_read_ms.store(nowMs());
    if (!copied.empty()) {
        feedAudioFft(_session, copied.data(), frames);
    }
    return static_cast<NSInteger>(frames);
}

#pragma mark - Favorites & servers

- (BOOL)addFavoriteName:(NSString *)name
                freqKhz:(int32_t)freqKhz
                  demod:(NSString *)demod
              bandwidth:(NSInteger)bandwidth
{
    if (freqKhz <= 0) {
        return NO;
    }
    tefdeck::engine::FavoriteItem item;
    item.name = nsToUtf8(name);
    item.freq_khz = static_cast<uint32_t>(freqKhz);
    item.category = freqKhz >= 64000 ? "broadcast" : "ham";
    tefdeck::protocol::Demod d = tefdeck::protocol::Demod::WFM;
    if (tefdeck::protocol::parseDemod(nsToUtf8(demod), &d)) {
        item.demod = d;
    }
    item.bandwidth = static_cast<int>(std::max<NSInteger>(0, bandwidth));
    std::lock_guard<std::mutex> lock(_session.store_mutex);
    if (!_session.favorites.addItem(item)) {
        return NO;
    }
    if (!_session.storage_dir.empty()) {
        _session.favorites.save(_session.storage_dir + "/tefdeck-favorites.json");
    }
    return YES;
}

- (BOOL)removeFavoriteId:(NSString *)favoriteId
{
    std::lock_guard<std::mutex> lock(_session.store_mutex);
    if (!_session.favorites.removeItem(nsToUtf8(favoriteId))) {
        return NO;
    }
    if (!_session.storage_dir.empty()) {
        _session.favorites.save(_session.storage_dir + "/tefdeck-favorites.json");
    }
    return YES;
}

- (NSString *)saveServerProfileId:(NSString *)profileId
                             name:(NSString *)name
                             host:(NSString *)host
                             port:(NSInteger)port
                         password:(NSString *)password
                        guestOnly:(BOOL)guestOnly
                    autoReconnect:(BOOL)autoReconnect
                             note:(NSString *)note
                        audioMode:(NSString *)audioMode
                          audioUrl:(NSString *)audioUrl
                          rtpPort:(NSInteger)rtpPort
{
    tefdeck::engine::ServerProfile p;
    const std::string pid = nsToUtf8(profileId);
    p.id = pid;
    p.name = nsToUtf8(name);
    p.host = nsToUtf8(host);
    p.port = static_cast<uint16_t>(std::clamp<NSInteger>(port > 0 ? port : 7373, 1, 65535));
    p.password = nsToUtf8(password);
    p.guest_only = guestOnly;
    p.auto_reconnect = autoReconnect;
    p.note = nsToUtf8(note);
    p.audio_mode = nsToUtf8(audioMode);
    p.audio_stream_url = nsToUtf8(audioUrl);
    p.rtp_port = static_cast<uint16_t>(std::clamp<NSInteger>(rtpPort > 0 ? rtpPort : 5004, 1, 65535));

    std::lock_guard<std::mutex> lock(_session.store_mutex);
    if (!pid.empty()) {
        if (const auto* existing = _session.servers.findProfile(pid)) {
            p.last_connected_ms = existing->last_connected_ms;
            p.last_rtt_ms = existing->last_rtt_ms;
        }
    }
    std::string out_id = pid;
    const bool ok = pid.empty() ? _session.servers.addProfile(p, &out_id)
                                : _session.servers.updateProfile(p);
    if (!ok) {
        return @"";
    }
    if (!_session.storage_dir.empty()) {
        _session.servers.save(_session.storage_dir + "/tefdeck-servers.json", true);
    }
    return utf8ToNs(out_id);
}

- (BOOL)removeServerProfileId:(NSString *)profileId
{
    std::lock_guard<std::mutex> lock(_session.store_mutex);
    if (!_session.servers.removeProfile(nsToUtf8(profileId))) {
        return NO;
    }
    if (!_session.storage_dir.empty()) {
        _session.servers.save(_session.storage_dir + "/tefdeck-servers.json", true);
    }
    return YES;
}

- (void)touchServerProfileId:(NSString *)profileId rttMs:(NSInteger)rttMs
{
    std::lock_guard<std::mutex> lock(_session.store_mutex);
    if (_session.servers.touchConnected(nsToUtf8(profileId), static_cast<int>(rttMs))) {
        if (!_session.storage_dir.empty()) {
            _session.servers.save(_session.storage_dir + "/tefdeck-servers.json", true);
        }
    }
}

@end
