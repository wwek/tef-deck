#include "tefconsole/audio/audio_pipeline.h"

#include <algorithm>

namespace tefconsole::audio {

AudioPipeline::AudioPipeline(uint32_t sample_rate, uint32_t channels,
                             size_t max_queue_seconds)
    : sample_rate_(sample_rate == 0 ? 48000 : sample_rate),
      channels_(channels == 0 ? 2 : channels),
      max_frames_(static_cast<size_t>(sample_rate_)) {
    if (max_queue_seconds > 0) {
        max_frames_ = static_cast<size_t>(sample_rate_) * max_queue_seconds;
    }
}

void AudioPipeline::pushCaptured(const float* interleaved, size_t frames)
{
    if (interleaved == nullptr || frames == 0) {
        return;
    }
    const size_t samples = frames * static_cast<size_t>(channels_);
    std::lock_guard<std::mutex> lock(mutex_);
    captured_frames_ += frames;
    capture_queue_.insert(capture_queue_.end(), interleaved, interleaved + samples);
    const size_t max_samples = max_frames_ * static_cast<size_t>(channels_);
    if (capture_queue_.size() > max_samples) {
        const size_t drop_samples = capture_queue_.size() - max_samples;
        capture_queue_.erase(capture_queue_.begin(),
                             capture_queue_.begin() + static_cast<long>(drop_samples));
        dropped_frames_ += drop_samples / static_cast<size_t>(channels_);
    }

    if (monitor_bypass_capture_) {
        return;
    }
    if (!monitor_enabled_) {
        monitor_muted_frames_ += frames;
        return;
    }
    monitor_queue_.insert(monitor_queue_.end(), interleaved, interleaved + samples);
    if (monitor_queue_.size() > max_samples) {
        const size_t drop_samples = monitor_queue_.size() - max_samples;
        monitor_queue_.erase(monitor_queue_.begin(),
                             monitor_queue_.begin() + static_cast<long>(drop_samples));
        monitor_dropped_frames_ += drop_samples / static_cast<size_t>(channels_);
    }
}

void AudioPipeline::pushMonitor(const float* interleaved, size_t frames)
{
    if (interleaved == nullptr || frames == 0) {
        return;
    }
    const size_t samples = frames * static_cast<size_t>(channels_);
    const size_t max_samples = max_frames_ * static_cast<size_t>(channels_);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!monitor_enabled_) {
        monitor_muted_frames_ += frames;
        return;
    }
    monitor_queue_.insert(monitor_queue_.end(), interleaved, interleaved + samples);
    if (monitor_queue_.size() > max_samples) {
        const size_t drop_samples = monitor_queue_.size() - max_samples;
        monitor_queue_.erase(monitor_queue_.begin(),
                             monitor_queue_.begin() + static_cast<long>(drop_samples));
        monitor_dropped_frames_ += drop_samples / static_cast<size_t>(channels_);
    }
}

void AudioPipeline::setMonitorBypassCapture(bool bypass)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (monitor_bypass_capture_ != bypass) {
        monitor_bypass_capture_ = bypass;
        monitor_queue_.clear();
    }
}

bool AudioPipeline::monitorBypassCapture() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return monitor_bypass_capture_;
}

std::vector<float> AudioPipeline::takeCapturedFrames()
{
    std::vector<float> out;
    std::lock_guard<std::mutex> lock(mutex_);
    out.swap(capture_queue_);
    return out;
}

void AudioPipeline::clear()
{
    std::lock_guard<std::mutex> lock(mutex_);
    capture_queue_.clear();
    monitor_queue_.clear();
}

void AudioPipeline::renderMonitor(float* interleaved_out, size_t frames)
{
    if (interleaved_out == nullptr || frames == 0) {
        return;
    }
    const size_t samples = frames * static_cast<size_t>(channels_);
    std::fill(interleaved_out, interleaved_out + samples, 0.0f);
    std::lock_guard<std::mutex> lock(mutex_);
    if (!monitor_enabled_) {
        return;
    }
    const size_t take = std::min(monitor_queue_.size(), samples);
    const float gain = monitor_volume_;
    for (size_t i = 0; i < take; ++i) {
        interleaved_out[i] = monitor_queue_[i] * gain;
    }
    if (take > 0) {
        monitor_queue_.erase(monitor_queue_.begin(),
                             monitor_queue_.begin() + static_cast<long>(take));
        monitor_rendered_frames_ += take / static_cast<size_t>(channels_);
    }
}

void AudioPipeline::setMonitorEnabled(bool enabled)
{
    std::lock_guard<std::mutex> lock(mutex_);
    monitor_enabled_ = enabled;
}

void AudioPipeline::setMonitorVolume(float volume)
{
    std::lock_guard<std::mutex> lock(mutex_);
    monitor_volume_ = std::clamp(volume, 0.0f, 2.0f);
}

bool AudioPipeline::monitorEnabled() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return monitor_enabled_;
}

float AudioPipeline::monitorVolume() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return monitor_volume_;
}

AudioPipeline::Snapshot AudioPipeline::snapshot() const
{
    Snapshot snap;
    std::lock_guard<std::mutex> lock(mutex_);
    snap.captured_frames = captured_frames_;
    snap.dropped_frames = dropped_frames_;
    snap.monitor_rendered_frames = monitor_rendered_frames_;
    snap.monitor_muted_frames = monitor_muted_frames_;
    snap.monitor_dropped_frames = monitor_dropped_frames_;
    snap.queued_capture_frames = capture_queue_.size() / static_cast<size_t>(channels_);
    return snap;
}

} // namespace tefconsole::audio
