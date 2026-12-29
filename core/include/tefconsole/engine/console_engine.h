#pragma once

#include "tefconsole/audio/audio_engine.h"
#include "tefconsole/audio/recorder.h"
#include "tefconsole/decode/decoder.h"
#include "tefconsole/dsp/spectrum.h"
#include "tefconsole/engine/controller.h"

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
    dsp::SpectrumAnalyzer& spectrum() { return spectrum_; }
    const dsp::SpectrumAnalyzer& spectrum() const { return spectrum_; }
    decode::DecoderEngine& decoders() { return decoders_; }
    const decode::DecoderEngine& decoders() const { return decoders_; }
    audio::WavRecorder& recorder() { return recorder_; }
    const audio::WavRecorder& recorder() const { return recorder_; }

    void poll();

    bool startAudio(const std::string& input_id = "", const std::string& output_id = "");
    void stopAudio();
    bool startRecording(const std::string& path);
    bool stopRecording();
    bool isRecording() const { return recorder_.isRecording(); }

    float audioLevelDbfs() const { return audio_level_dbfs_.load(); }
    uint64_t audioFramesProcessed() const { return frames_processed_.load(); }

private:
    RadioController radio_;
    audio::AudioEngine audio_;
    dsp::SpectrumAnalyzer spectrum_;
    decode::DecoderEngine decoders_;
    audio::WavRecorder recorder_;
    std::vector<float> mono_scratch_;
    std::atomic<float> audio_level_dbfs_ {-120.0f};
    std::atomic<uint64_t> frames_processed_ {0};
};

} // namespace tefconsole::engine
