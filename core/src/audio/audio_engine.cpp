#include "tefconsole/audio/audio_engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>

#include "miniaudio.h"

namespace tefconsole::audio {
namespace {

struct DeviceEntry {
    std::string name;
    ma_device_id id;
};

std::vector<DeviceEntry> enumerateCapture(ma_context* ctx)
{
    std::vector<DeviceEntry> out;
    ma_device_info* play = nullptr;
    ma_device_info* cap = nullptr;
    ma_uint32 n_play = 0;
    ma_uint32 n_cap = 0;
    if (ma_context_get_devices(ctx, &play, &n_play, &cap, &n_cap) != MA_SUCCESS) {
        return out;
    }
    for (ma_uint32 i = 0; i < n_cap; ++i) {
        out.push_back({cap[i].name, cap[i].id});
    }
    return out;
}

std::vector<DeviceEntry> enumeratePlayback(ma_context* ctx)
{
    std::vector<DeviceEntry> out;
    ma_device_info* play = nullptr;
    ma_device_info* cap = nullptr;
    ma_uint32 n_play = 0;
    ma_uint32 n_cap = 0;
    if (ma_context_get_devices(ctx, &play, &n_play, &cap, &n_cap) != MA_SUCCESS) {
        return out;
    }
    for (ma_uint32 i = 0; i < n_play; ++i) {
        out.push_back({play[i].name, play[i].id});
    }
    return out;
}

} // namespace

struct AudioEngine::Impl {
    mutable std::mutex mutex;
    ma_context context {};
    ma_device capture_device {};
    ma_device playback_device {};
    bool have_context = false;
    bool have_capture = false;
    bool have_playback = false;
    bool running = false;
    bool monitor_enabled = true;
    bool monitor_available = false;
    float monitor_volume = 1.0f;
    uint32_t sample_rate = kSampleRate;
    uint32_t channels = kChannels;
    uint64_t captured_frames = 0;
    uint64_t dropped_frames = 0;
    std::string input_name;
    std::string output_name;
    std::string last_error;
    std::vector<float> capture_queue;
    std::vector<float> monitor_queue;
    static constexpr size_t kMaxQueuedFrames = kSampleRate * 4;

    static void captureCallback(ma_device* device, void* output, const void* input,
                                ma_uint32 frame_count)
    {
        (void)output;
        auto* impl = static_cast<Impl*>(device->pUserData);
        if (impl == nullptr || input == nullptr) {
            return;
        }
        const auto* in = static_cast<const float*>(input);
        const size_t samples = static_cast<size_t>(frame_count) * kChannels;
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->captured_frames += frame_count;
        impl->capture_queue.insert(impl->capture_queue.end(), in, in + samples);
        size_t max_samples = kMaxQueuedFrames * kChannels;
        if (impl->capture_queue.size() > max_samples) {
            size_t drop = impl->capture_queue.size() - max_samples;
            impl->capture_queue.erase(impl->capture_queue.begin(),
                                      impl->capture_queue.begin() + static_cast<long>(drop));
            impl->dropped_frames += drop / kChannels;
        }
        impl->monitor_queue.insert(impl->monitor_queue.end(), in, in + samples);
        if (impl->monitor_queue.size() > max_samples) {
            size_t drop = impl->monitor_queue.size() - max_samples;
            impl->monitor_queue.erase(impl->monitor_queue.begin(),
                                      impl->monitor_queue.begin() + static_cast<long>(drop));
        }
    }

    static void playbackCallback(ma_device* device, void* output, const void* input,
                                 ma_uint32 frame_count)
    {
        (void)input;
        auto* impl = static_cast<Impl*>(device->pUserData);
        auto* out = static_cast<float*>(output);
        if (impl == nullptr || out == nullptr) {
            return;
        }
        const size_t samples = static_cast<size_t>(frame_count) * kChannels;
        std::lock_guard<std::mutex> lock(impl->mutex);
        const float gain = impl->monitor_enabled ? impl->monitor_volume : 0.0f;
        const size_t available = impl->monitor_queue.size();
        const size_t take = std::min(available, samples);
        for (size_t i = 0; i < take; ++i) {
            out[i] = impl->monitor_queue[i] * gain;
        }
        if (take > 0) {
            impl->monitor_queue.erase(impl->monitor_queue.begin(),
                                      impl->monitor_queue.begin() + static_cast<long>(take));
        }
        if (take < samples) {
            std::fill(out + take, out + samples, 0.0f);
            // Keep playback running from a drained buffer.
        }
    }

    bool ensureContext()
    {
        if (have_context) {
            return true;
        }
        ma_context_config config = ma_context_config_init();
        ma_result result = ma_context_init(nullptr, 0, &config, &context);
        if (result != MA_SUCCESS) {
            last_error = std::string("audio context init failed: ") + ma_result_description(result);
            return false;
        }
        have_context = true;
        return true;
    }

    void teardown()
    {
        if (have_playback) {
            ma_device_uninit(&playback_device);
            have_playback = false;
        }
        if (have_capture) {
            ma_device_uninit(&capture_device);
            have_capture = false;
        }
        if (have_context) {
            ma_context_uninit(&context);
            have_context = false;
        }
        std::lock_guard<std::mutex> lock(mutex);
        running = false;
        monitor_available = false;
        capture_queue.clear();
        monitor_queue.clear();
    }
};

AudioEngine::AudioEngine()
    : impl_(std::make_unique<Impl>())
{
}

AudioEngine::~AudioEngine()
{
    stop();
}

std::vector<AudioDeviceInfo> AudioEngine::listInputDevices()
{
    std::vector<AudioDeviceInfo> result;
    ma_context ctx {};
    ma_context_config config = ma_context_config_init();
    if (ma_context_init(nullptr, 0, &config, &ctx) != MA_SUCCESS) {
        return result;
    }
    for (const auto& entry : enumerateCapture(&ctx)) {
        result.push_back({entry.name, entry.name, false});
    }
    ma_context_uninit(&ctx);
    if (result.empty()) {
        result.push_back({"", "System default input", true});
    }
    return result;
}

std::vector<AudioDeviceInfo> AudioEngine::listOutputDevices()
{
    std::vector<AudioDeviceInfo> result;
    ma_context ctx {};
    ma_context_config config = ma_context_config_init();
    if (ma_context_init(nullptr, 0, &config, &ctx) != MA_SUCCESS) {
        return result;
    }
    for (const auto& entry : enumeratePlayback(&ctx)) {
        result.push_back({entry.name, entry.name, false});
    }
    ma_context_uninit(&ctx);
    if (result.empty()) {
        result.push_back({"", "System default output", true});
    }
    return result;
}

bool AudioEngine::start(const std::string& input_id, const std::string& output_id)
{
    stop();
    if (!impl_->ensureContext()) {
        return false;
    }

    auto inputs = enumerateCapture(&impl_->context);
    ma_device_id input_device {};
    bool have_input_device = false;
    std::string input_name;
    for (const auto& entry : inputs) {
        if (input_id.empty() || entry.name == input_id) {
            input_device = entry.id;
            input_name = entry.name;
            have_input_device = true;
            break;
        }
    }
    if (!input_id.empty() && !have_input_device) {
        impl_->last_error = "input device not found: " + input_id;
        impl_->teardown();
        return false;
    }

    ma_device_config capture_config = ma_device_config_init(ma_device_type_capture);
    capture_config.capture.format = ma_format_f32;
    capture_config.capture.channels = kChannels;
    capture_config.sampleRate = kSampleRate;
    if (have_input_device) {
        capture_config.capture.pDeviceID = &input_device;
    }
    capture_config.dataCallback = &Impl::captureCallback;
    capture_config.pUserData = impl_.get();
    ma_result result = ma_device_init(&impl_->context, &capture_config, &impl_->capture_device);
    if (result != MA_SUCCESS) {
        impl_->last_error = std::string("capture device init failed: ") + ma_result_description(result);
        impl_->teardown();
        return false;
    }
    impl_->have_capture = true;
    result = ma_device_start(&impl_->capture_device);
    if (result != MA_SUCCESS) {
        impl_->last_error = std::string("capture device start failed: ") + ma_result_description(result);
        impl_->teardown();
        return false;
    }

    // Playback monitor is best-effort: capture still works on machines with no output.
    auto outputs = enumeratePlayback(&impl_->context);
    ma_device_id output_device {};
    bool have_output_device = false;
    std::string output_name;
    for (const auto& entry : outputs) {
        if (output_id.empty() || entry.name == output_id) {
            output_device = entry.id;
            output_name = entry.name;
            have_output_device = true;
            break;
        }
    }
    ma_device_config playback_config = ma_device_config_init(ma_device_type_playback);
    playback_config.playback.format = ma_format_f32;
    playback_config.playback.channels = kChannels;
    playback_config.sampleRate = kSampleRate;
    if (have_output_device) {
        playback_config.playback.pDeviceID = &output_device;
    }
    playback_config.dataCallback = &Impl::playbackCallback;
    playback_config.pUserData = impl_.get();
    if (ma_device_init(&impl_->context, &playback_config, &impl_->playback_device) == MA_SUCCESS) {
        if (ma_device_start(&impl_->playback_device) == MA_SUCCESS) {
            impl_->have_playback = true;
        } else {
            ma_device_uninit(&impl_->playback_device);
        }
    }

    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->running = true;
        impl_->monitor_available = impl_->have_playback;
        impl_->input_name = input_name;
        impl_->output_name = output_name;
        impl_->last_error.clear();
    }
    return true;
}

void AudioEngine::stop()
{
    impl_->teardown();
}

bool AudioEngine::isRunning() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->running;
}

void AudioEngine::setMonitorEnabled(bool enabled)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->monitor_enabled = enabled;
}

void AudioEngine::setMonitorVolume(float volume)
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->monitor_volume = std::clamp(volume, 0.0f, 2.0f);
}

void AudioEngine::setMonitorOutput(const std::string& output_id)
{
    if (output_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->output_name = output_id;
}

std::vector<float> AudioEngine::takeCapturedFrames()
{
    std::vector<float> out;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    out.swap(impl_->capture_queue);
    return out;
}

void AudioEngine::clearCapturedFrames()
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->capture_queue.clear();
    impl_->monitor_queue.clear();
}

AudioEngineSnapshot AudioEngine::snapshot() const
{
    AudioEngineSnapshot snap;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    snap.running = impl_->running;
    snap.monitor_enabled = impl_->monitor_enabled;
    snap.monitor_available = impl_->monitor_available;
    snap.monitor_volume = impl_->monitor_volume;
    snap.sample_rate = impl_->sample_rate;
    snap.channels = impl_->channels;
    snap.captured_frames = impl_->captured_frames;
    snap.dropped_frames = impl_->dropped_frames;
    snap.input_name = impl_->input_name;
    snap.output_name = impl_->output_name;
    return snap;
}

std::string AudioEngine::lastError() const
{
    std::lock_guard<std::mutex> lock(impl_->mutex);
    return impl_->last_error;
}

} // namespace tefconsole::audio
