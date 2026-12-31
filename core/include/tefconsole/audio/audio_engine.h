#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tefconsole::audio {

struct AudioDeviceInfo {
    std::string id;
    std::string name;
    bool is_default = false;
};

struct AudioEngineSnapshot {
    bool running = false;
    bool monitor_enabled = true;
    bool monitor_available = false;
    float monitor_volume = 1.0f;
    uint32_t sample_rate = 48000;
    uint32_t channels = 2;
    uint64_t captured_frames = 0;
    uint64_t dropped_frames = 0;
    uint64_t monitor_rendered_frames = 0;
    uint64_t monitor_muted_frames = 0;
    uint64_t monitor_dropped_frames = 0;
    std::string input_name;
    std::string output_name;
};

// Cross-platform audio capture + host monitor playback (miniaudio backend).
// Capture frames are queued as interleaved float32 stereo at 48 kHz and drained
// by the UI or a core processing thread through takeCapturedFrames().
class AudioEngine {
public:
    AudioEngine();
    ~AudioEngine();

    AudioEngine(const AudioEngine&) = delete;
    AudioEngine& operator=(const AudioEngine&) = delete;

    // Enumerate capture and playback devices using a single audio context init.
    // Thread-safe and stateless so UI callers can invoke it on a background worker.
    static void listDevices(std::vector<AudioDeviceInfo>* inputs,
                            std::vector<AudioDeviceInfo>* outputs);
    std::vector<AudioDeviceInfo> listInputDevices();
    std::vector<AudioDeviceInfo> listOutputDevices();

    bool start(const std::string& input_id = "", const std::string& output_id = "");
    // Start playback-only monitor output (used when audio arrives over network instead of local soundcard).
    bool startMonitorOnly(const std::string& output_id = "");
    void stop();
    bool isRunning() const;

    void setMonitorEnabled(bool enabled);
    void setMonitorVolume(float volume);
    void setMonitorOutput(const std::string& output_id);
    void setMonitorBypassCapture(bool bypass);
    void pushMonitorFrames(const float* interleaved, size_t frames);
    void pushExternalCapturedFrames(const float* interleaved, size_t frames);

    // Swap out queued interleaved stereo float frames (L,R,L,R...).
    std::vector<float> takeCapturedFrames();
    void clearCapturedFrames();

    AudioEngineSnapshot snapshot() const;
    std::string lastError() const;

    static constexpr uint32_t kSampleRate = 48000;
    static constexpr uint32_t kChannels = 2;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace tefconsole::audio
