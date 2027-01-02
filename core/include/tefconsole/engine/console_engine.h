#pragma once

#include "tefconsole/audio/audio_engine.h"
#include "tefconsole/audio/net_audio_receiver.h"
#include "tefconsole/audio/recorder.h"
#include "tefconsole/decode/decoder.h"
#include "tefconsole/dsp/dsp_ring_iq.h"
#include "tefconsole/dsp/iq_demodulator.h"
#include "tefconsole/dsp/spectrum.h"
#include "tefconsole/engine/controller.h"
#include "tefconsole/engine/decode_log_exporter.h"
#include "tefconsole/engine/radio_map.h"
#include "tefconsole/engine/signal_routing.h"
#include "tefconsole/engine/wefax_scheduler.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tefconsole::engine {

// Top-level GUI-agnostic application core. Both the Dear ImGui desktop app and
// the Android JNI/Compose app drive this class; poll() must be called regularly
// (UI frame or service loop) to drain captured audio into DSP/decoders/recorder.
class ConsoleEngine {
public:
    ConsoleEngine();
    ~ConsoleEngine();

    ConsoleEngine(const ConsoleEngine&) = delete;
    ConsoleEngine& operator=(const ConsoleEngine&) = delete;

    RadioController& radio() { return radio_; }
    const RadioController& radio() const { return radio_; }
    audio::AudioEngine& audio() { return audio_; }
    const audio::AudioEngine& audio() const { return audio_; }
    audio::NetAudioReceiver& netAudio() { return net_audio_; }
    const audio::NetAudioReceiver& netAudio() const { return net_audio_; }
    dsp::SpectrumAnalyzer& spectrum() { return spectrum_; }
    const dsp::SpectrumAnalyzer& spectrum() const { return spectrum_; }
    dsp::DspRingIqSpectrum& dspRingIqSpectrum() { return dsp_ring_iq_spectrum_; }
    const dsp::DspRingIqSpectrum& dspRingIqSpectrum() const { return dsp_ring_iq_spectrum_; }
    dsp::DspRingIqStatus dspRingIqStatus() const { return radio_.dspRingIqStatus(); }
    dsp::IqDemodulator& iqDemodulator() { return iq_demod_; }
    const dsp::IqDemodulator& iqDemodulator() const { return iq_demod_; }
    decode::DecoderEngine& decoders() { return decoders_; }
    const decode::DecoderEngine& decoders() const { return decoders_; }
    audio::WavRecorder& recorder() { return recorder_; }
    const audio::WavRecorder& recorder() const { return recorder_; }
    RadioMapStore& radioMap() { return radio_map_; }
    const RadioMapStore& radioMap() const { return radio_map_; }
    DecodeLogStore& decodeLogs() { return decode_logs_; }
    const DecodeLogStore& decodeLogs() const { return decode_logs_; }
    WefaxScheduler& wefaxScheduler() { return wefax_scheduler_; }
    const WefaxScheduler& wefaxScheduler() const { return wefax_scheduler_; }

    void poll();

    // Unified 3-tier signal morphology selector (Audio / 40 kHz IQ / Disc-IF).
    void setSignalMode(SignalMode mode);
    SignalMode signalMode() const;
    bool isDiscIfPassthrough() const { return signalMode() == SignalMode::DiscIf; }

    bool startAudio(const std::string& input_id = "", const std::string& output_id = "");
    void stopAudio();
    bool startNetAudio(const audio::NetAudioConfig& cfg, const std::string& output_id = "");
    void requestStopNetAudio();
    void stopNetAudio();
    bool isNetAudioRunning() const { return net_audio_.isRunning(); }
    bool startRecording(const std::string& path,
                        audio::RecordingFormat format = audio::RecordingFormat::Wav);
    bool stopRecording();
    bool isRecording() const { return recorder_.isRecording(); }

    float audioLevelDbfs() const { return audio_level_dbfs_.load(); }
    uint64_t audioFramesProcessed() const { return frames_processed_.load(); }

private:
    void syncDecodedTelemetry();

    RadioController radio_;
    std::mutex audio_lifecycle_mutex_;
    audio::AudioEngine audio_;
    audio::NetAudioReceiver net_audio_;
    bool audio_monitor_only_ = false;
    dsp::SpectrumAnalyzer spectrum_;
    dsp::DspRingIqSpectrum dsp_ring_iq_spectrum_;
    dsp::IqDemodulator iq_demod_;
    decode::DecoderEngine decoders_;
    audio::WavRecorder recorder_;
    RadioMapStore radio_map_;
    DecodeLogStore decode_logs_;
    WefaxScheduler wefax_scheduler_;
    std::vector<float> mono_scratch_;
    std::vector<float> iq_audio_scratch_;
    std::atomic<float> audio_level_dbfs_ {-120.0f};
    std::atomic<uint64_t> frames_processed_ {0};
    std::atomic<int> signal_mode_ {static_cast<int>(SignalMode::Audio)};
    protocol::SignalFormat last_routed_sig_format_ = protocol::SignalFormat::Unknown;

    // Watermarks for incremental structured ingestion into map & decode log store.
    size_t seen_ft8_count_ = 0;
    size_t seen_wspr_count_ = 0;
    uint64_t seen_aprs_frames_ = 0;
    size_t seen_navtex_count_ = 0;
};

} // namespace tefconsole::engine
