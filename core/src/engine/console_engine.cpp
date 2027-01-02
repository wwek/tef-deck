#include "tefconsole/engine/console_engine.h"

#include <atomic>
#include <chrono>

namespace tefconsole::engine {
namespace {

uint64_t nowUtcMs()
{
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count());
}

} // namespace

ConsoleEngine::ConsoleEngine()
    : spectrum_(dsp::SpectrumConfig {})
{
}

ConsoleEngine::~ConsoleEngine()
{
    stopRecording();
    stopNetAudio();
    stopAudio();
    radio_.disconnect();
}

void ConsoleEngine::syncDecodedTelemetry()
{
    const uint64_t now_ms = nowUtcMs();
    const RadioState rs = radio_.snapshot();
    const uint64_t freq_hz = rs.freq_hz > 0 ? rs.freq_hz : static_cast<uint64_t>(rs.freq_khz) * 1000ULL;

    // 1. FT8 structured messages -> map & decode logs.
    const auto& ft8_msgs = decoders_.ft8().messages();
    if (ft8_msgs.size() < seen_ft8_count_) {
        seen_ft8_count_ = 0;
    }
    while (seen_ft8_count_ < ft8_msgs.size()) {
        const auto& m = ft8_msgs[seen_ft8_count_++];
        radio_map_.ingestFt8(m, freq_hz, now_ms);
        decode_logs_.addEntry("FT8", freq_hz, m.text, m.from, m.grid, 0, now_ms);
    }

    // 2. WSPR structured results -> map & decode logs.
    const auto& wspr_res = decoders_.wspr().results();
    if (wspr_res.size() < seen_wspr_count_) {
        seen_wspr_count_ = 0;
    }
    while (seen_wspr_count_ < wspr_res.size()) {
        const auto& r = wspr_res[seen_wspr_count_++];
        radio_map_.ingestWspr(r, freq_hz, now_ms);
        const std::string line =
            r.callsign + " " + r.locator + " " + std::to_string(r.power_dbm) + " dBm";
        decode_logs_.addEntry("WSPR", freq_hz, line, r.callsign, r.locator, 0, now_ms);
    }

    // 3. APRS decoded packets -> map (stations/tracks/weather/messages) & decode logs.
    const uint64_t aprs_ok = decoders_.aprs().framesOk();
    if (aprs_ok < seen_aprs_frames_) {
        seen_aprs_frames_ = 0;
    }
    if (aprs_ok > seen_aprs_frames_) {
        seen_aprs_frames_ = aprs_ok;
        const auto& pkt = decoders_.aprs().lastPacket();
        radio_map_.ingestAprs(pkt, freq_hz, now_ms);
        std::string grid;
        if (pkt.has_position) {
            grid = latLonToMaidenhead(pkt.position.lat, pkt.position.lon, 6);
        } else if (pkt.has_object) {
            grid = latLonToMaidenhead(pkt.object.position.lat, pkt.object.position.lon, 6);
        }
        decode_logs_.addEntry("APRS", freq_hz, pkt.src + ">" + pkt.dest + ":" + pkt.info,
                              pkt.src, grid, 0, now_ms);
    }

    // 4. NAVTEX structured messages -> decode logs with B2 urgent alert checks.
    const auto& nav_msgs = decoders_.navtex().messages();
    if (nav_msgs.size() < seen_navtex_count_) {
        seen_navtex_count_ = 0;
    }
    while (seen_navtex_count_ < nav_msgs.size()) {
        const auto& m = nav_msgs[seen_navtex_count_++];
        const std::string summary =
            "ZCZC " + m.station + std::string(1, m.type) + m.serial + " " + m.body;
        decode_logs_.addEntry("NAVTEX", freq_hz, summary, m.station, "", m.type, now_ms);
    }

    // 5. Generic text decoders (CW / RTTY / PSK31 / SSTV / WEFAX / DRM) line intake.
    const decode::DecoderMode mode = decoders_.activeMode();
    if (mode != decode::DecoderMode::Off && mode != decode::DecoderMode::FT8 &&
        mode != decode::DecoderMode::WSPR && mode != decode::DecoderMode::APRS &&
        mode != decode::DecoderMode::NAVTEX) {
        const std::vector<std::string> lines = decoders_.takeLines();
        for (const auto& line : lines) {
            if (!line.empty()) {
                decode_logs_.addEntry(decode::decoderModeName(mode), freq_hz, line, "", "", 0,
                                      now_ms);
            }
        }
    }

    // 6. Non-blocking periodic auto-save poll.
    (void)decode_logs_.pollAutoSave(now_ms / 1000ULL);
}

void ConsoleEngine::setSignalMode(SignalMode mode)
{
    signal_mode_.store(static_cast<int>(mode));
    const bool iq_on = (mode == SignalMode::Iq40k);
    iq_demod_.setEnabled(iq_on);
    audio_.setMonitorBypassCapture(iq_on);
}

SignalMode ConsoleEngine::signalMode() const
{
    const SignalMode stored = static_cast<SignalMode>(signal_mode_.load());
    // Keep backward compatibility if a caller toggled iq_demod_ directly.
    if (iq_demod_.enabled()) {
        return SignalMode::Iq40k;
    }
    return stored == SignalMode::Iq40k ? SignalMode::Audio : stored;
}

void ConsoleEngine::poll()
{
    // Drain completed DSP Ring IQ blocks from the XDR reader into the independent
    // 128-point complex spectrum/waterfall pipeline.
    {
        std::vector<dsp::DspRingIqBlock> iq_blocks = radio_.takeDspRingIqBlocks();
        const uint64_t now_ms = nowUtcMs();
        for (const auto& block : iq_blocks) {
            dsp_ring_iq_spectrum_.processBlock(
                block, block.arrival_ms > 0 ? block.arrival_ms : now_ms);
        }
    }

    // Auto-route SignalMode when firmware explicitly reports a new baseband fmt
    // (fmt=real_if / real_disc -> DiscIf, fmt=complex_iq -> Iq40k, fmt=real_af -> Audio).
    const RadioState rs = radio_.snapshot();
    if (rs.sig_format != last_routed_sig_format_) {
        last_routed_sig_format_ = rs.sig_format;
        if (auto rec = recommendedSignalModeForFormat(rs.sig_format)) {
            setSignalMode(*rec);
        }
    }

    const dsp::IqDemodConfig iq_cfg = iq_demod_.config();
    const SignalMode mode = signalMode();
    const bool use_iq = (mode == SignalMode::Iq40k) && iq_cfg.enabled;
    audio_.setMonitorBypassCapture(use_iq);

    if (net_audio_.isRunning()) {
        std::vector<float> net_frames = net_audio_.takeFrames();
        if (net_frames.size() >= 2) {
            audio_.pushExternalCapturedFrames(net_frames.data(), net_frames.size() / 2U);
        }
    }

    std::vector<float> frames = audio_.takeCapturedFrames();
    if (frames.size() >= 2) {
        const size_t frame_count = frames.size() / 2;
        const uint32_t sample_rate = audio_.snapshot().sample_rate;
        spectrum_.setSampleRate(static_cast<float>(sample_rate));

        const float* downstream_stereo = frames.data();
        if (use_iq) {
            spectrum_.processComplexIq(frames.data(), frame_count, iq_cfg.swap_iq, iq_cfg.dc_remove);
            iq_demod_.setSampleRate(static_cast<double>(sample_rate));
            iq_audio_scratch_.resize(frame_count * 2U);
            iq_demod_.processStereoIqToStereo(frames.data(), iq_audio_scratch_.data(), frame_count);
            audio_.pushMonitorFrames(iq_audio_scratch_.data(), frame_count);
            downstream_stereo = iq_audio_scratch_.data();
            // Mirror demodulated audio into the oscilloscope ring buffer (zero extra thread).
            mono_scratch_.resize(frame_count);
            for (size_t i = 0; i < frame_count; ++i) {
                mono_scratch_[i] = iq_audio_scratch_[i * 2U];
            }
            spectrum_.pushOscilloscopeAudio(mono_scratch_.data(), frame_count);
            audio_level_dbfs_.store(
                dsp::SpectrumAnalyzer::rmsDbfs(downstream_stereo, frame_count));
        } else if (mode == SignalMode::DiscIf) {
            // Unfiltered discriminator / 12 kHz IF passthrough: observe full 0..Fs/2
            // wideband spectrum (L channel preserves raw IF if single-ended, or L+R sum
            // if stereo) and pass unmodified raw stereo frames to recorder (e.g. Dream WAV)
            // and wideband stereo decoders (DRM30).
            audio_level_dbfs_.store(dsp::SpectrumAnalyzer::rmsDbfs(frames.data(), frame_count));
            mono_scratch_.resize(frame_count);
            for (size_t i = 0; i < frame_count; ++i) {
                mono_scratch_[i] = 0.5f * (frames[i * 2] + frames[i * 2 + 1]);
            }
            spectrum_.process(mono_scratch_.data(), mono_scratch_.size());
            downstream_stereo = frames.data();
        } else {
            audio_level_dbfs_.store(dsp::SpectrumAnalyzer::rmsDbfs(frames.data(), frame_count));
            mono_scratch_.resize(frame_count);
            for (size_t i = 0; i < frame_count; ++i) {
                mono_scratch_[i] = 0.5f * (frames[i * 2] + frames[i * 2 + 1]);
            }
            spectrum_.process(mono_scratch_.data(), mono_scratch_.size());
        }

        decoders_.processStereo(downstream_stereo, frame_count, sample_rate);

        if (recorder_.isRecording()) {
            if (!recorder_.writeFrames(downstream_stereo, frame_count)) {
                // Stop cleanly so WAV header / MP3 tail is finalized on write error.
                (void)recorder_.stop();
            }
        }
        frames_processed_.fetch_add(frame_count);
    }

    syncDecodedTelemetry();
}

bool ConsoleEngine::startAudio(const std::string& input_id, const std::string& output_id)
{
    std::lock_guard<std::mutex> lock(audio_lifecycle_mutex_);
    net_audio_.stop();
    audio_monitor_only_ = false;
    return audio_.start(input_id, output_id);
}

void ConsoleEngine::stopAudio()
{
    std::lock_guard<std::mutex> lock(audio_lifecycle_mutex_);
    audio_monitor_only_ = false;
    audio_.stop();
    audio_level_dbfs_.store(-120.0f);
}

bool ConsoleEngine::startNetAudio(const audio::NetAudioConfig& cfg, const std::string& output_id)
{
    std::lock_guard<std::mutex> lock(audio_lifecycle_mutex_);
    net_audio_.stop();
    if (cfg.mode == audio::NetAudioMode::None) {
        if (audio_monitor_only_) {
            audio_monitor_only_ = false;
            audio_.stop();
            audio_level_dbfs_.store(-120.0f);
        }
        return true;
    }
    if (!net_audio_.start(cfg)) {
        return false;
    }
    if (!audio_.isRunning() || !audio_monitor_only_) {
        audio_.stop();
        audio_monitor_only_ = audio_.startMonitorOnly(output_id);
    }
    return true;
}

void ConsoleEngine::requestStopNetAudio()
{
    net_audio_.requestStop();
}

void ConsoleEngine::stopNetAudio()
{
    std::lock_guard<std::mutex> lock(audio_lifecycle_mutex_);
    net_audio_.stop();
    if (audio_monitor_only_) {
        audio_monitor_only_ = false;
        audio_.stop();
        audio_level_dbfs_.store(-120.0f);
    }
}

bool ConsoleEngine::startRecording(const std::string& path, audio::RecordingFormat format)
{
    return recorder_.start(path, audio::AudioEngine::kSampleRate, audio::AudioEngine::kChannels,
                           format);
}

bool ConsoleEngine::stopRecording()
{
    return recorder_.stop();
}

} // namespace tefconsole::engine
