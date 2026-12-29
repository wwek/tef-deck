#include "tefconsole/engine/console_engine.h"

#include <atomic>

namespace tefconsole::engine {

ConsoleEngine::ConsoleEngine()
    : spectrum_(dsp::SpectrumConfig {})
{
}

ConsoleEngine::~ConsoleEngine()
{
    stopRecording();
    stopAudio();
    radio_.disconnect();
}

void ConsoleEngine::poll()
{
    std::vector<float> frames = audio_.takeCapturedFrames();
    if (frames.size() < 2) {
        return;
    }
    const size_t frame_count = frames.size() / 2;
    const uint32_t sample_rate = audio_.snapshot().sample_rate;
    audio_level_dbfs_.store(dsp::SpectrumAnalyzer::rmsDbfs(frames.data(), frame_count));

    mono_scratch_.resize(frame_count);
    for (size_t i = 0; i < frame_count; ++i) {
        mono_scratch_[i] = 0.5f * (frames[i * 2] + frames[i * 2 + 1]);
    }
    spectrum_.setSampleRate(static_cast<float>(sample_rate));
    spectrum_.process(mono_scratch_.data(), mono_scratch_.size());
    decoders_.process(mono_scratch_.data(), mono_scratch_.size(), sample_rate);

    if (recorder_.isRecording()) {
        if (!recorder_.writeFrames(frames.data(), frame_count)) {
            // Stop cleanly so the WAV header is finalized on write error.
            (void)recorder_.stop();
        }
    }
    frames_processed_.fetch_add(frame_count);
}

bool ConsoleEngine::startAudio(const std::string& input_id, const std::string& output_id)
{
    return audio_.start(input_id, output_id);
}

void ConsoleEngine::stopAudio()
{
    audio_.stop();
    audio_level_dbfs_.store(-120.0f);
}

bool ConsoleEngine::startRecording(const std::string& path)
{
    return recorder_.start(path, audio::AudioEngine::kSampleRate, audio::AudioEngine::kChannels);
}

bool ConsoleEngine::stopRecording()
{
    return recorder_.stop();
}

} // namespace tefconsole::engine
