#include "app.h"

#include "tefconsole/io/transport.h"
#include "tefconsole/protocol/protocol.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"

#include <SDL_opengl.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace tefconsole::app {
namespace {

constexpr int kHistoryPoints = 360;
constexpr int kMaxDecoderModes = 10;

decode::DecoderMode decoderModeAt(int index)
{
    switch (index) {
    case 0: return decode::DecoderMode::Off;
    case 1: return decode::DecoderMode::CW;
    case 2: return decode::DecoderMode::RTTY;
    case 3: return decode::DecoderMode::PSK31;
    case 4: return decode::DecoderMode::NAVTEX;
    case 5: return decode::DecoderMode::WSPR;
    case 6: return decode::DecoderMode::FT8;
    case 7: return decode::DecoderMode::APRS;
    case 8: return decode::DecoderMode::SSTV;
    case 9: return decode::DecoderMode::WEFAX;
    default: return decode::DecoderMode::Off;
    }
}

int decoderModeIndex(decode::DecoderMode mode)
{
    for (int i = 0; i < kMaxDecoderModes; ++i) {
        if (decoderModeAt(i) == mode) {
            return i;
        }
    }
    return 0;
}

void applyDarkTheme()
{
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.WindowPadding = ImVec2(10, 8);
    style.FramePadding = ImVec2(7, 4);
    style.ItemSpacing = ImVec2(7, 5);
    style.Colors[ImGuiCol_WindowBg] = ImVec4(0.055f, 0.075f, 0.090f, 1.00f);
    style.Colors[ImGuiCol_ChildBg] = ImVec4(0.075f, 0.100f, 0.120f, 1.00f);
    style.Colors[ImGuiCol_PopupBg] = ImVec4(0.060f, 0.082f, 0.100f, 0.98f);
    style.Colors[ImGuiCol_Border] = ImVec4(0.180f, 0.230f, 0.270f, 1.00f);
    style.Colors[ImGuiCol_FrameBg] = ImVec4(0.105f, 0.135f, 0.160f, 1.00f);
    style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.140f, 0.180f, 0.215f, 1.00f);
    style.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.160f, 0.215f, 0.260f, 1.00f);
    style.Colors[ImGuiCol_TitleBg] = ImVec4(0.055f, 0.075f, 0.090f, 1.00f);
    style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.075f, 0.105f, 0.130f, 1.00f);
    style.Colors[ImGuiCol_Header] = ImVec4(0.140f, 0.260f, 0.380f, 0.70f);
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.180f, 0.340f, 0.500f, 0.80f);
    style.Colors[ImGuiCol_HeaderActive] = ImVec4(0.200f, 0.380f, 0.560f, 0.90f);
    style.Colors[ImGuiCol_Button] = ImVec4(0.150f, 0.320f, 0.500f, 1.00f);
    style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.190f, 0.400f, 0.620f, 1.00f);
    style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.120f, 0.270f, 0.430f, 1.00f);
    style.Colors[ImGuiCol_CheckMark] = ImVec4(0.250f, 0.800f, 0.620f, 1.00f);
    style.Colors[ImGuiCol_SliderGrab] = ImVec4(0.290f, 0.560f, 0.860f, 1.00f);
    style.Colors[ImGuiCol_Text] = ImVec4(0.930f, 0.950f, 0.970f, 1.00f);
    style.Colors[ImGuiCol_TextDisabled] = ImVec4(0.500f, 0.560f, 0.610f, 1.00f);
}

float levelToNorm(float v, float min_v, float max_v)
{
    if (max_v <= min_v) {
        return 0.0f;
    }
    return std::clamp((v - min_v) / (max_v - min_v), 0.0f, 1.0f);
}

ImU32 heatColor(float db, float min_db, float max_db)
{
    const float t = levelToNorm(db, min_db, max_db);
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    if (t < 0.33f) {
        b = t / 0.33f;
        g = 0.35f * b;
    } else if (t < 0.66f) {
        const float u = (t - 0.33f) / 0.33f;
        g = 0.35f + 0.65f * u;
        b = 1.0f - u;
    } else {
        const float u = (t - 0.66f) / 0.34f;
        r = u;
        g = 1.0f;
        b = u * 0.5f;
    }
    return IM_COL32(static_cast<int>(r * 255), static_cast<int>(g * 255),
                    static_cast<int>(b * 255), 255);
}

} // namespace

DesktopApp::DesktopApp()
{
}

DesktopApp::~DesktopApp()
{
    shutdown();
}

bool DesktopApp::init(const char* title, int width, int height)
{
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_TIMER) != 0) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_FORWARD_COMPATIBLE_FLAG);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);

    window_ = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               width, height,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (window_ == nullptr) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return false;
    }
    gl_context_ = SDL_GL_CreateContext(window_);
    if (gl_context_ == nullptr) {
        std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(window_, gl_context_);
    SDL_GL_SetSwapInterval(1);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    applyDarkTheme();
    ImGui_ImplSDL2_InitForOpenGL(window_, gl_context_);
    ImGui_ImplOpenGL3_Init("#version 150");

    refreshDevices();
    ports_ = io::listSerialPorts();
    if (!ports_.empty()) {
        port_index_ = 0;
        std::snprintf(port_input_, sizeof(port_input_), "%s", ports_[0].c_str());
    } else {
        std::snprintf(port_input_, sizeof(port_input_), "%s", "/dev/cu.usbmodem0001");
    }

    auto snap = engine_.radio().snapshot();
    freq_khz_ = static_cast<int>(snap.freq_khz);
    last_snapshot_freq_ = freq_khz_;
    has_last_snapshot_freq_ = true;
    volume_ = snap.volume;
    deemphasis_ = snap.deemphasis;
    agc_ = snap.agc;
    output_mode_ = snap.output_mode;
    antenna_ = snap.antenna;
    squelch_ = snap.squelch;
    narrow_pitch_ = snap.narrow_pitch_hz;
    eq_ = snap.eq_enabled;
    ims_ = snap.ims_enabled;
    nr_ = snap.nr_enabled;
    bandwidth_value_ = snap.bandwidth;
    return true;
}

void DesktopApp::shutdown()
{
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplOpenGL3_Shutdown();
        ImGui_ImplSDL2_Shutdown();
        ImGui::DestroyContext();
    }
    if (gl_context_ != nullptr) {
        SDL_GL_DeleteContext(gl_context_);
        gl_context_ = nullptr;
    }
    if (window_ != nullptr) {
        SDL_DestroyWindow(window_);
        window_ = nullptr;
    }
    if (SDL_WasInit(SDL_INIT_VIDEO) != 0) {
        SDL_Quit();
    }
}

void DesktopApp::refreshDevices()
{
    inputs_ = engine_.audio().listInputDevices();
    outputs_ = engine_.audio().listOutputDevices();
    input_index_ = std::clamp(input_index_, 0, static_cast<int>(inputs_.size()) - 1);
    output_index_ = std::clamp(output_index_, 0, static_cast<int>(outputs_.size()) - 1);
}

void DesktopApp::applyHandshakeDefaults()
{
    auto& radio = engine_.radio();
    radio.setMode(radio_.mode);
    radio.tune(static_cast<uint32_t>(freq_khz_),
               fine_enabled_ ? std::optional<int>(fine_10hz_) : std::nullopt);
    radio.setVolume(volume_);
    radio.setDeemphasis(deemphasis_);
    radio.setAgc(agc_);
    radio.setOutputMode(output_mode_);
    radio.setAntenna(antenna_);
    radio.setSquelch(squelch_);
    radio.setNarrowPitch(narrow_pitch_);
    radio.setCalibrationPpm(ppm_);
    radio.setQualityInterval(quality_interval_ms_);
    radio.setEqIms(eq_, ims_, nr_);
    radio.setSsbAgc(ssb_agc_fast_);
    radio.setBandwidth(bandwidth_value_);
}

void DesktopApp::pollEngine()
{
    engine_.poll();
    radio_ = engine_.radio().snapshot();

    if (radio_.has_level) {
        signal_history_.push_back(static_cast<float>(radio_.level_dbf));
        while (signal_history_.size() > kHistoryPoints) {
            signal_history_.pop_front();
        }
    }
    audio_history_.push_back(engine_.audioLevelDbfs());
    while (audio_history_.size() > kHistoryPoints) {
        audio_history_.pop_front();
    }

    if (has_last_snapshot_freq_ && static_cast<int>(radio_.freq_khz) != last_snapshot_freq_) {
        freq_khz_ = static_cast<int>(radio_.freq_khz);
        last_snapshot_freq_ = freq_khz_;
        has_last_snapshot_freq_ = true;
    } else if (!has_last_snapshot_freq_) {
        freq_khz_ = static_cast<int>(radio_.freq_khz);
        last_snapshot_freq_ = freq_khz_;
        has_last_snapshot_freq_ = true;
    }
    if (radio_.mode != static_cast<protocol::TunerMode>(last_mode_for_options_)) {
        last_mode_for_options_ = static_cast<int>(radio_.mode);
        auto options = protocol::bandwidthOptions(radio_.mode);
        bandwidth_index_ = 0;
        for (int i = 0; i < static_cast<int>(options.size()); ++i) {
            if (options[static_cast<size_t>(i)].value == radio_.bandwidth) {
                bandwidth_index_ = i;
                break;
            }
        }
    }

    if (radio_.session_ready && !was_session_ready_) {
        applyHandshakeDefaults();
    }
    was_session_ready_ = radio_.session_ready;
    was_connected_ = radio_.connected;
}

void DesktopApp::drawToolbar()
{
    ImGui::BeginChild("toolbar", ImVec2(0, 46), ImGuiChildFlags_Border);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Port");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(250);
    if (ports_.empty()) {
        ImGui::InputText("##port", port_input_, sizeof(port_input_));
    } else {
        ImGui::Combo("##port", &port_index_, [](void* data, int idx) {
            auto* list = static_cast<std::vector<std::string>*>(data);
            return idx >= 0 && idx < static_cast<int>(list->size())
                       ? (*list)[static_cast<size_t>(idx)].c_str()
                       : "";
        }, &ports_, static_cast<int>(ports_.size()));
        std::snprintf(port_input_, sizeof(port_input_), "%s",
                      ports_[static_cast<size_t>(port_index_)].c_str());
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    ImGui::InputInt("##baud", &baud_, 0, 0);
    ImGui::SameLine();
    if (ImGui::Button("Refresh")) {
        ports_ = io::listSerialPorts();
        if (!ports_.empty()) {
            port_index_ = std::clamp(port_index_, 0, static_cast<int>(ports_.size()) - 1);
        }
    }
    ImGui::SameLine();
    if (!radio_.connected) {
        if (ImGui::Button("Connect")) {
            std::string err;
            if (!engine_.radio().connect(port_input_, baud_)) {
                status_message_ = "Connect failed: " + engine_.radio().lastError();
            } else {
                status_message_.clear();
            }
        }
    } else {
        if (ImGui::Button("Disconnect")) {
            engine_.radio().disconnect();
        }
    }
    ImGui::SameLine();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 pos = ImGui::GetCursorScreenPos();
    dl->AddCircleFilled(ImVec2(pos.x + 7, pos.y + ImGui::GetTextLineHeight() * 0.5f), 5.0f,
                        radio_.session_ready ? IM_COL32(58, 210, 159, 255)
                                             : (radio_.connected ? IM_COL32(241, 196, 15, 255)
                                                                 : IM_COL32(231, 76, 60, 255)));
    ImGui::Dummy(ImVec2(16, ImGui::GetTextLineHeight()));
    ImGui::SameLine();
    if (radio_.session_ready) {
        ImGui::Text("Connected  %s  %s", protocol::modeName(radio_.mode),
                    protocol::stereoName(radio_.stereo));
    } else if (radio_.connected) {
        ImGui::TextUnformatted("Connected (waiting for OK)");
    } else {
        ImGui::TextUnformatted("Disconnected");
    }
    ImGui::EndChild();
}

void DesktopApp::drawLevelLine(const std::deque<float>& values, float min_v, float max_v,
                               const char* id, float height, unsigned int color)
{
    ImVec2 size(ImGui::GetContentRegionAvail().x, height);
    if (size.x < 10.0f) {
        return;
    }
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 bg = IM_COL32(12, 16, 20, 255);
    const ImU32 grid = IM_COL32(40, 48, 56, 180);
    dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), bg, 4.0f);
    dl->AddRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), grid, 4.0f);
    for (int i = 1; i < 4; ++i) {
        float y = p0.y + size.y * static_cast<float>(i) / 4.0f;
        dl->AddLine(ImVec2(p0.x, y), ImVec2(p0.x + size.x, y), grid);
    }
    if (values.size() < 2) {
        dl->AddText(ImVec2(p0.x + 8, p0.y + 6), IM_COL32(110, 122, 134, 255), id);
        return;
    }
    const size_t count = values.size();
    for (size_t i = 1; i < count; ++i) {
        float x0 = p0.x + size.x * static_cast<float>(i - 1) / static_cast<float>(count - 1);
        float x1 = p0.x + size.x * static_cast<float>(i) / static_cast<float>(count - 1);
        float y0 = p0.y + size.y * (1.0f - levelToNorm(values[i - 1], min_v, max_v));
        float y1 = p0.y + size.y * (1.0f - levelToNorm(values[i], min_v, max_v));
        dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), color, 1.6f);
    }
}

void DesktopApp::drawTunerPanel()
{
    auto& radio = engine_.radio();
    ImGui::SeparatorText("Tuner");

    ImGui::TextUnformatted("Mode");
    const protocol::TunerMode modes[] = {
        protocol::TunerMode::FM, protocol::TunerMode::AM, protocol::TunerMode::USB,
        protocol::TunerMode::LSB, protocol::TunerMode::NFM, protocol::TunerMode::SAM,
    };
    for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i) {
        if (i > 0 && i % 3 != 0) {
            ImGui::SameLine();
        }
        bool active = radio_.mode == modes[i];
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.42f, 0.66f, 1.0f));
        }
        if (ImGui::Button(protocol::modeShortName(modes[i]), ImVec2(92, 0))) {
            radio.setMode(modes[i]);
            bandwidth_value_ = 0;
            bandwidth_index_ = 0;
        }
        if (active) {
            ImGui::PopStyleColor();
        }
    }

    ImGui::Spacing();
    ImGui::SetNextItemWidth(130);
    if (ImGui::InputInt("kHz", &freq_khz_, protocol::defaultStepKhz(radio_.mode), 100)) {
        freq_khz_ = std::max(1, freq_khz_);
    }
    ImGui::SameLine();
    int step = static_cast<int>(radio_.step_khz > 0 ? radio_.step_khz : 1);
    if (ImGui::Button("-", ImVec2(32, 0))) {
        freq_khz_ = std::max(1, freq_khz_ - std::max(1, step));
        radio.tune(static_cast<uint32_t>(freq_khz_), fine_enabled_ ? std::optional<int>(fine_10hz_) : std::nullopt);
    }
    ImGui::SameLine();
    if (ImGui::Button("+", ImVec2(32, 0))) {
        freq_khz_ += std::max(1, step);
        radio.tune(static_cast<uint32_t>(freq_khz_), fine_enabled_ ? std::optional<int>(fine_10hz_) : std::nullopt);
    }
    ImGui::SameLine();
    if (ImGui::Button("Tune", ImVec2(64, 0))) {
        last_snapshot_freq_ = freq_khz_;
        radio.tune(static_cast<uint32_t>(freq_khz_), fine_enabled_ ? std::optional<int>(fine_10hz_) : std::nullopt);
    }

    ImGui::Text("Display: %.3f MHz / %u kHz", static_cast<double>(freq_khz_) / 1000.0,
                static_cast<unsigned>(freq_khz_));
    if (protocol::fineTuneSupported(radio_.mode, static_cast<uint32_t>(freq_khz_))) {
        ImGui::Checkbox("Fine 10 Hz", &fine_enabled_);
        if (fine_enabled_) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(90);
            if (ImGui::InputInt("##fine", &fine_10hz_, 1, 10)) {
                fine_10hz_ = std::clamp(fine_10hz_, 0, 99);
            }
            if (ImGui::Button("Apply Fine")) {
                radio.setFine(fine_10hz_);
            }
        }
    } else {
        fine_enabled_ = false;
    }

    auto bw_options = protocol::bandwidthOptions(radio_.mode);
    if (bw_options.empty()) {
        bw_options.push_back({0, "Auto"});
    }
    bandwidth_index_ = std::clamp(bandwidth_index_, 0, static_cast<int>(bw_options.size()) - 1);
    if (ImGui::Combo("Bandwidth", &bandwidth_index_, [](void* data, int idx) {
            auto* list = static_cast<std::vector<protocol::BandwidthOption>*>(data);
            return idx >= 0 && idx < static_cast<int>(list->size())
                       ? (*list)[static_cast<size_t>(idx)].label
                       : "";
        }, &bw_options, static_cast<int>(bw_options.size()))) {
        bandwidth_value_ = bw_options[static_cast<size_t>(bandwidth_index_)].value;
        radio.setBandwidth(bandwidth_value_);
    }
    if (ImGui::Button("Send Bandwidth")) {
        bandwidth_value_ = bw_options[static_cast<size_t>(bandwidth_index_)].value;
        radio.setBandwidth(bandwidth_value_);
    }

    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderInt("Volume", &volume_, 0, 100)) {
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        radio.setVolume(volume_);
    }

    const char* deemphasis_items[] = {"50 us", "75 us", "Off"};
    if (ImGui::Combo("Deemphasis", &deemphasis_, deemphasis_items, IM_ARRAYSIZE(deemphasis_items))) {
        radio.setDeemphasis(deemphasis_);
    }
    const char* agc_items[] = {"AGC 0", "AGC 1", "AGC 2", "AGC 3"};
    if (ImGui::Combo("AGC", &agc_, agc_items, IM_ARRAYSIZE(agc_items))) {
        radio.setAgc(agc_);
    }
    const char* output_items[] = {"Stereo", "Mono", "MPX"};
    if (ImGui::Combo("Output", &output_mode_, output_items, IM_ARRAYSIZE(output_items))) {
        radio.setOutputMode(output_mode_);
    }
    const char* antenna_items[] = {"Antenna 0", "Antenna 1"};
    if (ImGui::Combo("Antenna", &antenna_, antenna_items, IM_ARRAYSIZE(antenna_items))) {
        radio.setAntenna(antenna_);
    }

    ImGui::SetNextItemWidth(-1);
    ImGui::SliderInt("Squelch", &squelch_, -1, 120);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        radio.setSquelch(squelch_);
    }

    if (ImGui::Checkbox("EQ", &eq_)) {
        radio.setEqIms(eq_, ims_, nr_);
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("IMS", &ims_)) {
        radio.setEqIms(eq_, ims_, nr_);
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("NR", &nr_)) {
        radio.setEqIms(eq_, ims_, nr_);
    }

    if (ImGui::Checkbox("Fast SSB AGC", &ssb_agc_fast_)) {
        radio.setSsbAgc(ssb_agc_fast_);
    }

    ImGui::SetNextItemWidth(120);
    if (ImGui::InputInt("Narrow pitch", &narrow_pitch_, 50, 100)) {
        narrow_pitch_ = std::clamp(narrow_pitch_, 200, 5000);
    }
    ImGui::SameLine();
    if (ImGui::Button("Set N")) {
        radio.setNarrowPitch(narrow_pitch_);
    }
    ImGui::SetNextItemWidth(120);
    ImGui::InputInt("PPM", &ppm_, 1, 10);
    ImGui::SameLine();
    if (ImGui::Button("Set O")) {
        radio.setCalibrationPpm(ppm_);
    }
}

void DesktopApp::drawSignalPanel()
{
    ImGui::SeparatorText("Signal & RDS");
    ImGui::Text("Mode: %s   Stereo: %s", protocol::modeName(radio_.mode),
                protocol::stereoName(radio_.stereo));
    if (radio_.has_level) {
        ImGui::Text("Level: %.1f dBf   WAM: %d   USN: %d   BW: %d kHz",
                    radio_.level_dbf, radio_.wam, radio_.usn, radio_.bw_khz);
    } else {
        ImGui::TextUnformatted("Level: --");
    }
    drawLevelLine(signal_history_, -20.0f, 90.0f, "signal history", 86.0f,
                  IM_COL32(58, 210, 159, 255));

    ImGui::Spacing();
    if (radio_.rds.pi >= 0) {
        ImGui::Text("PI: %04X   PTY: %d (%s)", radio_.rds.pi, radio_.rds.pty,
                    radio_.rds.pty_label.c_str());
    } else {
        ImGui::TextUnformatted("PI: ----");
    }
    ImGui::Text("PS: %s", radio_.rds.ps.empty() ? "--------" : radio_.rds.ps.c_str());
    ImGui::TextWrapped("RT: %s", radio_.rds.rt.empty() ? "--" : radio_.rds.rt.c_str());
    ImGui::Text("TP:%s TA:%s MS:%s", radio_.rds.tp ? "on" : "off",
                radio_.rds.ta ? "on" : "off", radio_.rds.ms ? "on" : "off");
    if (!radio_.rds.af.empty()) {
        std::string af;
        for (uint8_t code : radio_.rds.af) {
            int khz = protocol::RdsDecoder::afToFreqKhz(code);
            char buf[32];
            if (khz > 0) {
                std::snprintf(buf, sizeof(buf), "%.1f ", static_cast<double>(khz) / 1000.0);
            } else {
                std::snprintf(buf, sizeof(buf), "AF%u ", static_cast<unsigned>(code));
            }
            af += buf;
        }
        ImGui::TextWrapped("AF: %s", af.c_str());
    }
}

void DesktopApp::drawScanPanel()
{
    ImGui::SeparatorText("Spectral Scan");
    ImGui::SetNextItemWidth(110);
    ImGui::InputInt("From kHz", &scan_from_khz_, 100, 1000);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110);
    ImGui::InputInt("To kHz", &scan_to_khz_, 100, 1000);
    ImGui::SetNextItemWidth(90);
    ImGui::InputInt("Step kHz", &scan_step_khz_, 1, 10);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(90);
    ImGui::InputInt("BW kHz", &scan_bw_khz_, 0, 0);
    ImGui::Checkbox("Repeat", &scan_repeat_);
    ImGui::SameLine();
    ImGui::Checkbox("Max hold", &scan_max_hold_);
    if (ImGui::Button(radio_.scan_active ? "Stop Scan" : "Start Scan")) {
        if (radio_.scan_active) {
            engine_.radio().stopScan();
        } else {
            scan_from_khz_ = std::clamp(scan_from_khz_, 1, 327100);
            scan_to_khz_ = std::clamp(scan_to_khz_, 1, 327100);
            scan_step_khz_ = std::max(1, scan_step_khz_);
            engine_.radio().setScanMaxHold(scan_max_hold_);
            engine_.radio().startScan(static_cast<uint32_t>(scan_from_khz_),
                                      static_cast<uint32_t>(scan_to_khz_),
                                      static_cast<uint32_t>(scan_step_khz_),
                                      std::max(0, scan_bw_khz_) * 1000,
                                      scan_repeat_);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Tune Peak")) {
        engine_.radio().tuneToScanPeak();
    }
    ImGui::SameLine();
    ImGui::Text("Points: %zu", radio_.scan_points.size());

    ImVec2 size(ImGui::GetContentRegionAvail().x, 150.0f);
    if (size.x > 10.0f) {
        ImVec2 p0 = ImGui::GetCursorScreenPos();
        ImGui::Dummy(size);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), IM_COL32(12, 16, 20, 255), 4.0f);
        dl->AddRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), IM_COL32(45, 55, 65, 255), 4.0f);
        const auto& pts = radio_.scan_points;
        if (pts.size() >= 2) {
            float min_f = static_cast<float>(pts.front().freq_khz);
            float max_f = static_cast<float>(pts.back().freq_khz);
            for (const auto& p : pts) {
                min_f = std::min(min_f, static_cast<float>(p.freq_khz));
                max_f = std::max(max_f, static_cast<float>(p.freq_khz));
            }
            if (max_f <= min_f) {
                max_f = min_f + 1.0f;
            }
            const float min_l = 0.0f;
            const float max_l = 90.0f;
            for (size_t i = 1; i < pts.size(); ++i) {
                float x0 = p0.x + 4 + (size.x - 8) *
                                          (static_cast<float>(pts[i - 1].freq_khz) - min_f) / (max_f - min_f);
                float x1 = p0.x + 4 + (size.x - 8) *
                                          (static_cast<float>(pts[i].freq_khz) - min_f) / (max_f - min_f);
                float y0 = p0.y + size.y - 4 - (size.y - 12) * levelToNorm(static_cast<float>(pts[i - 1].level), min_l, max_l);
                float y1 = p0.y + size.y - 4 - (size.y - 12) * levelToNorm(static_cast<float>(pts[i].level), min_l, max_l);
                dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), IM_COL32(74, 144, 226, 255), 1.4f);
            }
        } else {
            dl->AddText(ImVec2(p0.x + 8, p0.y + 8), IM_COL32(110, 122, 134, 255),
                        "No scan data yet");
        }
    }
}

void DesktopApp::drawSpectrumPanel()
{
    ImGui::SeparatorText("Audio Spectrum & Waterfall");
    auto spec = engine_.spectrum().snapshot();
    float peak = spec.peak_db;
    float peak_f = spec.peak_freq_hz;
    ImGui::Text("FFT %d @ %.0f Hz   Peak %.1f dB @ %.0f Hz", spec.fft_size, spec.sample_rate,
                peak, peak_f);
    ImVec2 avail = ImGui::GetContentRegionAvail();
    ImVec2 spec_size(avail.x, 150.0f);
    if (spec_size.x < 20.0f) {
        return;
    }
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(spec_size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + spec_size.x, p0.y + spec_size.y),
                      IM_COL32(10, 14, 18, 255), 4.0f);
    dl->AddRect(p0, ImVec2(p0.x + spec_size.x, p0.y + spec_size.y),
                IM_COL32(45, 55, 65, 255), 4.0f);
    if (spec.bins_db.size() >= 2) {
        const float min_db = -110.0f;
        const float max_db = 0.0f;
        const size_t bins = spec.bins_db.size();
        const size_t max_cols = static_cast<size_t>(std::max(2.0f, spec_size.x));
        const size_t stride = std::max<size_t>(1, bins / max_cols);
        bool first = true;
        ImVec2 prev;
        for (size_t i = 0; i < bins; i += stride) {
            float x = p0.x + spec_size.x * static_cast<float>(i) / static_cast<float>(bins - 1);
            float y = p0.y + spec_size.y - 3 -
                      (spec_size.y - 10) * levelToNorm(spec.bins_db[i], min_db, max_db);
            ImVec2 cur(x, y);
            if (!first) {
                dl->AddLine(prev, cur, IM_COL32(58, 210, 159, 255), 1.4f);
            }
            first = false;
            prev = cur;
        }
    } else {
        dl->AddText(ImVec2(p0.x + 8, p0.y + 8), IM_COL32(110, 122, 134, 255),
                    "Start audio capture to see spectrum");
    }

    ImVec2 wf_size(avail.x, 96.0f);
    if (wf_size.x < 20.0f) {
        return;
    }
    ImVec2 w0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(wf_size);
    dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(w0, ImVec2(w0.x + wf_size.x, w0.y + wf_size.y),
                      IM_COL32(8, 11, 15, 255), 4.0f);
    if (spec.waterfall_rows > 0 && spec.waterfall_cols > 1) {
        const int rows = std::min(spec.waterfall_rows, 64);
        const int cols = std::min(spec.waterfall_cols, 160);
        const float cw = wf_size.x / static_cast<float>(cols);
        const float ch = wf_size.y / static_cast<float>(std::max(1, rows));
        for (int r = 0; r < rows; ++r) {
            int src_row = spec.waterfall_rows - rows + r;
            for (int c = 0; c < cols; ++c) {
                int src_col = static_cast<int>(static_cast<long long>(c) * spec.waterfall_cols / cols);
                float db = spec.waterfall_db[static_cast<size_t>(src_row) * spec.waterfall_cols + src_col];
                float x0 = w0.x + cw * c;
                float y0 = w0.y + wf_size.y - ch * (r + 1);
                dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x0 + cw + 0.5f, y0 + ch + 0.5f),
                                  heatColor(db, -110.0f, 0.0f));
            }
        }
    }
}

void DesktopApp::drawAudioPanel()
{
    ImGui::SeparatorText("Audio Capture / Monitor / Recorder");
    auto snap = engine_.audio().snapshot();
    ImGui::Text("Capture: %s   Monitor: %s", snap.running ? "running" : "stopped",
                snap.monitor_available ? (snap.monitor_enabled ? "on" : "muted") : "unavailable");

    if (ImGui::Button("Refresh Audio")) {
        refreshDevices();
    }
    ImGui::SameLine();
    if (!snap.running) {
        if (ImGui::Button("Start Audio")) {
            std::string in_id = inputs_.empty() ? "" : inputs_[static_cast<size_t>(input_index_)].id;
            std::string out_id = outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
            if (!engine_.startAudio(in_id, out_id)) {
                audio_error_ = engine_.audio().lastError();
            } else {
                audio_error_.clear();
            }
        }
    } else {
        if (ImGui::Button("Stop Audio")) {
            engine_.stopAudio();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(snap.running ? "Stop Monitor" : "Start Monitor")) {
        engine_.audio().setMonitorEnabled(!snap.monitor_enabled);
        engine_.audio().setMonitorVolume(monitor_volume_);
    }

    if (!inputs_.empty()) {
        ImGui::Combo("Input", &input_index_, [](void* data, int idx) {
            auto* list = static_cast<std::vector<audio::AudioDeviceInfo>*>(data);
            return idx >= 0 && idx < static_cast<int>(list->size())
                       ? (*list)[static_cast<size_t>(idx)].name.c_str()
                       : "";
        }, &inputs_, static_cast<int>(inputs_.size()));
    }
    if (!outputs_.empty()) {
        ImGui::Combo("Output", &output_index_, [](void* data, int idx) {
            auto* list = static_cast<std::vector<audio::AudioDeviceInfo>*>(data);
            return idx >= 0 && idx < static_cast<int>(list->size())
                       ? (*list)[static_cast<size_t>(idx)].name.c_str()
                       : "";
        }, &outputs_, static_cast<int>(outputs_.size()));
    }
    if (ImGui::SliderFloat("Monitor Volume", &monitor_volume_, 0.0f, 1.5f, "%.2f")) {
        engine_.audio().setMonitorVolume(monitor_volume_);
    }
    if (ImGui::Checkbox("Monitor enabled", &monitor_enabled_)) {
        engine_.audio().setMonitorEnabled(monitor_enabled_);
    }

    ImGui::Text("Audio %.1f dBFS   Captured frames: %llu",
                static_cast<double>(engine_.audioLevelDbfs()),
                static_cast<unsigned long long>(snap.captured_frames));
    drawLevelLine(audio_history_, -80.0f, 0.0f, "audio history", 70.0f,
                  IM_COL32(74, 144, 226, 255));
    if (!audio_error_.empty()) {
        ImGui::TextColored(ImVec4(0.95f, 0.35f, 0.30f, 1.0f), "Audio error: %s",
                           audio_error_.c_str());
    }

    ImGui::SeparatorText("Recording");
    ImGui::SetNextItemWidth(-120.0f);
    ImGui::InputText("##recpath", record_path_, sizeof(record_path_));
    ImGui::SameLine();
    if (engine_.isRecording()) {
        if (ImGui::Button("Stop Rec")) {
            engine_.stopRecording();
        }
    } else {
        if (ImGui::Button("Record")) {
            audio_error_.clear();
            if (!engine_.startRecording(record_path_)) {
                audio_error_ = engine_.recorder().lastError();
            }
        }
    }
    if (engine_.isRecording()) {
        ImGui::Text("Recording %.1f s (%llu frames)", static_cast<double>(engine_.recorder().framesWritten()) / 48000.0,
                    static_cast<unsigned long long>(engine_.recorder().framesWritten()));
    }
}

void DesktopApp::drawDecoderPanel()
{
    ImGui::SeparatorText("Decoders");
    decode::DecoderMode current = engine_.decoders().activeMode();
    int current_index = decoderModeIndex(current);
    if (ImGui::Combo("Decoder", &current_index, [](void* data, int idx) {
            (void)data;
            return decode::decoderModeName(decoderModeAt(idx));
        }, nullptr, kMaxDecoderModes)) {
        decoder_index_ = current_index;
        engine_.decoders().selectMode(decoderModeAt(decoder_index_));
    }
    auto status = engine_.decoders().status();
    ImGui::SameLine();
    ImGui::Text("| %s", status.status.c_str());
    if (status.wpm > 0.0 || status.baud > 0.0) {
        ImGui::SameLine();
        if (status.wpm > 0.0) {
            ImGui::Text(" %.1f WPM", status.wpm);
        }
        if (status.baud > 0.0) {
            ImGui::Text(" %.1f baud", status.baud);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("Clear Decoder")) {
        engine_.decoders().clearText();
    }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-scroll", &decoder_auto_scroll_);

    const std::string& text = engine_.decoders().text();
    ImGui::BeginChild("decoder_text", ImVec2(0, 170), ImGuiChildFlags_Border);
    if (text.empty()) {
        ImGui::TextDisabled("Select a decoder and start audio capture.");
    } else {
        ImGui::TextUnformatted(text.c_str());
        if (decoder_auto_scroll_) {
            ImGui::SetScrollHereY(1.0f);
        }
    }
    ImGui::EndChild();
}

void DesktopApp::drawLogPanel()
{
    ImGui::SeparatorText("Protocol Log");
    if (ImGui::Button("Clear Log")) {
        engine_.radio().clearLogs();
    }
    ImGui::SameLine();
    if (!status_message_.empty()) {
        ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.25f, 1.0f), "%s", status_message_.c_str());
    }
    ImGui::BeginChild("log_child", ImVec2(0, 170), ImGuiChildFlags_Border);
    auto logs = engine_.radio().logs();
    const size_t start = logs.size() > 250 ? logs.size() - 250 : 0;
    for (size_t i = start; i < logs.size(); ++i) {
        const auto& entry = logs[i];
        ImVec4 color(0.75f, 0.80f, 0.85f, 1.0f);
        const char* prefix = "";
        switch (entry.kind) {
        case engine::LogEntry::Kind::Tx:
            color = ImVec4(0.45f, 0.72f, 0.95f, 1.0f);
            prefix = "TX ";
            break;
        case engine::LogEntry::Kind::Rx:
            color = ImVec4(0.62f, 0.85f, 0.68f, 1.0f);
            prefix = "RX ";
            break;
        case engine::LogEntry::Kind::Error:
            color = ImVec4(0.95f, 0.40f, 0.35f, 1.0f);
            prefix = "ERR ";
            break;
        case engine::LogEntry::Kind::System:
        default:
            color = ImVec4(0.70f, 0.74f, 0.78f, 1.0f);
            prefix = "SYS ";
            break;
        }
        ImGui::TextColored(color, "%s%s", prefix, entry.text.c_str());
    }
    ImGui::SetScrollHereY(1.0f);
    ImGui::EndChild();
}

void DesktopApp::drawUi()
{
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("TEF668X Console", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoSavedSettings);
    drawToolbar();
    ImGui::Spacing();
    ImGui::BeginChild("left_panel", ImVec2(370.0f, 0), ImGuiChildFlags_Border);
    drawTunerPanel();
    ImGui::Separator();
    drawScanPanel();
    ImGui::EndChild();
    ImGui::SameLine();
    ImGui::BeginChild("right_panel", ImVec2(0, 0), ImGuiChildFlags_Border);
    drawSignalPanel();
    ImGui::Separator();
    drawAudioPanel();
    ImGui::Separator();
    drawSpectrumPanel();
    ImGui::Separator();
    drawDecoderPanel();
    ImGui::Separator();
    drawLogPanel();
    ImGui::EndChild();
    ImGui::End();
}

int DesktopApp::run()
{
    bool running = true;
    while (running) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            ImGui_ImplSDL2_ProcessEvent(&event);
            if (event.type == SDL_QUIT) {
                running = false;
            }
            if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE &&
                event.window.windowID == SDL_GetWindowID(window_)) {
                running = false;
            }
        }
        pollEngine();

        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        drawUi();
        ImGui::Render();

        int w = 0, h = 0;
        SDL_GetWindowSize(window_, &w, &h);
        glViewport(0, 0, w, h);
        glClearColor(0.055f, 0.070f, 0.085f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window_);
    }
    return 0;
}

} // namespace tefconsole::app
