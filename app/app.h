#pragma once

#include "tefdeck/audio/audio_prefs.h"
#include "tefdeck/engine/console_engine.h"
#include "tefdeck/engine/favorites.h"
#include "tefdeck/engine/spectrum_routing.h"
#include "tefdeck/engine/server_profiles.h"
#include "tefdeck/engine/update_checker.h"

#include <SDL.h>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

struct ImFont;

namespace tefdeck::app {

class DesktopApp {
public:
    DesktopApp();
    ~DesktopApp();

    bool init(const char* title, int width, int height);
    int run();

private:
    void shutdown();
    void applySpectrumRouting();
    void loadFonts(float dpi_scale);
    void pollEngine();
    void drawUi();
    void drawToolbar();
    void drawConnectionBanner();
    void drawUpdateBanner();
    void drawHeroDeck();
    void drawFavoritesPanel();
    void drawReceiverControlsPanel();
    void drawSpectrumTab();
    void drawScanTab();
    void drawDecoderTab();
    void drawMapTab();
    void drawRdsTab();
    void drawAdvancedTab();
    void drawDecoderParameters(decode::DecoderMode mode);
    void drawDecoderImages(decode::DecoderMode mode);
    void drawServerManagerModal();
    void drawDataPlaneModal();
    void drawSpectrumDetailsModal();
    void drawAboutModal();

    engine::RoutingContext buildRoutingContext() const;
    void setSignalMode(engine::SignalMode mode);
    void applySceneTemplate(int scene_idx);
    void applyRoutingHintAction(engine::HintAction action);
    void selectDecoderWithSmartRouting(decode::DecoderMode mode);
    void applyQuickPreset(const engine::DecoderQuickPreset& preset);

    void applyFavorite(const engine::FavoriteItem& item);
    void saveFavorites();
    void saveServerProfiles();
    void startUpdateCheck(bool manual);
    static void openReleaseUrl(const std::string& url);
    void enqueueConnTask(std::function<void()> task);
    void stopConnWorker();
    void connectSelectedServer();
    void connectServerProfile(const engine::ServerProfile& profile);
    void exportDecoderText(int format);

    const char* tr(const char* en, const char* zh) const { return ui_chinese_ ? zh : en; }
    void applyUiStyle();
    void loadUiPrefs();
    void saveUiPrefs();
    void handleShortcuts();
    void startDeviceWorker();
    void stopDeviceWorker();
    void requestSerialPortsRefresh();
    void requestAudioDevicesRefresh();
    void consumeAsyncDeviceResults();
    void applySerialPorts(std::vector<std::string> new_ports);
    bool applyAudioDevices(std::vector<audio::AudioDeviceInfo> new_inputs,
                           std::vector<audio::AudioDeviceInfo> new_outputs);
    void persistAudioPrefs();
    void applyHandshakeDefaults();
    void stepTune(int direction);
    void applyFrequencyInputText(const std::string& raw);
    void drawLevelLine(const std::deque<float>& values, float min_v, float max_v,
                       const char* id, float height, unsigned int color);
    void drawSMeter(float level_dbf, bool has_level, float peak_dbf, float width);
    void drawMiniBar(const char* label, float value_0_100, float width);

    engine::ConsoleEngine engine_;
    engine::RadioState radio_;
    bool was_session_ready_ = false;
    bool was_connected_ = false;

    SDL_Window* window_ = nullptr;
    SDL_GLContext gl_context_ = nullptr;
    float dpi_scale_ = 1.0f;

    ImFont* font_ui_ = nullptr;
    ImFont* font_label_ = nullptr;
    ImFont* font_mono_ = nullptr;
    ImFont* font_freq_hero_ = nullptr;
    std::vector<uint16_t> latin_ranges_;
    std::vector<uint16_t> cjk_ranges_;
    std::vector<uint16_t> hero_ranges_;

    // Background single-threaded connection worker so UI never blocks on disconnect/DNS.
    std::mutex conn_worker_mutex_;
    std::condition_variable conn_worker_cv_;
    std::deque<std::function<void()>> conn_tasks_;
    bool conn_worker_stop_ = false;
    std::thread conn_worker_;

    // Background device scanner so UI never blocks on serial or WASAPI/CoreAudio enumeration.
    struct DeviceScanState {
        std::mutex mutex;
        std::condition_variable cv;
        bool stop = false;
        bool want_serial = false;
        bool want_audio = false;
        bool serial_ready = false;
        bool audio_ready = false;
        std::vector<std::string> ports;
        std::vector<audio::AudioDeviceInfo> inputs;
        std::vector<audio::AudioDeviceInfo> outputs;
    };
    std::shared_ptr<DeviceScanState> device_scan_state_ = std::make_shared<DeviceScanState>();
    std::thread device_worker_;
    bool has_audio_device_list_ = false;

    // Snapshot mirror tracking so remote XDR TCP echoes sync back to UI controls.
    int synced_volume_ = -1;
    int synced_squelch_ = -999;
    int synced_deemphasis_ = -1;
    int synced_agc_ = -1;
    int synced_output_mode_ = -1;
    int synced_antenna_ = -1;
    bool synced_eq_ = false;
    bool synced_ims_ = false;
    bool synced_nr_ = false;
    bool synced_no_mute_tuning_ = false;
    uint32_t synced_step_hz_ = 0;
    bool has_synced_remote_controls_ = false;

    // Connection hub state (Control plane: 0 = Serial/USB, 1 = XDR TCP, 2 = Audio-Only).
    int conn_mode_ = 0;
    std::vector<std::string> ports_;
    int port_index_ = -1;
    bool custom_port_mode_ = false;
    char port_input_[256] = {};
    int baud_ = 115200;

    engine::ServerProfileStore server_profiles_;
    int selected_server_index_ = 0; // 0..N-1 saved profile, N = quick connect
    char quick_tcp_endpoint_[192] = "127.0.0.1:7373";
    char quick_tcp_password_[128] = {};
    bool quick_tcp_guest_ = false;
    bool quick_tcp_auto_reconnect_ = true;
    bool server_modal_open_requested_ = false;
    std::string editing_server_id_;
    char srv_edit_name_[96] = {};
    char srv_edit_host_[160] = {};
    int srv_edit_port_ = 7373;
    char srv_edit_password_[128] = {};
    bool srv_edit_show_pw_ = false;
    bool srv_edit_guest_ = false;
    bool srv_edit_auto_reconnect_ = true;
    char srv_edit_note_[160] = {};
    int srv_edit_audio_mode_ = 0; // 0=None, 1=HTTP Pull, 2=RTP Push, 3=WebSocket Pull
    char srv_edit_audio_url_[256] = {};
    int srv_edit_rtp_port_ = 5004;
    std::string active_tcp_profile_id_;
    std::string active_tcp_host_;
    uint16_t active_tcp_port_ = 7373;
    std::string active_tcp_password_;
    bool active_tcp_guest_ = false;
    bool active_tcp_auto_reconnect_ = true;

    // Tuner state.
    int freq_khz_ = 87500;
    int last_snapshot_freq_ = 0;
    bool has_last_snapshot_freq_ = false;
    bool freq_editing_ = false;
    bool freq_focus_pending_ = false;
    char freq_edit_buf_[32] = {};
    int fine_10hz_ = 0;
    int band_index_ = 0;
    int demod_index_ = 0;
    int disc_profile_index_ = 0;
    int iq_mode_index_ = 0;
    int iq_offset_index_ = 0;
    int iq_bw_index_ = 0;
    int fm_custom_bw_ = 0;
    int ext_bw_hz_ = 6000;
    int ext_step_hz_ = 100000;
    bool no_mute_tuning_ = false;
    int sam_side_ = 0;
    int polar_mode_ = 0;
    bool fmsi_enabled_ = false;
    bool auto_squelch_ = false;
    bool dx_scan_ = false;
    int volume_ = 75;
    int deemphasis_ = 0;
    int agc_ = 0;
    int output_mode_ = 0;
    int antenna_ = 0;
    int squelch_ = 0;
    int narrow_pitch_ = 700;
    bool eq_ = false;
    bool ims_ = false;
    bool nr_ = false;
    bool ssb_agc_fast_ = false;
    int bandwidth_value_ = 0;
    int last_mode_for_options_ = -1;
    int last_demod_for_options_ = -1;
    int last_band_for_options_ = -1;
    int last_bw_for_options_ = -1;
    int bandwidth_index_ = 0;
    bool was_has_info_ = false;
    std::string last_endpoint_label_;
    std::string last_surfaced_error_code_;

    // S-Meter peak hold.
    float smeter_peak_dbf_ = -20.0f;
    uint64_t smeter_peak_ms_ = 0;

    // Spectral scan state.
    int scan_from_khz_ = 87500;
    int scan_to_khz_ = 108000;
    int scan_step_khz_ = 100;
    int scan_bw_khz_ = 0;
    bool scan_repeat_ = false;
    bool scan_max_hold_ = false;
    engine::ScanViewport scan_viewport_;
    double scan_hover_freq_khz_ = -1.0;
    double scan_drag_start_x_ = 0.0;
    double scan_drag_view_from_ = 0.0;
    double scan_drag_view_to_ = 0.0;
    bool scan_drag_moved_ = false;

    // Audio & recorder state.
    std::vector<audio::AudioDeviceInfo> inputs_;
    std::vector<audio::AudioDeviceInfo> outputs_;
    int input_index_ = 0;
    int output_index_ = 0;
    audio::AudioPreferences audio_prefs_;
    uint64_t last_device_check_ms_ = 0;
    float monitor_volume_ = 0.8f;
    bool monitor_enabled_ = true;
    char record_path_[512] = "tefdeck-recording.wav";
    int rec_format_index_ = 0; // 0=WAV, 1=MP3 128k, 2=MP3 192k
    bool rec_gate_enabled_ = false;
    int rec_gate_threshold_db_ = -40;
    float rec_gate_hold_sec_ = 0.5f;
    std::string audio_error_;
    int net_audio_mode_idx_ = 0; // 0=Local, 1=HTTP Pull, 2=RTP Push, 3=WebSocket Pull
    char net_audio_url_buf_[256] = "http://127.0.0.1/audio";
    int net_audio_rtp_port_ = 5004;
    bool active_profile_has_custom_audio_url_ = false;
    bool applied_cap_net_endpoints_ = false;

    // UI preferences & workspace state.
    char call_query_[64] = {};
    std::string call_result_;
    bool ui_chinese_ = false;
    bool ui_light_ = false;
    float ui_scale_ = 1.0f;
    protocol::SignalUnit signal_unit_ = protocol::SignalUnit::Dbf;
    int active_tab_ = 0; // 0=Spectrum, 1=Scan, 2=Decoders, 3=Map, 4=RDS, 5=Advanced
    int requested_tab_ = -1;
    bool about_open_requested_ = false;
    bool decoder_auto_scroll_ = true;
    bool decoder_highlight_ = true;
    int decoder_autosave_idx_ = 0; // 0=Off, 1=1m, 2=5m, 3=15m
    char alert_keywords_buf_[256] = {};
    bool navtex_urgent_alert_ = true;

    // Offline radio map viewport & QTH state.
    char map_qth_buf_[16] = "OM91";
    float map_zoom_ = 1.0f;
    float map_center_lon_ = 105.0f;
    float map_center_lat_ = 25.0f;
    bool map_show_grayline_ = true;
    bool map_show_grid_ = true;

    // WEFAX slant & UTC scheduler UI state.
    bool wefax_auto_slant_ = true;
    int wefax_manual_slant_ppm_ = 0;
    char wefax_sched_name_[64] = "JMH Tokyo";
    int wefax_sched_hour_ = 0;
    int wefax_sched_min_ = 0;
    int wefax_sched_dur_ = 15;
    int wefax_sched_freq_khz_ = 7795;
    uint64_t last_wefax_sched_poll_sec_ = 0;

    // Decoder parameter state.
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

    // Decoder image galleries & favorites.
    std::vector<decode::SstvImage> sstv_gallery_;
    std::vector<decode::WefaxImage> wefax_gallery_;
    int sstv_gallery_index_ = 0;
    int wefax_gallery_index_ = 0;
    engine::FavoritesStore favorites_;
    int fav_category_index_ = 0;
    int fav_filter_index_ = 0;
    bool fav_add_expanded_ = false;
    char fav_name_[128] = {};

    // In-app GitHub release update check state (shared with async worker thread).
    struct UpdateAsyncState {
        std::mutex mutex;
        bool checking = false;
        bool available = false;
        bool banner_dismissed = false;
        engine::ReleaseInfo release;
        std::string status_en;
        std::string status_zh;
    };
    engine::UpdatePrefs update_prefs_;
    char update_mirror_buf_[400] = {};
    std::shared_ptr<UpdateAsyncState> update_state_ = std::make_shared<UpdateAsyncState>();
    std::thread update_thread_;
    char fav_new_category_[64] = {};
    unsigned int image_texture_ = 0;
    uint32_t texture_key_id_ = 0;
    int texture_key_rows_ = 0;
    int texture_key_mode_ = -1;
    std::vector<uint8_t> image_rgba_scratch_;

    // Spectrum, oscilloscope & waterfall GL texture.
    unsigned int waterfall_texture_ = 0;
    int wf_tex_cols_ = 0;
    int wf_tex_rows_ = 0;
    uint64_t wf_tex_frame_ = 0;
    uint64_t wf_tex_last_upload_ms_ = 0;
    float wf_tex_lo_db_ = -100.0f;
    float wf_tex_hi_db_ = -20.0f;
    int wf_range_index_ = 2;
    int wf_gain_db_ = 10;
    bool wf_auto_scale_ = true;
    bool scope_view_enabled_ = false;
    float scope_window_ms_ = 20.0f;
    float scope_gain_ = 1.0f;
    bool wf_mark_ft8_ = true;
    bool wf_mark_wspr_ = true;
    int wf_marker_hz_ = 0;
    float wf_hover_hz_ = -1.0f;
    std::vector<uint8_t> wf_rgba_scratch_;

    // 40 kHz Complex IQ SDR & Dual-Plane Data Plane UI state.
    bool data_plane_modal_open_requested_ = false;
    engine::SignalMode signal_mode_ = engine::SignalMode::Audio;
    // 统一频谱来源偏好：记录用户上次在频谱区域选中的来源（默认 USB 连续 IQ）
    engine::IqSourceKind preferred_iq_source_ = engine::IqSourceKind::UsbUacMem;
    // 共享 core 自动路由：默认 Auto，支持手动锁定与不可用回退。
    engine::SpectrumSource spectrum_source_ = engine::SpectrumSource::Auto;
    engine::SpectrumSource last_routed_spectrum_source_ = engine::SpectrumSource::Auto;
    bool has_last_routed_spectrum_source_ = false;
    bool spectrum_disc_override_ = false;
    engine::SpectrumRoutingDecision current_spectrum_route_;
    bool current_spectrum_route_valid_ = false;
    bool spectrum_tab_visible_frame_ = false;
    bool spectrum_stop_sent_hidden_ = false;
    // 机内直采（40 kHz）来源状态：实时循环、抓拍与暂停
    bool dsp_ring_iq_view_ = false;
    bool dsp_ring_live_running_ = false;
    uint64_t dsp_ring_live_last_req_ms_ = 0;
    uint64_t dsp_ring_live_last_progress_ms_ = 0;
    uint64_t dsp_ring_live_last_blocks_ = 0;
    int dsp_ring_iq_mode_index_ = 0; // 0=@IQ,read, 1=@IQ,stream
    int dsp_ring_iq_pairs_ = 128;
    int dsp_ring_iq_blocks_ = 8;
    bool spectrum_details_open_requested_ = false;
    bool iq_show_gap_rows_ = true;
    std::string dismissed_hint_key_;
    bool iq_sdr_enabled_ = false;
    int iq_sdr_mode_index_ = 0; // 0=USB, 1=LSB, 2=CW, 3=AM, 4=SAM
    float iq_sdr_offset_hz_ = 0.0f;
    int iq_sdr_bw_hz_ = 2800;
    bool iq_sdr_swap_ = false;
    bool iq_sdr_dc_remove_ = false;

    std::deque<float> signal_history_;
    std::deque<float> audio_history_;
    std::string status_message_;
};

} // namespace tefdeck::app
