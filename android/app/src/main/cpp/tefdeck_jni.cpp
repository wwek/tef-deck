#include "tefdeck/audio/audio_pipeline.h"
#include "tefdeck/audio/net_audio_receiver.h"
#include "tefdeck/audio/recorder.h"
#include "tefdeck/decode/decoder.h"
#include "tefdeck/dsp/dsp_ring_iq.h"
#include "tefdeck/dsp/iq_demodulator.h"
#include "tefdeck/dsp/spectrum.h"
#include "tefdeck/engine/controller.h"
#include "tefdeck/engine/decode_log_exporter.h"
#include "tefdeck/engine/favorites.h"
#include "tefdeck/engine/operating_mode.h"
#include "tefdeck/engine/radio_map.h"
#include "tefdeck/engine/server_profiles.h"
#include "tefdeck/engine/signal_routing.h"
#include "tefdeck/engine/spectrum_routing.h"
#include "tefdeck/engine/wefax_scheduler.h"
#include "tefdeck/io/queue_transport.h"
#include "tefdeck/io/tcp_transport.h"
#include "tefdeck/protocol/protocol.h"

#include "nlohmann/json.hpp"

#include <jni.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace {

using json = nlohmann::json;

struct AndroidSession {
    tefdeck::engine::RadioController controller;
    tefdeck::dsp::SpectrumAnalyzer spectrum;
    tefdeck::dsp::DspRingIqSpectrum iq_spectrum;
    std::mutex iq_mutex;
    tefdeck::dsp::IqDemodulator iq_demod;
    tefdeck::decode::DecoderEngine decoders;
    tefdeck::audio::WavRecorder recorder;
    tefdeck::engine::RadioMapStore radio_map;
    tefdeck::engine::DecodeLogStore decode_logs;
    tefdeck::engine::WefaxScheduler wefax_scheduler;
    tefdeck::audio::AudioPipeline pipeline {48000, 2, 4};
    tefdeck::audio::NetAudioReceiver net_audio;
    std::shared_ptr<tefdeck::io::QueueTransport> transport;
    std::mutex transport_mutex;
    tefdeck::engine::FavoritesStore favorites;
    tefdeck::engine::ServerProfileStore servers;
    std::string storage_dir;
    std::mutex store_mutex;
    size_t seen_ft8_count = 0;
    size_t seen_wspr_count = 0;
    uint64_t seen_aprs_frames = 0;
    size_t seen_navtex_count = 0;
    struct DecoderConfig {
        double cw_tone_hz = 700.0;
        double cw_wpm = 20.0;
        double rtty_mark_hz = 2125.0;
        double rtty_space_hz = 2295.0;
        double rtty_baud = 45.45;
        bool rtty_reverse = false;
        double psk_tone_hz = 1000.0;
        bool psk_auto_tone = true;
        bool psk_afc = true;
        bool psk_invert = false;
        double navtex_mark_hz = 1615.0;
        double navtex_space_hz = 1785.0;
        bool navtex_auto_tone = true;
        bool navtex_invert = false;
        int wefax_lpm = 120;
        bool wefax_auto_slant = true;
        double wefax_manual_slant_ppm = 0.0;
    } decoder_cfg;
    std::atomic<float> audio_level_dbfs {-120.0f};
    std::atomic<uint64_t> audio_frames {0};
    std::atomic<float> scope_window_ms {20.0f};
    std::atomic<float> scope_gain {1.0f};
    std::atomic<int> signal_mode {static_cast<int>(tefdeck::engine::SignalMode::Audio)};
    std::atomic<int> spectrum_selection {static_cast<int>(tefdeck::engine::SpectrumSource::Auto)};
    std::atomic<int> ui_control_plane {static_cast<int>(tefdeck::engine::ControlPlane::AudioOnly)};
    std::atomic<int> ui_data_plane {static_cast<int>(tefdeck::engine::DataPlane::None)};
    std::atomic<bool> ui_data_running {false};
    std::atomic<int> last_routed_sig_format {static_cast<int>(tefdeck::protocol::SignalFormat::Unknown)};
    std::vector<float> mono;
    std::vector<float> stereo;
    std::vector<float> iq_audio;
    std::mutex audio_mutex;

    AndroidSession()
        : spectrum(tefdeck::dsp::SpectrumConfig {})
    {
        // Mirror desktop defaults: monitor enabled at 0.8 gain.
        pipeline.setMonitorEnabled(true);
        pipeline.setMonitorVolume(0.8f);
        tefdeck::dsp::DspRingIqSpectrumConfig iq_cfg;
        iq_cfg.waterfall_rows = 512;
        iq_cfg.min_db = -110.0f;
        iq_cfg.max_db = 0.0f;
        iq_spectrum.configure(iq_cfg);
    }
};

AndroidSession* sessionFrom(jlong handle)
{
    return reinterpret_cast<AndroidSession*>(handle);
}

std::string jstringToUtf8(JNIEnv* env, jstring value)
{
    if (value == nullptr) {
        return {};
    }
    const char* chars = env->GetStringUTFChars(value, nullptr);
    if (chars == nullptr) {
        return {};
    }
    std::string out(chars);
    env->ReleaseStringUTFChars(value, chars);
    return out;
}

jstring utf8ToJstring(JNIEnv* env, const std::string& value)
{
    if (value.empty()) {
        return env->NewString(nullptr, 0);
    }
    const std::vector<uint16_t> utf16 = tefdeck::protocol::utf8ToUtf16(value);
    if (utf16.empty()) {
        return env->NewString(nullptr, 0);
    }
    return env->NewString(reinterpret_cast<const jchar*>(utf16.data()),
                          static_cast<jsize>(utf16.size()));
}

} // namespace

extern "C" JNIEXPORT jlong JNICALL
Java_io_tefdeck_app_NativeBridge_nativeCreate(JNIEnv*, jobject)
{
    auto* session = new AndroidSession();
    return reinterpret_cast<jlong>(session);
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeDestroy(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(session->transport_mutex);
        session->transport.reset();
    }
    session->net_audio.stop();
    session->controller.disconnect();
    {
        std::lock_guard<std::mutex> lock(session->audio_mutex);
        session->recorder.stop();
    }
    delete session;
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetStorageDir(JNIEnv* env, jobject, jlong handle,
                                                        jstring dir_path)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return;
    }
    const std::string dir = jstringToUtf8(env, dir_path);
    std::lock_guard<std::mutex> lock(session->store_mutex);
    session->storage_dir = dir;
    if (!dir.empty()) {
        session->favorites.load(dir + "/tefdeck-favorites.json");
        session->servers.load(dir + "/tefdeck-servers.json");
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConnectQueue(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    session->controller.disconnect();
    auto transport = std::make_shared<tefdeck::io::QueueTransport>();
    {
        std::lock_guard<std::mutex> lock(session->transport_mutex);
        session->transport = transport;
    }
    session->controller.setSharedTransport(transport);
    // connect() calls QueueTransport::open(), clears queues and sends the 'x'
    // handshake into the outbound queue for the Java USB writer thread.
    const bool ok = session->controller.connect("android-usb", 115200);
    return ok ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConnectTcp(JNIEnv* env, jobject, jlong handle,
                                                     jstring host, jint port, jstring password,
                                                     jboolean guest_only, jboolean auto_reconnect,
                                                     jstring profile_id, jstring profile_name)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    {
        std::lock_guard<std::mutex> lock(session->transport_mutex);
        session->transport.reset();
    }
    tefdeck::engine::TcpConnectOptions opts;
    opts.host = jstringToUtf8(env, host);
    opts.port = static_cast<uint16_t>(std::clamp<int>(port > 0 ? port : 7373, 1, 65535));
    opts.password = jstringToUtf8(env, password);
    opts.guest_only = (guest_only == JNI_TRUE);
    opts.auto_reconnect = (auto_reconnect == JNI_TRUE);
    opts.profile_id = jstringToUtf8(env, profile_id);
    opts.profile_name = jstringToUtf8(env, profile_name);
    return session->controller.connectTcp(opts) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeReconnectNow(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        session->controller.reconnectNow();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeCancelReconnect(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        session->controller.cancelReconnect();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeRequestStop(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        session->controller.requestStop();
        session->net_audio.requestStop();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeDisconnect(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        {
            std::lock_guard<std::mutex> lock(session->transport_mutex);
            session->transport.reset();
        }
        session->controller.disconnect();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeFeedRx(JNIEnv* env, jobject, jlong handle,
                                                  jbyteArray data, jint len)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || data == nullptr || len <= 0) {
        return;
    }
    std::shared_ptr<tefdeck::io::QueueTransport> transport;
    {
        std::lock_guard<std::mutex> lock(session->transport_mutex);
        transport = session->transport;
    }
    if (!transport) {
        return;
    }
    const jsize array_len = env->GetArrayLength(data);
    const jsize safe_len = std::min<jsize>(static_cast<jsize>(len), array_len);
    if (safe_len <= 0) {
        return;
    }
    jbyte* bytes = env->GetByteArrayElements(data, nullptr);
    if (bytes == nullptr) {
        return;
    }
    transport->pushRx(reinterpret_cast<const uint8_t*>(bytes),
                      static_cast<size_t>(safe_len));
    env->ReleaseByteArrayElements(data, bytes, JNI_ABORT);
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_tefdeck_app_NativeBridge_nativeTakeTx(JNIEnv* env, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return env->NewByteArray(0);
    }
    std::shared_ptr<tefdeck::io::QueueTransport> transport;
    {
        std::lock_guard<std::mutex> lock(session->transport_mutex);
        transport = session->transport;
    }
    if (!transport) {
        return env->NewByteArray(0);
    }
    std::string tx = transport->takeTx();
    jbyteArray out = env->NewByteArray(static_cast<jsize>(tx.size()));
    if (out != nullptr && !tx.empty()) {
        env->SetByteArrayRegion(out, 0, static_cast<jsize>(tx.size()),
                                reinterpret_cast<const jbyte*>(tx.data()));
    }
    return out;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSendCommand(JNIEnv* env, jobject, jlong handle,
                                                       jstring command)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const std::string cmd = jstringToUtf8(env, command);
    return session->controller.sendRaw(cmd) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeTune(JNIEnv*, jobject, jlong handle, jint freq_khz)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.tune(static_cast<uint32_t>(freq_khz))
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetMode(JNIEnv*, jobject, jlong handle, jint mode)
{
    AndroidSession* session = sessionFrom(handle);
    tefdeck::protocol::TunerMode parsed = tefdeck::protocol::TunerMode::FM;
    if (session == nullptr || !tefdeck::protocol::parseMode(mode, &parsed)) {
        return JNI_FALSE;
    }
    return session->controller.setMode(parsed) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetDecoder(JNIEnv*, jobject, jlong handle, jint mode)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    static const tefdeck::decode::DecoderMode modes[] = {
        tefdeck::decode::DecoderMode::Off,
        tefdeck::decode::DecoderMode::CW,
        tefdeck::decode::DecoderMode::RTTY,
        tefdeck::decode::DecoderMode::PSK31,
        tefdeck::decode::DecoderMode::NAVTEX,
        tefdeck::decode::DecoderMode::WSPR,
        tefdeck::decode::DecoderMode::FT8,
        tefdeck::decode::DecoderMode::APRS,
        tefdeck::decode::DecoderMode::SSTV,
        tefdeck::decode::DecoderMode::WEFAX,
        tefdeck::decode::DecoderMode::DRM,
    };
    const int count = static_cast<int>(sizeof(modes) / sizeof(modes[0]));
    if (mode < 0 || mode >= count) {
        return JNI_FALSE;
    }
    {
        std::lock_guard<std::mutex> lock(session->audio_mutex);
        session->decoders.selectMode(modes[mode]);
    }
    const auto cur_sig = static_cast<tefdeck::engine::SignalMode>(session->signal_mode.load());
    if (cur_sig == tefdeck::engine::SignalMode::Iq40k) {
        const auto rec = tefdeck::engine::recommendedIqForDecoder(modes[mode]);
        if (rec.should_apply) {
            session->iq_demod.setMode(rec.mode);
            session->iq_demod.setBandwidthHz(rec.bandwidth_hz);
        }
    } else {
        const auto st = session->controller.snapshot();
        if (st.connected && st.auth_role != tefdeck::engine::AuthRole::Guest) {
            // Data presets also route the firmware signal path (e.g. @MODE,rtty or
            // @SIG,if,12 for DRM30) so demod and decoder stay consistent.
            (void)tefdeck::engine::applyDecoderPreset(session->controller, modes[mode]);
        }
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConfigureCw(JNIEnv*, jobject, jlong handle,
                                                      jdouble tone_hz, jdouble wpm)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const double tone = std::clamp(static_cast<double>(tone_hz), 200.0, 3000.0);
    const double speed = std::clamp(static_cast<double>(wpm), 5.0, 60.0);
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    session->decoder_cfg.cw_tone_hz = tone;
    session->decoder_cfg.cw_wpm = speed;
    session->decoders.configureCw(tone, speed);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConfigureRtty(JNIEnv*, jobject, jlong handle,
                                                        jdouble mark_hz, jdouble space_hz,
                                                        jdouble baud, jboolean reverse)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const double mark = std::clamp(static_cast<double>(mark_hz), 200.0, 4000.0);
    const double space = std::clamp(static_cast<double>(space_hz), 200.0, 4000.0);
    const double rate = std::clamp(static_cast<double>(baud), 10.0, 300.0);
    const bool rev = reverse == JNI_TRUE;
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    session->decoder_cfg.rtty_mark_hz = mark;
    session->decoder_cfg.rtty_space_hz = space;
    session->decoder_cfg.rtty_baud = rate;
    session->decoder_cfg.rtty_reverse = rev;
    session->decoders.configureRtty(mark, space, rate, rev);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConfigurePsk31(JNIEnv*, jobject, jlong handle,
                                                         jdouble tone_hz, jboolean auto_tone,
                                                         jboolean afc, jboolean invert)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const double tone = std::clamp(static_cast<double>(tone_hz), 200.0, 4000.0);
    const bool auto_enabled = auto_tone == JNI_TRUE;
    const bool afc_enabled = afc == JNI_TRUE;
    const bool inv = invert == JNI_TRUE;
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    session->decoder_cfg.psk_tone_hz = tone;
    session->decoder_cfg.psk_auto_tone = auto_enabled;
    session->decoder_cfg.psk_afc = afc_enabled;
    session->decoder_cfg.psk_invert = inv;
    session->decoders.configurePsk31(tone, auto_enabled, afc_enabled, inv);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConfigureNavtex(JNIEnv*, jobject, jlong handle,
                                                          jdouble mark_hz, jdouble space_hz,
                                                          jboolean auto_tone, jboolean invert)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const double mark = std::clamp(static_cast<double>(mark_hz), 200.0, 4000.0);
    const double space = std::clamp(static_cast<double>(space_hz), 200.0, 4000.0);
    const bool auto_enabled = auto_tone == JNI_TRUE;
    const bool inv = invert == JNI_TRUE;
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    session->decoder_cfg.navtex_mark_hz = mark;
    session->decoder_cfg.navtex_space_hz = space;
    session->decoder_cfg.navtex_auto_tone = auto_enabled;
    session->decoder_cfg.navtex_invert = inv;
    session->decoders.configureNavtex(mark, space, auto_enabled, inv);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConfigureWefaxLpm(JNIEnv*, jobject, jlong handle,
                                                            jint lpm)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const int chosen = (lpm == 60 || lpm == 120 || lpm == 240) ? lpm : 120;
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    session->decoder_cfg.wefax_lpm = chosen;
    session->decoders.configureWefaxLpm(chosen);
    return JNI_TRUE;
}

void processAudioFramesLocked(AndroidSession* session, const float* stereo_interleaved,
                              size_t frame_count)
{
    if (session == nullptr || stereo_interleaved == nullptr || frame_count == 0) {
        return;
    }
    const auto iq_cfg = session->iq_demod.config();
    session->pipeline.setMonitorBypassCapture(iq_cfg.enabled);
    session->pipeline.pushCaptured(stereo_interleaved, frame_count);
    std::vector<float> captured = session->pipeline.takeCapturedFrames();
    const size_t captured_frames = captured.size() / 2U;
    if (captured_frames == 0) {
        return;
    }
    session->spectrum.setSampleRate(48000.0f);
    const float* downstream_stereo = captured.data();
    if (iq_cfg.enabled) {
        session->spectrum.processComplexIq(captured.data(), captured_frames,
                                           iq_cfg.swap_iq, iq_cfg.dc_remove);
        session->iq_demod.setSampleRate(48000.0);
        session->iq_audio.resize(captured_frames * 2U);
        session->iq_demod.processStereoIqToStereo(captured.data(), session->iq_audio.data(),
                                                  captured_frames);
        session->pipeline.pushMonitor(session->iq_audio.data(), captured_frames);
        // Feed demodulated mono audio into the oscilloscope ring without extra threads.
        session->mono.resize(captured_frames);
        for (size_t i = 0; i < captured_frames; ++i) {
            session->mono[i] = 0.5f * (session->iq_audio[i * 2U] + session->iq_audio[i * 2U + 1U]);
        }
        session->spectrum.pushOscilloscopeAudio(session->mono.data(), session->mono.size());
        downstream_stereo = session->iq_audio.data();
        session->audio_level_dbfs.store(
            tefdeck::dsp::SpectrumAnalyzer::rmsDbfs(downstream_stereo, captured_frames));
    } else {
        session->mono.resize(captured_frames);
        for (size_t i = 0; i < captured_frames; ++i) {
            const float l = captured[i * 2U];
            const float r = captured[i * 2U + 1U];
            session->mono[i] = 0.5f * (l + r);
        }
        session->audio_level_dbfs.store(
            tefdeck::dsp::SpectrumAnalyzer::rmsDbfs(captured.data(), captured_frames));
        session->spectrum.process(session->mono.data(), session->mono.size());
    }
    session->decoders.processStereo(downstream_stereo, captured_frames, 48000);
    if (session->recorder.isRecording() &&
        !session->recorder.writeFrames(downstream_stereo, captured_frames)) {
        (void)session->recorder.stop();
    }

    // Ingest new structured decode events into offline radio map & decode log exporter.
    const uint64_t now_ms = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
    const auto rs = session->controller.snapshot();
    const uint64_t freq_hz =
        rs.freq_hz > 0 ? rs.freq_hz : static_cast<uint64_t>(rs.freq_khz) * 1000ULL;

    const auto& ft8_msgs = session->decoders.ft8().messages();
    if (ft8_msgs.size() < session->seen_ft8_count) session->seen_ft8_count = 0;
    while (session->seen_ft8_count < ft8_msgs.size()) {
        const auto& m = ft8_msgs[session->seen_ft8_count++];
        session->radio_map.ingestFt8(m, freq_hz, now_ms);
        session->decode_logs.addEntry("FT8", freq_hz, m.text, m.from, m.grid, 0, now_ms);
    }
    const auto& wspr_res = session->decoders.wspr().results();
    if (wspr_res.size() < session->seen_wspr_count) session->seen_wspr_count = 0;
    while (session->seen_wspr_count < wspr_res.size()) {
        const auto& r = wspr_res[session->seen_wspr_count++];
        session->radio_map.ingestWspr(r, freq_hz, now_ms);
        session->decode_logs.addEntry(
            "WSPR", freq_hz, r.callsign + " " + r.locator + " " + std::to_string(r.power_dbm) + " dBm",
            r.callsign, r.locator, 0, now_ms);
    }
    const uint64_t aprs_ok = session->decoders.aprs().framesOk();
    if (aprs_ok < session->seen_aprs_frames) session->seen_aprs_frames = 0;
    if (aprs_ok > session->seen_aprs_frames) {
        session->seen_aprs_frames = aprs_ok;
        const auto& pkt = session->decoders.aprs().lastPacket();
        session->radio_map.ingestAprs(pkt, freq_hz, now_ms);
        std::string grid;
        if (pkt.has_position) {
            grid = tefdeck::engine::latLonToMaidenhead(pkt.position.lat, pkt.position.lon, 6);
        } else if (pkt.has_object) {
            grid = tefdeck::engine::latLonToMaidenhead(
                pkt.object.position.lat, pkt.object.position.lon, 6);
        }
        session->decode_logs.addEntry("APRS", freq_hz, pkt.src + ">" + pkt.dest + ":" + pkt.info,
                                      pkt.src, grid, 0, now_ms);
    }
    const auto& nav_msgs = session->decoders.navtex().messages();
    if (nav_msgs.size() < session->seen_navtex_count) session->seen_navtex_count = 0;
    while (session->seen_navtex_count < nav_msgs.size()) {
        const auto& m = nav_msgs[session->seen_navtex_count++];
        session->decode_logs.addEntry(
            "NAVTEX", freq_hz, "ZCZC " + m.station + std::string(1, m.type) + m.serial + " " + m.body,
            m.station, "", m.type, now_ms);
    }
    const auto active_mode = session->decoders.activeMode();
    if (active_mode != tefdeck::decode::DecoderMode::Off &&
        active_mode != tefdeck::decode::DecoderMode::FT8 &&
        active_mode != tefdeck::decode::DecoderMode::WSPR &&
        active_mode != tefdeck::decode::DecoderMode::APRS &&
        active_mode != tefdeck::decode::DecoderMode::NAVTEX) {
        for (const auto& line : session->decoders.takeLines()) {
            if (!line.empty()) {
                session->decode_logs.addEntry(tefdeck::decode::decoderModeName(active_mode),
                                              freq_hz, line, "", "", 0, now_ms);
            }
        }
    }
    (void)session->decode_logs.pollAutoSave(now_ms / 1000ULL);
    session->audio_frames.fetch_add(static_cast<uint64_t>(captured_frames));
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeFeedAudio(JNIEnv* env, jobject, jlong handle,
                                                     jshortArray pcm, jint frames)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || pcm == nullptr || frames <= 0) {
        return;
    }
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    const jsize array_len = env->GetArrayLength(pcm);
    int frame_count = frames;
    if (array_len < frame_count * 2) {
        frame_count = array_len / 2;
    }
    if (frame_count <= 0) {
        return;
    }
    jshort* samples = env->GetShortArrayElements(pcm, nullptr);
    if (samples == nullptr) {
        return;
    }
    // Interleaved stereo PCM16 (L,R,L,R...): keep both channels for IQ/DRM,
    // derive mono for spectrum/level display.
    session->stereo.resize(static_cast<size_t>(frame_count) * 2U);
    for (int i = 0; i < frame_count; ++i) {
        const float l = static_cast<float>(samples[i * 2]) / 32768.0f;
        const float r = static_cast<float>(samples[i * 2 + 1]) / 32768.0f;
        session->stereo[static_cast<size_t>(i) * 2] = l;
        session->stereo[static_cast<size_t>(i) * 2 + 1] = r;
    }
    env->ReleaseShortArrayElements(pcm, samples, JNI_ABORT);

    processAudioFramesLocked(session, session->stereo.data(), static_cast<size_t>(frame_count));
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeStartNetAudio(JNIEnv* env, jobject, jlong handle,
                                                        jint mode, jstring http_url, jint rtp_port,
                                                        jstring password)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    tefdeck::audio::NetAudioConfig cfg;
    cfg.mode = static_cast<tefdeck::audio::NetAudioMode>(
        std::clamp<int>(static_cast<int>(mode), 0, 3));
    cfg.http_url = jstringToUtf8(env, http_url);
    cfg.password = jstringToUtf8(env, password);
    cfg.rtp_port = static_cast<uint16_t>(std::clamp<int>(rtp_port > 0 ? rtp_port : 5004, 1, 65535));
    return session->net_audio.start(cfg) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeRequestStopNetAudio(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        session->net_audio.requestStop();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeStopNetAudio(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        session->net_audio.stop();
    }
}

extern "C" JNIEXPORT jint JNICALL
Java_io_tefdeck_app_NativeBridge_nativePumpNetAudio(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || !session->net_audio.isRunning()) {
        return 0;
    }
    std::vector<float> net_frames = session->net_audio.takeFrames();
    if (net_frames.size() < 2) {
        return 0;
    }
    const size_t frame_count = net_frames.size() / 2U;
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    processAudioFramesLocked(session, net_frames.data(), frame_count);
    return static_cast<jint>(frame_count);
}

extern "C" JNIEXPORT jint JNICALL
Java_io_tefdeck_app_NativeBridge_nativeReadMonitor(JNIEnv* env, jobject, jlong handle,
                                                       jshortArray out, jint frames)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || out == nullptr || frames <= 0) {
        return 0;
    }
    const jsize array_len = env->GetArrayLength(out);
    jint frame_count = frames;
    if (array_len < frame_count * 2) {
        frame_count = array_len / 2;
    }
    if (frame_count <= 0) {
        return 0;
    }
    const size_t samples = static_cast<size_t>(frame_count) * 2U;
    std::vector<float> rendered(samples, 0.0f);
    session->pipeline.renderMonitor(rendered.data(), static_cast<size_t>(frame_count));
    std::vector<jshort> pcm(samples);
    for (size_t i = 0; i < samples; ++i) {
        const float clamped = std::clamp(rendered[i], -1.0f, 1.0f);
        pcm[i] = static_cast<jshort>(std::lround(clamped * 32767.0f));
    }
    env->SetShortArrayRegion(out, 0, static_cast<jsize>(samples), pcm.data());
    return frame_count;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetMonitorEnabled(JNIEnv*, jobject, jlong handle,
                                                             jboolean enabled)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    session->pipeline.setMonitorEnabled(enabled == JNI_TRUE);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetMonitorVolume(JNIEnv*, jobject, jlong handle,
                                                            jfloat volume)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    session->pipeline.setMonitorVolume(volume);
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeClearDecoder(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        std::lock_guard<std::mutex> lock(session->audio_mutex);
        session->decoders.clearText();
        session->decode_logs.clear();
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeStartRecording(JNIEnv* env, jobject, jlong handle,
                                                          jstring path)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const std::string file_path = jstringToUtf8(env, path);
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    return session->recorder.start(file_path, 48000, 2, tefdeck::audio::RecordingFormat::Wav)
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeStartRecordingFormat(JNIEnv* env, jobject, jlong handle,
                                                                jstring path, jint format)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const std::string file_path = jstringToUtf8(env, path);
    const auto fmt = static_cast<tefdeck::audio::RecordingFormat>(
        std::clamp<int>(static_cast<int>(format), 0, 2));
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    return session->recorder.start(file_path, 48000, 2, fmt) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConfigureIq(
    JNIEnv*, jobject, jlong handle, jboolean enabled, jint mode, jdouble offset_hz,
    jdouble bandwidth_hz, jboolean swap_iq, jboolean dc_remove)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    tefdeck::dsp::IqDemodConfig cfg;
    cfg.enabled = (enabled == JNI_TRUE);
    cfg.mode = static_cast<tefdeck::dsp::IqDemodMode>(
        std::clamp<int>(static_cast<int>(mode), 0, 4));
    cfg.offset_hz = static_cast<double>(offset_hz);
    cfg.bandwidth_hz = static_cast<double>(bandwidth_hz);
    cfg.swap_iq = (swap_iq == JNI_TRUE);
    cfg.dc_remove = (dc_remove == JNI_TRUE);
    session->iq_demod.configure(cfg);
    session->pipeline.setMonitorBypassCapture(cfg.enabled);
    if (cfg.enabled) {
        session->signal_mode.store(static_cast<int>(tefdeck::engine::SignalMode::Iq40k));
    } else if (session->signal_mode.load() ==
               static_cast<int>(tefdeck::engine::SignalMode::Iq40k)) {
        session->signal_mode.store(static_cast<int>(tefdeck::engine::SignalMode::Audio));
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetSignalMode(JNIEnv*, jobject, jlong handle, jint mode)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const int clamped = std::clamp<int>(static_cast<int>(mode), 0, 2);
    const auto sm = static_cast<tefdeck::engine::SignalMode>(clamped);
    session->signal_mode.store(clamped);
    const bool iq_on = (sm == tefdeck::engine::SignalMode::Iq40k);
    session->iq_demod.setEnabled(iq_on);
    session->pipeline.setMonitorBypassCapture(iq_on);
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetSpectrumSelection(
    JNIEnv* env, jobject, jlong handle, jstring selection)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return;
    }
    tefdeck::engine::SpectrumSource parsed = tefdeck::engine::SpectrumSource::Auto;
    if (!tefdeck::engine::parseSpectrumSource(jstringToUtf8(env, selection), &parsed)) {
        parsed = tefdeck::engine::SpectrumSource::Auto;
    }
    session->spectrum_selection.store(static_cast<int>(parsed));
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    session->spectrum.clear();
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeClearSpectrum(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(session->audio_mutex);
        session->spectrum.clear();
    }
    {
        std::lock_guard<std::mutex> lock(session->iq_mutex);
        session->iq_spectrum.clear();
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeRequestExtIqStream(JNIEnv*, jobject, jlong handle,
                                                           jint blocks)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    std::optional<int> opt_blocks;
    if (blocks > 0) {
        opt_blocks = static_cast<int>(blocks);
    }
    return session->controller.requestExtIqStream(opt_blocks) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeRequestExtIqStop(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    return session->controller.requestExtIqStop() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_tefdeck_app_NativeBridge_nativeDspWaterfallNormData(JNIEnv* env, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return env->NewByteArray(0);
    }
    tefdeck::dsp::SpectrumSnapshot spec;
    {
        std::lock_guard<std::mutex> lock(session->iq_mutex);
        spec = session->iq_spectrum.spectrumSnapshot();
    }
    jbyteArray out = env->NewByteArray(static_cast<jsize>(spec.waterfall_norm.size()));
    if (out == nullptr) {
        return nullptr;
    }
    if (!spec.waterfall_norm.empty()) {
        env->SetByteArrayRegion(out, 0, static_cast<jsize>(spec.waterfall_norm.size()),
                                reinterpret_cast<const jbyte*>(spec.waterfall_norm.data()));
    }
    return out;
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetPlaneState(
    JNIEnv*, jobject, jlong handle, jint control_plane, jint data_plane, jboolean data_running)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return;
    }
    session->ui_control_plane.store(std::clamp<int>(static_cast<int>(control_plane), 0, 2));
    session->ui_data_plane.store(std::clamp<int>(static_cast<int>(data_plane), 0, 4));
    session->ui_data_running.store(data_running == JNI_TRUE);
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_tefdeck_app_NativeBridge_nativeDecoderQuickPresetsJson(JNIEnv* env, jobject,
                                                                  jint decoder_mode)
{
    try {
        static const tefdeck::decode::DecoderMode modes[] = {
            tefdeck::decode::DecoderMode::Off,
            tefdeck::decode::DecoderMode::CW,
            tefdeck::decode::DecoderMode::RTTY,
            tefdeck::decode::DecoderMode::PSK31,
            tefdeck::decode::DecoderMode::NAVTEX,
            tefdeck::decode::DecoderMode::WSPR,
            tefdeck::decode::DecoderMode::FT8,
            tefdeck::decode::DecoderMode::APRS,
            tefdeck::decode::DecoderMode::SSTV,
            tefdeck::decode::DecoderMode::WEFAX,
            tefdeck::decode::DecoderMode::DRM,
        };
        const int idx = std::clamp<int>(static_cast<int>(decoder_mode), 0, 10);
        const auto list = tefdeck::engine::decoderQuickPresetsFor(modes[idx]);
        json arr = json::array();
        for (const auto& p : list) {
            arr.push_back({
                {"id", p.id},
                {"decoder", static_cast<int>(p.decoder)},
                {"label_en", p.label_en},
                {"label_zh", p.label_zh},
                {"freq_khz", p.freq_khz},
                {"band", tefdeck::protocol::bandName(p.band)},
                {"demod", tefdeck::protocol::demodName(p.demod)},
                {"iq_mode", static_cast<int>(p.iq_mode)},
                {"iq_bw_hz", p.iq_bw_hz},
                {"prefer_disc_if", p.prefer_disc_if},
                {"note_en", p.note_en},
                {"note_zh", p.note_zh},
            });
        }
        return utf8ToJstring(env, arr.dump(-1, ' ', false, json::error_handler_t::replace));
    } catch (...) {
        return utf8ToJstring(env, "[]");
    }
}

extern "C" JNIEXPORT jint JNICALL
Java_io_tefdeck_app_NativeBridge_nativeApplyQuickPreset(JNIEnv* env, jobject, jlong handle,
                                                           jstring preset_id)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || preset_id == nullptr) {
        return -1;
    }
    const std::string target_id = jstringToUtf8(env, preset_id);
    const auto& all = tefdeck::engine::decoderQuickPresets();
    const tefdeck::engine::DecoderQuickPreset* found = nullptr;
    for (const auto& p : all) {
        if (target_id == p.id) {
            found = &p;
            break;
        }
    }
    if (found == nullptr) {
        return -1;
    }
    const auto st = session->controller.snapshot();
    const bool writable = st.connected && st.auth_role != tefdeck::engine::AuthRole::Guest;
    auto sm = static_cast<tefdeck::engine::SignalMode>(session->signal_mode.load());
    // Hold audio_mutex ONLY for local decoder / IQ state; release before serial/TCP I/O.
    {
        std::lock_guard<std::mutex> lock(session->audio_mutex);
        if (!tefdeck::engine::applyDecoderQuickPresetLocal(
                &session->iq_demod, &session->decoders, &sm, *found)) {
            return -1;
        }
    }
    session->signal_mode.store(static_cast<int>(sm));
    session->pipeline.setMonitorBypassCapture(sm == tefdeck::engine::SignalMode::Iq40k);
    tefdeck::engine::applyDecoderQuickPresetRadio(&session->controller, sm, *found, writable);
    return static_cast<jint>(found->decoder);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConfigureWefaxSlant(JNIEnv*, jobject, jlong handle,
                                                               jboolean auto_slant,
                                                               jdouble manual_slant_ppm)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const bool en = (auto_slant == JNI_TRUE);
    double raw_ppm = static_cast<double>(manual_slant_ppm);
    if (!std::isfinite(raw_ppm)) {
        raw_ppm = 0.0;
    }
    const double ppm = std::clamp(raw_ppm, -3500.0, 3500.0);
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    session->decoder_cfg.wefax_auto_slant = en;
    session->decoder_cfg.wefax_manual_slant_ppm = ppm;
    session->decoders.configureWefaxSlant(en, ppm);
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetHomeGrid(JNIEnv* env, jobject, jlong handle,
                                                       jstring grid)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    return session->radio_map.setHomeGrid(jstringToUtf8(env, grid)) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeClearRadioMap(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        session->radio_map.clear();
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_tefdeck_app_NativeBridge_nativeMapCoastlinesJson(JNIEnv* env, jobject)
{
    try {
        json arr = json::array();
        for (const auto& feat : tefdeck::engine::naturalCoastlines()) {
            json pts = json::array();
            for (size_t i = 0; i < feat.count; ++i) {
                pts.push_back({feat.points[i].lat, feat.points[i].lon});
            }
            arr.push_back({{"id", feat.id}, {"closed", feat.closed}, {"pts", std::move(pts)}});
        }
        return utf8ToJstring(env, arr.dump(-1, ' ', false, json::error_handler_t::replace));
    } catch (...) {
        return utf8ToJstring(env, "[]");
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_tefdeck_app_NativeBridge_nativeMapSnapshotJson(JNIEnv* env, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return utf8ToJstring(env, "{}");
    }
    try {
        const auto snap = session->radio_map.snapshot();
        json root;
        root["home_grid"] = snap.home_grid;
        root["home_lat"] = snap.home.lat;
        root["home_lon"] = snap.home.lon;
        root["has_home"] = snap.has_home;

        const int64_t now_sec = std::chrono::duration_cast<std::chrono::seconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count();
        const auto term = tefdeck::engine::computeSolarTerminator(now_sec, 48);
        root["subsolar_lat"] = term.subsolar_lat;
        json term_pts = json::array();
        for (const auto& p : term.curve) {
            term_pts.push_back({p.lat, p.lon});
        }
        root["terminator"] = std::move(term_pts);

        json contacts = json::array();
        for (const auto& c : snap.contacts) {
            contacts.push_back({
                {"mode", c.mode},
                {"callsign", c.callsign},
                {"grid", c.grid},
                {"dxcc_entity", c.dxcc_entity},
                {"lat", c.lat},
                {"lon", c.lon},
                {"distance_km", c.distance_km},
                {"bearing_deg", c.bearing_deg},
                {"snr_db", c.snr_db},
                {"summary", c.summary},
            });
        }
        root["contacts"] = std::move(contacts);

        json stations = json::array();
        for (const auto& st : snap.aprs_stations) {
            json trk = json::array();
            for (const auto& p : st.track) {
                trk.push_back({p.lat, p.lon});
            }
            json wx = {
                {"valid", st.weather.valid},
                {"has_temp_c", st.weather.has_temp_c},
                {"temp_c", st.weather.temp_c},
                {"has_humidity", st.weather.has_humidity},
                {"humidity", st.weather.humidity},
                {"has_pressure_hpa", st.weather.has_pressure_hpa},
                {"pressure_hpa", st.weather.pressure_hpa},
                {"has_wind_gust_kmh", st.weather.has_wind_gust_kmh},
                {"wind_gust_kmh", st.weather.wind_gust_kmh},
            };
            stations.push_back({
                {"callsign", st.callsign},
                {"grid", st.grid},
                {"dxcc_entity", st.dxcc_entity},
                {"lat", st.lat},
                {"lon", st.lon},
                {"distance_km", st.distance_km},
                {"bearing_deg", st.bearing_deg},
                {"comment", st.comment},
                {"weather", std::move(wx)},
                {"track", std::move(trk)},
            });
        }
        root["aprs_stations"] = std::move(stations);

        json msgs = json::array();
        for (const auto& m : snap.aprs_messages) {
            msgs.push_back({{"from", m.from}, {"to", m.to}, {"text", m.text}});
        }
        root["aprs_messages"] = std::move(msgs);
        return utf8ToJstring(env, root.dump(-1, ' ', false, json::error_handler_t::replace));
    } catch (...) {
        return utf8ToJstring(env, "{}");
    }
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetAlertConfig(JNIEnv* env, jobject, jlong handle,
                                                          jstring keywords_csv,
                                                          jboolean navtex_urgent)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return;
    }
    tefdeck::engine::DecodeAlertConfig cfg;
    cfg.keywords_csv = jstringToUtf8(env, keywords_csv);
    cfg.navtex_urgent_alert = (navtex_urgent == JNI_TRUE);
    session->decode_logs.setAlertConfig(cfg);
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetAutoSaveConfig(JNIEnv* env, jobject, jlong handle,
                                                             jboolean enabled, jint interval_sec,
                                                             jstring path, jint format)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return;
    }
    tefdeck::engine::AutoSaveConfig cfg;
    cfg.enabled = (enabled == JNI_TRUE);
    cfg.interval_sec = std::max(0, static_cast<int>(interval_sec));
    cfg.path = jstringToUtf8(env, path);
    cfg.format = static_cast<tefdeck::engine::DecodeExportFormat>(
        std::clamp<int>(static_cast<int>(format), 0, 2));
    session->decode_logs.setAutoSaveConfig(cfg);
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeExportDecodeLogs(JNIEnv* env, jobject, jlong handle,
                                                            jstring path, jint format)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return;
    }
    const auto fmt = static_cast<tefdeck::engine::DecodeExportFormat>(
        std::clamp<int>(static_cast<int>(format), 0, 2));
    session->decode_logs.enqueueExport(jstringToUtf8(env, path), fmt);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeStopRecording(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    std::lock_guard<std::mutex> lock(session->audio_mutex);
    return session->recorder.stop() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSnapshotJson(JNIEnv* env, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return utf8ToJstring(env, "{}");
    }
    try {
    auto state = session->controller.snapshot();
    auto spec = session->spectrum.snapshot();
    {
        auto blocks = session->controller.takeDspRingIqBlocks();
        if (!blocks.empty()) {
            std::lock_guard<std::mutex> lock(session->iq_mutex);
            for (const auto& block : blocks) {
                session->iq_spectrum.processBlock(block, block.arrival_ms);
            }
        }
    }
    const auto dsp_status = session->controller.dspRingIqStatus();
    tefdeck::dsp::DspRingIqSpectrumSnapshot dsp_spec;
    {
        std::lock_guard<std::mutex> lock(session->iq_mutex);
        dsp_spec = session->iq_spectrum.snapshot();
    }
    tefdeck::decode::DecoderStatus dec;
    std::string dec_text;
    AndroidSession::DecoderConfig cfg;
    bool recording = false;
    uint64_t recorded_frames = 0;
    {
        std::lock_guard<std::mutex> lock(session->audio_mutex);
        dec = session->decoders.status();
        dec_text = session->decoders.text();
        cfg = session->decoder_cfg;
        recording = session->recorder.isRecording();
        recorded_frames = session->recorder.framesWritten();
    }

    json root;
    root["connected"] = state.connected;
    root["session_ready"] = state.session_ready;
    root["transport_kind"] = tefdeck::engine::transportKindName(state.transport_kind);
    root["conn_phase"] = tefdeck::engine::connectionPhaseName(state.conn_phase);
    root["auth_role"] = tefdeck::engine::authRoleName(state.auth_role);
    root["endpoint_label"] = state.endpoint_label;
    root["active_profile_id"] = state.active_profile_id;
    root["online_auth"] = state.online_auth;
    root["online_guest"] = state.online_guest;
    root["rtt_ms"] = state.rtt_ms;
    root["last_rx_age_ms"] = state.last_rx_age_ms;
    root["stream_stalled"] = state.stream_stalled;
    root["auto_reconnect"] = state.auto_reconnect;
    root["reconnect_attempt"] = state.reconnect_attempt;
    root["reconnect_in_ms"] = state.reconnect_in_ms;
    root["last_error"] = state.last_error;
    root["mode"] = static_cast<int>(state.mode);
    root["mode_name"] = tefdeck::protocol::modeName(state.mode);
    root["band"] = static_cast<int>(state.band);
    root["band_name"] = tefdeck::protocol::bandName(state.band);
    root["demod"] = static_cast<int>(state.demod);
    root["demod_name"] = tefdeck::protocol::demodName(state.demod);
    root["raw_mode"] = tefdeck::protocol::rawModeName(state.raw_mode);
    root["disc_profile"] = tefdeck::protocol::discProfileName(state.disc_profile);
    root["iq_mode"] = state.iq_mode;
    root["iq_offset_hz"] = state.iq_offset_hz;
    root["iq_bw_khz"] = state.iq_bw_khz;
    root["freq_khz"] = state.freq_khz;
    root["freq_hz"] = state.freq_hz;
    root["step_khz"] = state.step_khz;
    root["step_hz"] = state.step_hz;
    root["fine_10hz"] = state.fine_10hz;
    root["volume"] = state.volume;
    root["am_filter"] = state.am_filter;
    root["fm_custom_bw_khz"] = state.fm_custom_bw_khz;
    root["no_mute_tuning"] = state.no_mute_tuning;
    root["sam_side"] = state.sam_side;
    root["polar_mode"] = state.polar_mode;
    root["fmsi_enabled"] = state.fmsi_enabled;
    root["auto_squelch"] = state.auto_squelch_enabled;
    root["dx_scan"] = state.dx_scan_enabled;
    root["scan_hold"] = state.scan_hold;
    // Auto-route host SignalMode when firmware explicitly reports a new baseband fmt
    // (real_if / real_disc -> DiscIf, complex_iq -> Iq40k, real_af -> Audio).
    const int cur_sig_fmt = static_cast<int>(state.sig_format);
    if (session->last_routed_sig_format.exchange(cur_sig_fmt) != cur_sig_fmt) {
        if (auto rec = tefdeck::engine::recommendedSignalModeForFormat(state.sig_format)) {
            session->signal_mode.store(static_cast<int>(*rec));
            const bool iq_on = (*rec == tefdeck::engine::SignalMode::Iq40k);
            session->iq_demod.setEnabled(iq_on);
            session->pipeline.setMonitorBypassCapture(iq_on);
        }
    }

    root["has_capabilities"] = state.has_capabilities;
    root["protocol_mode"] = tefdeck::protocol::protocolModeName(state.protocol_mode);
    root["last_error_code"] = state.last_error_code;
    root["last_error_detail"] = state.last_error_detail;
    root["has_info"] = state.has_info;
    root["last_diag"] = state.last_diag;
    root["cap_sig_bw_options"] = state.cap_sig_bw_options;
    root["cap_iq_modes_list"] = state.cap_iq_modes_list;
    root["cap_disc_profiles"] = state.cap_disc_profiles;
    root["cap_proto_version"] = state.cap_proto_version;
    root["board_id"] = state.board_id;
    root["rtc_chip"] = state.rtc_chip;
    root["chip_version"] = state.chip_version;
    root["chip_model"] = state.chip_model;
    root["firmware_version"] = state.firmware_version;
    root["cap_air"] = state.cap_air;
    root["cap_oirt"] = state.cap_oirt;
    root["cap_ssb"] = state.cap_ssb;
    root["cap_sam"] = state.cap_sam;
    root["cap_nfm"] = state.cap_nfm;
    root["cap_bands"] = state.cap_bands;
    root["cap_demods"] = state.cap_demods;
    root["cap_iq_supported"] = state.cap_iq_supported;
    root["cap_iq_complex_supported"] = state.cap_iq_complex_supported;
    root["cap_dsp_ring_iq_known"] = state.cap_dsp_ring_iq_known;
    root["cap_dsp_ring_iq"] = state.cap_dsp_ring_iq;
    root["cap_iq_draft_q"] = state.cap_iq_draft_q;
    root["cap_disc_supported"] = state.cap_disc_supported;
    root["cap_has_i2s"] = tefdeck::protocol::triStateName(state.cap_has_i2s);
    root["cap_fmsi"] = state.cap_fmsi;
    root["sig_format"] = tefdeck::protocol::signalFormatName(state.sig_format);
    root["sig_tap"] = state.sig_tap;
    std::string tcp_host;
    if (state.transport_kind == tefdeck::engine::TransportKind::XdrTcp &&
        !state.endpoint_label.empty()) {
        std::string parsed_h;
        uint16_t parsed_p = 7373;
        if (tefdeck::io::TcpTransport::parseEndpoint(state.endpoint_label, &parsed_h, &parsed_p,
                                                        7373)) {
            tcp_host = parsed_h;
        }
    }
    root["cap_net"] = {
        {"present", state.cap_has_net},
        {"http_port", state.cap_net_http_port},
        {"audio_http", state.cap_net_audio_http},
        {"audio_ws", state.cap_net_audio_ws},
        {"rtsp_port", state.cap_net_rtsp_port},
        {"rtp_push", state.cap_net_rtp_push},
        {"rtp_port", state.cap_net_rtp_port},
        {"rtp_fmt", state.cap_net_rtp_fmt},
        {"resolved_http_url",
         tcp_host.empty() ? std::string()
                          : tefdeck::engine::buildCompanionHttpAudioUrl(tcp_host, state)},
    };
    root["deemphasis"] = state.deemphasis;
    root["agc"] = state.agc;
    root["bandwidth"] = state.bandwidth;
    root["squelch"] = state.squelch;
    root["output_mode"] = state.output_mode;
    root["antenna"] = state.antenna;
    root["eq"] = state.eq_enabled;
    root["ims"] = state.ims_enabled;
    root["nr"] = state.nr_enabled;
    root["ssb_agc"] = state.ssb_agc;
    root["narrow_pitch"] = state.narrow_pitch_hz;
    root["ppm"] = state.calibration_ppm;
    root["stereo"] = tefdeck::protocol::stereoName(state.stereo);
    root["has_level"] = state.has_level;
    root["level_dbf"] = state.level_dbf;
    root["wam"] = state.wam;
    root["usn"] = state.usn;
    root["bw_khz"] = state.bw_khz;
    root["alignment"] = state.alignment;
    root["audio_level_dbfs"] = session->audio_level_dbfs.load();
    root["audio_frames"] = session->audio_frames.load();
    const auto monitor = session->pipeline.snapshot();
    root["monitor_enabled"] = session->pipeline.monitorEnabled();
    root["monitor_volume"] = session->pipeline.monitorVolume();
    root["monitor_rendered_frames"] = monitor.monitor_rendered_frames;
    root["monitor_muted_frames"] = monitor.monitor_muted_frames;
    root["monitor_dropped_frames"] = monitor.monitor_dropped_frames;
    root["capture_dropped_frames"] = monitor.dropped_frames;

    root["rds"] = {
        {"pi", state.rds.pi},
        {"pty", state.rds.pty},
        {"pty_label", state.rds.pty_label},
        {"ecc", state.rds.ecc},
        {"ecc_entity", state.rds.ecc_entity},
        {"ps", state.rds.ps},
        {"rt", state.rds.rt},
        {"tp", state.rds.tp},
        {"ta", state.rds.ta},
        {"ms", state.rds.ms},
        {"ct_valid", state.rds.ct_valid},
        {"ct_utc", state.rds.ct_utc},
        {"ct_local", state.rds.ct_local},
        {"ct_offset_min", state.rds.ct_offset_min},
        {"rtplus_active", state.rds.rtplus_active},
        {"rtplus_running", state.rds.rtplus_running},
        {"rtplus_title", state.rds.rtplus_title},
        {"rtplus_artist", state.rds.rtplus_artist},
        {"rtplus_album", state.rds.rtplus_album},
        {"rtplus_station", state.rds.rtplus_station},
        {"rtplus_programme", state.rds.rtplus_programme},
    };
    json af = json::array();
    for (uint8_t code : state.rds.af) {
        int khz = tefdeck::protocol::RdsDecoder::afToFreqKhz(code);
        af.push_back(khz > 0 ? khz : static_cast<int>(code));
    }
    root["rds"]["af"] = af;

    json points = json::array();
    for (const auto& pt : state.scan_points) {
        points.push_back({{"freq", pt.freq_khz}, {"level", pt.level}});
    }
    root["scan"] = {
        {"active", state.scan_active},
        {"repeat", state.scan_repeat},
        {"max_hold", state.scan_max_hold},
        {"from_khz", state.scan_from_khz},
        {"to_khz", state.scan_to_khz},
        {"step_khz", state.scan_step_khz},
        {"points", points},
    };

    const auto* decoder_preset = tefdeck::engine::findDecoderPreset(dec.mode);
    json decoder_config = {
        {"cw_tone_hz", cfg.cw_tone_hz},
        {"cw_wpm", cfg.cw_wpm},
        {"rtty_mark_hz", cfg.rtty_mark_hz},
        {"rtty_space_hz", cfg.rtty_space_hz},
        {"rtty_baud", cfg.rtty_baud},
        {"rtty_reverse", cfg.rtty_reverse},
        {"psk_tone_hz", cfg.psk_tone_hz},
        {"psk_auto_tone", cfg.psk_auto_tone},
        {"psk_afc", cfg.psk_afc},
        {"psk_invert", cfg.psk_invert},
        {"navtex_mark_hz", cfg.navtex_mark_hz},
        {"navtex_space_hz", cfg.navtex_space_hz},
        {"navtex_auto_tone", cfg.navtex_auto_tone},
        {"navtex_invert", cfg.navtex_invert},
        {"wefax_lpm", cfg.wefax_lpm},
        {"wefax_auto_slant", cfg.wefax_auto_slant},
        {"wefax_manual_slant_ppm", cfg.wefax_manual_slant_ppm},
    };
    root["decoder"] = {
        {"config", decoder_config},
        {"mode", tefdeck::decode::decoderModeId(dec.mode)},
        {"name", tefdeck::decode::decoderModeName(dec.mode)},
        {"running", dec.running},
        {"status", dec.status},
        {"wpm", dec.wpm},
        {"baud", dec.baud},
        {"text", dec_text},
        {"firmware_mode", state.decoder_mode},
        {"firmware_text", state.decoder_text},
        {"hint", decoder_preset != nullptr ? decoder_preset->hint : ""},
        {"requires_stereo", decoder_preset != nullptr && decoder_preset->requires_stereo},
        {"alert_count", session->decode_logs.alertCount()},
        {"last_alert", session->decode_logs.lastAlertSummary()},
        {"last_save_status", session->decode_logs.lastSaveStatus()},
    };

    json bins = json::array();
    const size_t bin_count = spec.bins_db.size();
    const size_t stride = std::max<size_t>(1, bin_count / 256);
    for (size_t i = 0; i < bin_count; i += stride) {
        bins.push_back(std::round(spec.bins_db[i] * 10.0f) / 10.0f);
    }
    root["spectrum"] = {
        {"fft_size", spec.fft_size},
        {"sample_rate", spec.sample_rate},
        {"iq_mode", spec.iq_mode},
        {"min_freq_hz", spec.min_freq_hz},
        {"max_freq_hz", spec.max_freq_hz},
        {"peak_db", spec.peak_db},
        {"peak_freq_hz", spec.peak_freq_hz},
        {"auto_min_db", std::round(spec.auto_min_db * 10.0f) / 10.0f},
        {"auto_max_db", std::round(spec.auto_max_db * 10.0f) / 10.0f},
        {"bins", bins},
    };
    json dsp_profile = json::array();
    for (uint8_t v : dsp_spec.spectrum.profile) {
        dsp_profile.push_back(static_cast<int>(v));
    }
    json dsp_gap = json::array();
    for (uint8_t g : dsp_spec.spectrum.waterfall_gap_flags) {
        dsp_gap.push_back(static_cast<int>(g));
    }
    root["dsp"] = {
        {"request_pending", dsp_status.request_pending},
        {"stream_active", dsp_status.stream_active},
        {"blocks_completed", dsp_status.stats.blocks_completed},
        {"last_error_code", dsp_status.last_error_code},
        {"last_error_detail", dsp_status.last_error_detail},
    };
    root["dsp_spectrum"] = {
        {"has_frame", dsp_spec.has_block},
        {"has_meta", dsp_spec.has_meta},
        {"dsp_ring_iq", dsp_spec.spectrum.dsp_ring_iq},
        {"data_rows", dsp_spec.data_rows},
        {"gap_rows", dsp_spec.gap_rows},
        {"blocks_analyzed", dsp_spec.blocks_analyzed},
        {"blocks_skipped", dsp_spec.blocks_skipped},
        {"center_hz", dsp_spec.spectrum.center_hz},
        {"inverted", dsp_spec.spectrum.inverted},
        {"sample_rate", dsp_spec.spectrum.sample_rate},
        {"fft_size", dsp_spec.spectrum.fft_size},
        {"fft_detail_size", dsp_spec.spectrum.fft_detail_size},
        {"fft_pairs", dsp_spec.spectrum.fft_pairs},
        {"profile_points", dsp_spec.spectrum.profile_points},
        {"profile_min_freq_hz", dsp_spec.spectrum.profile_min_freq_hz},
        {"profile_max_freq_hz", dsp_spec.spectrum.profile_max_freq_hz},
        {"peak_db", dsp_spec.spectrum.peak_db},
        {"peak_freq_hz", dsp_spec.spectrum.peak_freq_hz},
        {"display_peak_db", dsp_spec.spectrum.display_peak_db},
        {"peak_snr_db", dsp_spec.spectrum.peak_snr_db},
        {"noise_floor_db", dsp_spec.spectrum.noise_floor_db},
        {"waterfall_rows", dsp_spec.spectrum.waterfall_rows},
        {"profile", dsp_profile},
        {"gap_flags", dsp_gap},
    };
    const auto scope = session->spectrum.oscilloscopeSnapshot(
        session->scope_window_ms.load(), session->scope_gain.load(), 128);
    json scope_samples = json::array();
    for (float v : scope.samples) {
        scope_samples.push_back(std::round(v * 1000.0f) / 1000.0f);
    }
    root["oscilloscope"] = {
        {"triggered", scope.triggered},
        {"window_ms", scope.window_ms},
        {"gain", scope.gain},
        {"peak", std::round(scope.peak_amplitude * 1000.0f) / 1000.0f},
        {"rms", std::round(scope.rms_amplitude * 1000.0f) / 1000.0f},
        {"samples", scope_samples},
    };
    const auto iq_cfg_snap = session->iq_demod.config();
    const auto active_signal_mode =
        iq_cfg_snap.enabled
            ? tefdeck::engine::SignalMode::Iq40k
            : static_cast<tefdeck::engine::SignalMode>(
                  std::clamp<int>(session->signal_mode.load(), 0, 2));
    root["signal_mode"] = tefdeck::engine::signalModeKey(active_signal_mode);
    root["signal_mode_int"] = static_cast<int>(active_signal_mode);

    // 共享 core 单一真源的频谱自动路由决策（自动默认 + 手动锁定 + 不可用回退）。
    {
        const auto na_route = session->net_audio.status();
        tefdeck::engine::SpectrumRoutingInput rin;
        rin.band = state.band;
        rin.demod = state.demod;
        rin.has_direct_if_iq = tefdeck::engine::hostSupportsDirectIfIq(
            state.connected,
            state.protocol_mode == tefdeck::protocol::ProtocolMode::Extended,
            state.cap_iq_supported,
            state.cap_dsp_ring_iq_known,
            state.cap_dsp_ring_iq,
            state.transport_kind == tefdeck::engine::TransportKind::XdrTcp,
            state.demod);
        rin.has_usb_iq = tefdeck::engine::canRequestDspMemoryIq(state);
        rin.has_audio_fft = true;
        rin.has_audio_iq = false;
        rin.audio_stream_running = session->ui_data_running.load() || na_route.running ||
                                   na_route.connected;
        rin.selection = static_cast<tefdeck::engine::SpectrumSource>(
            std::clamp<int>(session->spectrum_selection.load(), 0, 4));
        const auto route = tefdeck::engine::resolveSpectrumRoute(rin);
        root["spectrum_route"] = {
            {"selection", tefdeck::engine::spectrumSourceKey(rin.selection)},
            {"effective_source", tefdeck::engine::spectrumSourceKey(route.effective_source)},
            {"is_auto", route.is_auto},
            {"allow_tap_to_tune", route.allow_tap_to_tune},
            {"needs_audio_playback", route.needs_audio_playback},
            {"fallback_reason", tefdeck::engine::spectrumFallbackReasonKey(route.fallback_reason)},
            {"uses_direct_if_iq", route.uses_direct_if_iq},
            {"uses_usb_iq", route.uses_usb_iq},
            {"has_direct_if_iq", rin.has_direct_if_iq},
            {"has_usb_iq", rin.has_usb_iq},
            {"has_audio_fft", rin.has_audio_fft},
        };
    }
    root["iq_sdr"] = {
        {"enabled", iq_cfg_snap.enabled},
        {"mode", static_cast<int>(iq_cfg_snap.mode)},
        {"mode_name", tefdeck::dsp::iqDemodModeName(iq_cfg_snap.mode)},
        {"offset_hz", iq_cfg_snap.offset_hz},
        {"bandwidth_hz", iq_cfg_snap.bandwidth_hz},
        {"swap_iq", iq_cfg_snap.swap_iq},
        {"dc_remove", iq_cfg_snap.dc_remove},
    };

    // Dual-plane routing advice evaluated by shared C++ SignalRoutingAdvisor.
    tefdeck::engine::RoutingContext rctx;
    rctx.control_connected = state.connected;
    if (state.connected) {
        rctx.control_plane = state.transport_kind == tefdeck::engine::TransportKind::XdrTcp
                                 ? tefdeck::engine::ControlPlane::XdrTcp
                                 : tefdeck::engine::ControlPlane::UsbSerial;
    } else {
        rctx.control_plane = static_cast<tefdeck::engine::ControlPlane>(
            std::clamp<int>(session->ui_control_plane.load(), 0, 2));
    }
    rctx.data_plane = static_cast<tefdeck::engine::DataPlane>(
        std::clamp<int>(session->ui_data_plane.load(), 0, 4));
    rctx.data_running = session->ui_data_running.load();
    rctx.signal_mode = active_signal_mode;
    rctx.active_decoder = dec.mode;
    rctx.cap_has_i2s = state.cap_has_i2s;
    rctx.tuner_band = state.band;
    rctx.tuner_demod = state.demod;
    rctx.tuner_raw_mode = state.raw_mode;
    rctx.iq_demod_mode = iq_cfg_snap.mode;
    rctx.iq_bandwidth_hz = iq_cfg_snap.bandwidth_hz;
    rctx.cap_ssb = state.cap_ssb;
    rctx.cap_iq_supported = state.cap_iq_supported;
    rctx.cap_iq_complex_supported = state.cap_iq_complex_supported;
    rctx.cap_disc_supported = state.cap_disc_supported;
    const auto advice = tefdeck::engine::SignalRoutingAdvisor::evaluate(rctx);
    root["routing"] = {
        {"flow_chain_en", advice.flow_chain_en},
        {"flow_chain_zh", advice.flow_chain_zh},
        {"severity", tefdeck::engine::hintSeverityKey(advice.severity)},
        {"hint_key", advice.hint_key},
        {"hint_en", advice.hint_en},
        {"hint_zh", advice.hint_zh},
        {"action", tefdeck::engine::hintActionKey(advice.action)},
        {"action_label_en", advice.action_label_en},
        {"action_label_zh", advice.action_label_zh},
    };

    json logs = json::array();
    auto entries = session->controller.logs();
    const size_t start = entries.size() > 80 ? entries.size() - 80 : 0;
    for (size_t i = start; i < entries.size(); ++i) {
        logs.push_back({{"kind", static_cast<int>(entries[i].kind)}, {"text", entries[i].text}});
    }
    const auto na = session->net_audio.status();
    root["net_audio"] = {
        {"mode", tefdeck::audio::netAudioModeName(na.mode)},
        {"running", na.running},
        {"connected", na.connected},
        {"packets_received", na.packets_received},
        {"packets_lost", na.packets_lost},
        {"buffered_frames", na.buffered_frames},
        {"endpoint", na.endpoint},
        {"last_error", na.last_error},
    };
    root["logs"] = logs;
    root["recording"] = recording;
    root["recorded_frames"] = recorded_frames;

    // Protocol-driven bandwidth options and quick-tune presets (single source of truth).
    json bw_opts = json::array();
    for (const auto& opt : tefdeck::protocol::bandwidthOptionsForDemod(state.demod)) {
        bw_opts.push_back({{"value", opt.value}, {"label", opt.label}});
    }
    root["bandwidth_options"] = bw_opts;

    json qpresets = json::array();
    for (const auto& qp : tefdeck::engine::quickTunePresets(state.band)) {
        qpresets.push_back({{"label", qp.label}, {"freq_khz", qp.freq_khz}});
    }
    root["quick_presets"] = qpresets;

    {
        std::lock_guard<std::mutex> lock(session->store_mutex);
        json favs = json::array();
        for (const auto& fav : session->favorites.items()) {
            favs.push_back({
                {"id", fav.id},
                {"name", fav.name},
                {"category", fav.category},
                {"freq_khz", fav.freq_khz},
                {"demod", tefdeck::protocol::demodAtom(fav.demod)},
                {"bandwidth", fav.bandwidth},
            });
        }
        root["favorites"] = favs;

        json srvs = json::array();
        for (const auto& srv : session->servers.profiles()) {
            srvs.push_back({
                {"id", srv.id},
                {"name", srv.name},
                {"host", srv.host},
                {"port", srv.port},
                {"has_password", !srv.password.empty()},
                {"guest_only", srv.guest_only},
                {"auto_reconnect", srv.auto_reconnect},
                {"note", srv.note},
                {"audio_mode", srv.audio_mode},
                {"audio_stream_url", srv.audio_stream_url},
                {"rtp_port", srv.rtp_port},
                {"last_rtt_ms", srv.last_rtt_ms},
                {"last_connected_ms", srv.last_connected_ms},
            });
        }
        root["servers"] = srvs;
    }

    return utf8ToJstring(env, root.dump(-1, ' ', false, json::error_handler_t::replace));
    } catch (...) {
        return utf8ToJstring(env, "{}");
    }
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetScanMaxHold(JNIEnv*, jobject, jlong handle,
                                                         jboolean enabled)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        session->controller.setScanMaxHold(enabled == JNI_TRUE);
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeStartScan(JNIEnv*, jobject, jlong handle,
                                                     jint from_khz, jint to_khz, jint step_khz,
                                                     jint bw_hz, jboolean repeat)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    return session->controller.startScan(static_cast<uint32_t>(from_khz),
                                         static_cast<uint32_t>(to_khz),
                                         static_cast<uint32_t>(step_khz), bw_hz,
                                         repeat == JNI_TRUE)
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeStopScan(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.stopScan() ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeClearScanData(JNIEnv*, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        session->controller.clearScanData();
    }
}

extern "C" JNIEXPORT void JNICALL
Java_io_tefdeck_app_NativeBridge_nativeConfigureOscilloscope(JNIEnv*, jobject, jlong handle,
                                                                jfloat window_ms, jfloat gain)
{
    AndroidSession* session = sessionFrom(handle);
    if (session != nullptr) {
        const float raw_ms = static_cast<float>(window_ms);
        const float raw_gain = static_cast<float>(gain);
        const float safe_ms = std::isfinite(raw_ms) ? std::clamp(raw_ms, 2.0f, 100.0f) : 20.0f;
        const float safe_gain = std::isfinite(raw_gain) ? std::clamp(raw_gain, 0.5f, 16.0f) : 1.0f;
        session->scope_window_ms.store(safe_ms);
        session->scope_gain.store(safe_gain);
    }
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetVolume(JNIEnv*, jobject, jlong handle, jint v)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.setVolume(v) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetBandwidth(JNIEnv*, jobject, jlong handle, jint v)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.setBandwidthSmart(v) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetStepHz(JNIEnv*, jobject, jlong handle, jint hz)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || hz < 0) {
        return JNI_FALSE;
    }
    const uint32_t u_hz = static_cast<uint32_t>(hz);
    if (!tefdeck::engine::isSupportedExtStepHz(u_hz)) {
        // Keep standard band step local without sending values rejected by firmware.
        return JNI_TRUE;
    }
    return session->controller.setExtStep(u_hz) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeAddFavorite(JNIEnv* env, jobject, jlong handle,
                                                      jstring name, jint freq_khz, jstring demod,
                                                      jint bandwidth)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || freq_khz <= 0) {
        return JNI_FALSE;
    }
    tefdeck::engine::FavoriteItem item;
    item.name = jstringToUtf8(env, name);
    item.freq_khz = static_cast<uint32_t>(freq_khz);
    item.category = freq_khz >= 64000 ? "broadcast" : "ham";
    tefdeck::protocol::Demod d = tefdeck::protocol::Demod::WFM;
    if (tefdeck::protocol::parseDemod(jstringToUtf8(env, demod), &d)) {
        item.demod = d;
    }
    item.bandwidth = std::max(0, bandwidth);
    std::lock_guard<std::mutex> lock(session->store_mutex);
    if (!session->favorites.addItem(item)) {
        return JNI_FALSE;
    }
    if (!session->storage_dir.empty()) {
        session->favorites.save(session->storage_dir + "/tefdeck-favorites.json");
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeRemoveFavorite(JNIEnv* env, jobject, jlong handle,
                                                         jstring id)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    std::lock_guard<std::mutex> lock(session->store_mutex);
    if (!session->favorites.removeItem(jstringToUtf8(env, id))) {
        return JNI_FALSE;
    }
    if (!session->storage_dir.empty()) {
        session->favorites.save(session->storage_dir + "/tefdeck-favorites.json");
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSaveServerProfile(
    JNIEnv* env, jobject, jlong handle, jstring id, jstring name, jstring host, jint port,
    jboolean guest_only, jboolean auto_reconnect, jstring note, jstring audio_mode,
    jstring audio_url, jint rtp_port)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return utf8ToJstring(env, "");
    }
    tefdeck::engine::ServerProfile p;
    p.id = jstringToUtf8(env, id);
    p.name = jstringToUtf8(env, name);
    p.host = jstringToUtf8(env, host);
    p.port = static_cast<uint16_t>(std::clamp<int>(port > 0 ? port : 7373, 1, 65535));
    // Android keeps XDR TCP passwords in Android Keystore, never in plain JSON.
    p.password.clear();
    p.guest_only = (guest_only == JNI_TRUE);
    p.auto_reconnect = (auto_reconnect == JNI_TRUE);
    p.note = jstringToUtf8(env, note);
    p.audio_mode = jstringToUtf8(env, audio_mode);
    p.audio_stream_url = jstringToUtf8(env, audio_url);
    p.rtp_port = static_cast<uint16_t>(std::clamp<int>(rtp_port > 0 ? rtp_port : 5004, 1, 65535));

    std::lock_guard<std::mutex> lock(session->store_mutex);
    std::string out_id = p.id;
    bool ok = p.id.empty() ? session->servers.addProfile(p, &out_id)
                           : session->servers.updateProfile(p);
    if (!ok) {
        return utf8ToJstring(env, "");
    }
    if (!session->storage_dir.empty()) {
        session->servers.save(session->storage_dir + "/tefdeck-servers.json", false);
    }
    return utf8ToJstring(env, out_id);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeRemoveServerProfile(JNIEnv* env, jobject, jlong handle,
                                                              jstring id)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    std::lock_guard<std::mutex> lock(session->store_mutex);
    if (!session->servers.removeProfile(jstringToUtf8(env, id))) {
        return JNI_FALSE;
    }
    if (!session->storage_dir.empty()) {
        session->servers.save(session->storage_dir + "/tefdeck-servers.json", false);
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeTouchServerProfile(JNIEnv* env, jobject, jlong handle,
                                                             jstring id, jint rtt_ms)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const std::string profile_id = jstringToUtf8(env, id);
    if (profile_id.empty()) {
        return JNI_FALSE;
    }
    std::lock_guard<std::mutex> lock(session->store_mutex);
    if (!session->servers.touchConnected(profile_id, static_cast<int>(rtt_ms))) {
        return JNI_FALSE;
    }
    if (!session->storage_dir.empty()) {
        session->servers.save(session->storage_dir + "/tefdeck-servers.json", false);
    }
    return JNI_TRUE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetBandName(JNIEnv* env, jobject, jlong handle,
                                                       jstring name)
{
    AndroidSession* session = sessionFrom(handle);
    tefdeck::protocol::Band band = tefdeck::protocol::Band::FM;
    if (session == nullptr || !tefdeck::protocol::parseBand(jstringToUtf8(env, name), &band)) {
        return JNI_FALSE;
    }
    return session->controller.setBandSmart(band) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetDemodName(JNIEnv* env, jobject, jlong handle,
                                                        jstring name)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    const std::string value = jstringToUtf8(env, name);
    if (value == "disc") {
        const auto st = session->controller.snapshot();
        auto prof = tefdeck::protocol::DiscProfile::Fm28;
        bool found_fm28 = false;
        std::optional<tefdeck::protocol::DiscProfile> first_valid;
        for (const std::string& tok : st.cap_disc_profiles) {
            tefdeck::protocol::DiscProfile parsed = tefdeck::protocol::DiscProfile::Off;
            if (tefdeck::protocol::parseDiscProfile(tok, &parsed) &&
                parsed != tefdeck::protocol::DiscProfile::Off &&
                parsed != tefdeck::protocol::DiscProfile::Auto) {
                if (!first_valid.has_value()) first_valid = parsed;
                if (parsed == tefdeck::protocol::DiscProfile::Fm28) {
                    found_fm28 = true;
                    break;
                }
            }
        }
        if (!found_fm28 && first_valid.has_value()) {
            prof = *first_valid;
        }
        return session->controller.enterSigDisc(prof) ? JNI_TRUE : JNI_FALSE;
    }
    if (value == "iq") {
        const auto st = session->controller.snapshot();
        std::optional<int> bw_opt;
        if (!st.cap_sig_bw_options.empty()) {
            bw_opt = *std::max_element(st.cap_sig_bw_options.begin(),
                                       st.cap_sig_bw_options.end());
        }
        if (st.cap_iq_complex_supported && !st.cap_iq_modes_list.empty()) {
            return session->controller.enterSigIq(st.cap_iq_modes_list.front(), bw_opt)
                       ? JNI_TRUE
                       : JNI_FALSE;
        }
        return session->controller.enterSigIf(bw_opt) ? JNI_TRUE : JNI_FALSE;
    }
    tefdeck::protocol::Demod demod = tefdeck::protocol::Demod::WFM;
    if (!tefdeck::protocol::parseDemod(value, &demod)) {
        return JNI_FALSE;
    }
    return session->controller.setDemodSmart(demod) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeTuneHz(JNIEnv*, jobject, jlong handle, jint hz)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || hz <= 0) {
        return JNI_FALSE;
    }
    return session->controller.tuneSmartHz(static_cast<uint32_t>(hz)) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSeek(JNIEnv*, jobject, jlong handle, jint direction)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr || (direction != 1 && direction != 2)) {
        return JNI_FALSE;
    }
    return session->controller.seek(direction) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetDeemphasis(JNIEnv*, jobject, jlong handle, jint v)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.setDeemphasis(v) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetAgc(JNIEnv*, jobject, jlong handle, jint v)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.setAgc(v) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetOutputMode(JNIEnv*, jobject, jlong handle, jint v)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.setOutputMode(v) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetSquelch(JNIEnv*, jobject, jlong handle, jint v)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.setSquelch(v) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetAntenna(JNIEnv*, jobject, jlong handle, jint v)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.setAntenna(v) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetEqIms(JNIEnv*, jobject, jlong handle,
                                                   jboolean eq, jboolean ims, jboolean nr)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return JNI_FALSE;
    }
    return session->controller.setEqIms(eq == JNI_TRUE, ims == JNI_TRUE, nr == JNI_TRUE)
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_io_tefdeck_app_NativeBridge_nativeSetSsbAgc(JNIEnv*, jobject, jlong handle, jboolean fast)
{
    AndroidSession* session = sessionFrom(handle);
    return session != nullptr && session->controller.setSsbAgcSmart(fast == JNI_TRUE)
               ? JNI_TRUE
               : JNI_FALSE;
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_tefdeck_app_NativeBridge_nativeLogsText(JNIEnv* env, jobject, jlong handle)
{
    AndroidSession* session = sessionFrom(handle);
    if (session == nullptr) {
        return utf8ToJstring(env, "");
    }
    std::string out;
    auto entries = session->controller.logs();
    for (const auto& entry : entries) {
        const char* prefix = "SYS";
        switch (entry.kind) {
        case tefdeck::engine::LogEntry::Kind::Tx: prefix = "TX"; break;
        case tefdeck::engine::LogEntry::Kind::Rx: prefix = "RX"; break;
        case tefdeck::engine::LogEntry::Kind::Error: prefix = "ERR"; break;
        default: break;
        }
        out += '[';
        out += prefix;
        out += "] ";
        out += entry.text;
        out += '\n';
    }
    return utf8ToJstring(env, out);
}
