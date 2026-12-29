#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <vector>

namespace tefconsole::audio {

// Thread-safe capture/monitor split. Captured frames always feed the capture
// queue used by spectrum/decoders/recorder, independently of monitor mute,
// monitor gain, playback drain rate or output device availability.
class AudioPipeline {
public:
    struct Snapshot {
        uint64_t captured_frames = 0;
        uint64_t dropped_frames = 0;
        uint64_t monitor_rendered_frames = 0;
        uint64_t monitor_muted_frames = 0;
        uint64_t monitor_dropped_frames = 0;
        size_t queued_capture_frames = 0;
    };

    AudioPipeline(uint32_t sample_rate = 48000, uint32_t channels = 2,
                  size_t max_queue_seconds = 4);

    void pushCaptured(const float* interleaved, size_t frames);
    std::vector<float> takeCapturedFrames();
    void clear();

    void renderMonitor(float* interleaved_out, size_t frames);
    void setMonitorEnabled(bool enabled);
    void setMonitorVolume(float volume);
    bool monitorEnabled() const;
    float monitorVolume() const;
    Snapshot snapshot() const;

private:
    uint32_t sample_rate_;
    uint32_t channels_;
    size_t max_frames_;
    mutable std::mutex mutex_;
    bool monitor_enabled_ = true;
    float monitor_volume_ = 1.0f;
    uint64_t captured_frames_ = 0;
    uint64_t dropped_frames_ = 0;
    uint64_t monitor_rendered_frames_ = 0;
    uint64_t monitor_muted_frames_ = 0;
    uint64_t monitor_dropped_frames_ = 0;
    std::vector<float> capture_queue_;
    std::vector<float> monitor_queue_;
};

} // namespace tefconsole::audio
