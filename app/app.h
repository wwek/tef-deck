#pragma once

#include "tefconsole/engine/console_engine.h"

#include <SDL.h>

#include <deque>
#include <string>
#include <vector>

namespace tefconsole::app {

class DesktopApp {
public:
    DesktopApp();
    ~DesktopApp();

    bool init(const char* title, int width, int height);
    int run();

private:
    void shutdown();
    void pollEngine();
    void drawUi();
    void drawToolbar();
    void drawTunerPanel();
    void drawSignalPanel();
    void drawScanPanel();
    void drawSpectrumPanel();
    void drawAudioPanel();
    void drawDecoderPanel();
    void drawLogPanel();
    void refreshDevices();
    void applyHandshakeDefaults();
    void drawLevelLine(const std::deque<float>& values, float min_v, float max_v,
                       const char* id, float height, unsigned int color);

    engine::ConsoleEngine engine_;
    engine::RadioState radio_;
    bool was_session_ready_ = false;
    bool was_connected_ = false;

    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_context_ = nullptr;

    std::vector<std::string> ports_;
    int port_index_ = -1;
    char port_input_[256] = {};
    int baud_ = 115200;

    int freq_khz_ = 87500;
    int last_snapshot_freq_ = 0;
    bool has_last_snapshot_freq_ = false;
    int fine_10hz_ = 0;
    bool fine_enabled_ = false;
    int band_index_ = 0;
    int demod_index_ = 0;
    int disc_profile_index_ = 0;
    int iq_mode_index_ = 0;
    int iq_offset_index_ = 0;
    int iq_bw_index_ = 0;
    int am_filter_ = 0;
    int fm_custom_bw_ = 0;
    int ext_bw_hz_ = 6000;
    int ext_step_hz_ = 1000;
    bool no_mute_tuning_ = false;
    int sam_side_ = 0;
    int polar_mode_ = 0;
    bool fmsi_enabled_ = false;
    bool auto_squelch_ = false;
    bool dx_scan_ = false;
    int scan_sensitivity_ = 10;
    int scan_hold_ = 0;
    int volume_ = 75;
    int deemphasis_ = 0;
    int agc_ = 0;
    int output_mode_ = 0;
    int antenna_ = 0;
    int squelch_ = 0;
    int narrow_pitch_ = 700;
    int ppm_ = 0;
    int quality_interval_ms_ = 0;
    bool eq_ = false;
    bool ims_ = false;
    bool nr_ = false;
    bool ssb_agc_fast_ = false;
    int bandwidth_value_ = 0;
    int last_mode_for_options_ = -1;
    int bandwidth_index_ = 0;

    int scan_from_khz_ = 87500;
    int scan_to_khz_ = 108000;
    int scan_step_khz_ = 100;
    int scan_bw_khz_ = 0;
    bool scan_repeat_ = false;
    bool scan_max_hold_ = false;

    std::vector<audio::AudioDeviceInfo> inputs_;
    std::vector<audio::AudioDeviceInfo> outputs_;
    int input_index_ = 0;
    int output_index_ = 0;
    float monitor_volume_ = 0.8f;
    bool monitor_enabled_ = true;
    char record_path_[512] = "tef-console-recording.wav";
    std::string audio_error_;

    int decoder_index_ = 0;
    bool decoder_auto_scroll_ = true;

    std::deque<float> signal_history_;
    std::deque<float> audio_history_;
    std::string status_message_;
};

} // namespace tefconsole::app
