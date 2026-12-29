#pragma once

#include "tefconsole/audio/audio_prefs.h"
#include "tefconsole/engine/console_engine.h"
#include "tefconsole/engine/favorites.h"

#include <SDL.h>

#include <cstdint>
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
    void drawFavoritesPanel();
    void applyFavorite(const engine::FavoriteItem& item);
    void saveFavorites();
    void drawSpectrumPanel();
    void drawAudioPanel();
    void drawDecoderPanel();
    void drawDecoderParameters(decode::DecoderMode mode);
    void drawDecoderImages(decode::DecoderMode mode);
    void exportDecoderText(int format);
    void drawLogPanel();
    void drawAboutModal();
    const char* tr(const char* en, const char* zh) const { return ui_chinese_ ? zh : en; }
    void applyUiStyle();
    void loadUiPrefs();
    void saveUiPrefs();
    void handleShortcuts();
    bool refreshDevices();
    void persistAudioPrefs();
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
    double scan_view_from_khz_ = 0.0;
    double scan_view_to_khz_ = 0.0;
    double scan_hover_freq_khz_ = -1.0;
    double scan_drag_start_x_ = 0.0;
    double scan_drag_view_from_ = 0.0;
    double scan_drag_view_to_ = 0.0;
    bool scan_drag_moved_ = false;

    std::vector<audio::AudioDeviceInfo> inputs_;
    std::vector<audio::AudioDeviceInfo> outputs_;
    int input_index_ = 0;
    int output_index_ = 0;
    audio::AudioPreferences audio_prefs_;
    uint64_t last_device_check_ms_ = 0;
    float monitor_volume_ = 0.8f;
    bool monitor_enabled_ = true;
    char record_path_[512] = "tef-console-recording.wav";
    bool rec_gate_enabled_ = false;
    int rec_gate_threshold_db_ = -40;
    float rec_gate_hold_sec_ = 0.5f;
    std::string audio_error_;

    char call_query_[64] = {};
    std::string call_result_;
    bool ui_chinese_ = false;
    bool ui_light_ = false;
    float ui_scale_ = 1.0f;
    bool about_open_requested_ = false;
    bool decoder_auto_scroll_ = true;
    bool decoder_highlight_ = true;
    bool decoder_auto_save_ = false;
    int decoder_auto_save_sec_ = 60;
    uint64_t last_auto_save_ms_ = 0;

    int cw_tone_hz_ = 700;
    int cw_wpm_ = 20;
    int rtty_mark_hz_ = 2125;
    int rtty_space_hz_ = 2295;
    int rtty_baud_index_ = 0;
    bool rtty_reverse_ = false;
    int psk_tone_hz_ = 1000;
    bool psk_auto_tone_ = true;
    bool psk_afc_ = true;
    bool psk_invert_ = false;
    int navtex_mark_hz_ = 1615;
    int navtex_space_hz_ = 1785;
    bool navtex_auto_tone_ = true;
    bool navtex_invert_ = false;
    int wefax_lpm_index_ = 1;

    std::vector<decode::SstvImage> sstv_gallery_;
    std::vector<decode::WefaxImage> wefax_gallery_;
    int sstv_gallery_index_ = 0;
    int wefax_gallery_index_ = 0;
    engine::FavoritesStore favorites_;
    int fav_category_index_ = 0;
    int fav_filter_index_ = 0;
    char fav_name_[128] = {};
    char fav_new_category_[64] = {};
    unsigned int image_texture_ = 0;
    uint32_t texture_key_id_ = 0;
    int texture_key_rows_ = 0;
    int texture_key_mode_ = -1;
    std::vector<uint8_t> image_rgba_scratch_;

    unsigned int waterfall_texture_ = 0;
    int wf_tex_cols_ = 0;
    int wf_tex_rows_ = 0;
    uint64_t wf_tex_frame_ = 0;
    uint64_t wf_tex_last_upload_ms_ = 0;
    int wf_range_index_ = 2;
    int wf_gain_db_ = 10;
    bool wf_mark_ft8_ = true;
    bool wf_mark_wspr_ = true;
    int wf_marker_hz_ = 0;
    float wf_hover_hz_ = -1.0f;
    std::vector<uint8_t> wf_rgba_scratch_;

    std::deque<float> signal_history_;
    std::deque<float> audio_history_;
    std::string status_message_;
};

} // namespace tefconsole::app
