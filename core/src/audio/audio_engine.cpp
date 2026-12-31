#include "tefconsole/audio/audio_engine.h"

#include "tefconsole/audio/audio_pipeline.h"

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
    bool monitor_available = false;
    uint32_t sample_rate = kSampleRate;
    uint32_t channels = kChannels;
    std::string input_name;
    std::string output_name;
    std::string last_error;
    AudioPipeline pipeline {kSampleRate, kChannels, 4};

    static void captureCallback(ma_device* device, void* output, const void* input,
                                ma_uint32 frame_count)
    {
        (void)output;
        auto* impl = static_cast<Impl*>(device->pUserData);
        if (impl == nullptr || input == nullptr) {
            return;
        }
        impl->pipeline.pushCaptured(static_cast<const float*>(input), frame_count);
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
        impl->pipeline.renderMonitor(out, frame_count);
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
        pipeline.clear();
        std::lock_guard<std::mutex> lock(mutex);
        running = false;
        monitor_available = false;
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

void AudioEngine::listDevices(std::vector<AudioDeviceInfo>* inputs,
                              std::vector<AudioDeviceInfo>* outputs)
{
    if (inputs != nullptr) {
        inputs->clear();
    }
    if (outputs != nullptr) {
        outputs->clear();
    }
    ma_context ctx {};
    ma_context_config config = ma_context_config_init();
    if (ma_context_init(nullptr, 0, &config, &ctx) == MA_SUCCESS) {
        ma_device_info* play = nullptr;
        ma_device_info* cap = nullptr;
        ma_uint32 n_play = 0;
        ma_uint32 n_cap = 0;
        if (ma_context_get_devices(&ctx, &play, &n_play, &cap, &n_cap) == MA_SUCCESS) {
            if (inputs != nullptr) {
                inputs->reserve(n_cap);
                for (ma_uint32 i = 0; i < n_cap; ++i) {
                    inputs->push_back({cap[i].name, cap[i].name, false});
                }
            }
            if (outputs != nullptr) {
                outputs->reserve(n_play);
                for (ma_uint32 i = 0; i < n_play; ++i) {
                    outputs->push_back({play[i].name, play[i].name, false});
                }
            }
        }
        ma_context_uninit(&ctx);
    }
    if (inputs != nullptr && inputs->empty()) {
        inputs->push_back({"", "System default input", true});
    }
    if (outputs != nullptr && outputs->empty()) {
        outputs->push_back({"", "System default output", true});
    }
}

std::vector<AudioDeviceInfo> AudioEngine::listInputDevices()
{
    std::vector<AudioDeviceInfo> result;
    listDevices(&result, nullptr);
    return result;
}

std::vector<AudioDeviceInfo> AudioEngine::listOutputDevices()
{
    std::vector<AudioDeviceInfo> result;
    listDevices(nullptr, &result);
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

bool AudioEngine::startMonitorOnly(const std::string& output_id)
{
    stop();
    if (!impl_->ensureContext()) {
        return false;
    }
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
        impl_->input_name = "Network Audio";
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
    impl_->pipeline.setMonitorEnabled(enabled);
}

void AudioEngine::setMonitorVolume(float volume)
{
    impl_->pipeline.setMonitorVolume(volume);
}

void AudioEngine::setMonitorOutput(const std::string& output_id)
{
    if (output_id.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->output_name = output_id;
}

void AudioEngine::setMonitorBypassCapture(bool bypass)
{
    impl_->pipeline.setMonitorBypassCapture(bypass);
}

void AudioEngine::pushMonitorFrames(const float* interleaved, size_t frames)
{
    impl_->pipeline.pushMonitor(interleaved, frames);
}

void AudioEngine::pushExternalCapturedFrames(const float* interleaved, size_t frames)
{
    impl_->pipeline.pushCaptured(interleaved, frames);
}

std::vector<float> AudioEngine::takeCapturedFrames()
{
    return impl_->pipeline.takeCapturedFrames();
}

void AudioEngine::clearCapturedFrames()
{
    impl_->pipeline.clear();
}

AudioEngineSnapshot AudioEngine::snapshot() const
{
    AudioEngineSnapshot snap;
    const AudioPipeline::Snapshot pipe = impl_->pipeline.snapshot();
    std::lock_guard<std::mutex> lock(impl_->mutex);
    snap.running = impl_->running;
    snap.monitor_enabled = impl_->pipeline.monitorEnabled();
    snap.monitor_available = impl_->monitor_available;
    snap.monitor_volume = impl_->pipeline.monitorVolume();
    snap.sample_rate = impl_->sample_rate;
    snap.channels = impl_->channels;
    snap.captured_frames = pipe.captured_frames;
    snap.dropped_frames = pipe.dropped_frames;
    snap.monitor_rendered_frames = pipe.monitor_rendered_frames;
    snap.monitor_muted_frames = pipe.monitor_muted_frames;
    snap.monitor_dropped_frames = pipe.monitor_dropped_frames;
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
