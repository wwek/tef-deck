#include "app.h"

#include "tefconsole/audio/audio_prefs.h"
#include "tefconsole/engine/callsign_lookup.h"
#include "tefconsole/engine/operating_mode.h"
#include "tefconsole/io/transport.h"
#include "tefconsole/protocol/protocol.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"

#include <SDL_opengl.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace tefconsole::app {
namespace {

constexpr int kHistoryPoints = 360;

std::string formatRecTime(double seconds)
{
    if (seconds < 0.0) {
        seconds = 0.0;
    }
    const int total_tenths = static_cast<int>(seconds * 10.0);
    const int minutes = total_tenths / 600;
    const int sec_int = (total_tenths / 10) % 60;
    const int tenth = total_tenths % 10;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02d:%02d.%d", minutes, sec_int, tenth);
    return buf;
}

uint64_t nowMs()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

std::string lowerCopy(const std::string& text)
{
    std::string out = text;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool containsNoCase(const std::string& text, const char* needle)
{
    return lowerCopy(text).find(lowerCopy(needle)) != std::string::npos;
}

bool writeTextFile(const std::string& path, const std::string& content)
{
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(content.data(), static_cast<std::streamsize>(content.size()));
    return static_cast<bool>(out);
}

bool writePpmFile(const std::string& path, int width, int height, const uint8_t* rgb)
{
    if (width <= 0 || height <= 0 || rgb == nullptr) {
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out << "P6\n" << width << " " << height << "\n255\n";
    out.write(reinterpret_cast<const char*>(rgb),
              static_cast<std::streamsize>(width) * height * 3);
    return static_cast<bool>(out);
}

bool writePgmFile(const std::string& path, int width, int height, const uint8_t* gray)
{
    if (width <= 0 || height <= 0 || gray == nullptr) {
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        return false;
    }
    out << "P5\n" << width << " " << height << "\n255\n";
    out.write(reinterpret_cast<const char*>(gray),
              static_cast<std::streamsize>(width) * height);
    return static_cast<bool>(out);
}

std::string csvEscape(const std::string& value)
{
    std::string out = "\"";
    for (char c : value) {
        if (c == '"') {
            out += "\"\"";
        } else {
            out.push_back(c);
        }
    }
    out.push_back('"');
    return out;
}

std::string jsonEscape(const std::string& value)
{
    std::string out;
    for (unsigned char c : value) {
        switch (c) {
        case '\\': out += "\\\\"; break;
        case '"': out += "\\\""; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

ImVec4 decodeLineColor(const std::string& line)
{
    static const char* const kCritical[] = {
        "MAYDAY", "DISTRESS", "SEARCH AND RESCUE", "TSUNAMI", "URGENT", "CRITICAL", "SOS"};
    static const char* const kWarning[] = {
        "ZCZC", "WARNING", "GALE", "STORM", "HURRICANE", "TYPHOON", "CYCLONE",
        "ALERT", "CQ ", "RR73", "CQ K", "DRM30"};
    for (const char* word : kCritical) {
        if (containsNoCase(line, word)) {
            return ImVec4(0.98f, 0.42f, 0.36f, 1.0f);
        }
    }
    for (const char* word : kWarning) {
        if (containsNoCase(line, word)) {
            return ImVec4(0.96f, 0.78f, 0.34f, 1.0f);
        }
    }
    return ImVec4(0.88f, 0.92f, 0.95f, 1.0f);
}

std::string utcHmsText(uint64_t epoch_ms)
{
    const uint64_t seconds = (epoch_ms / 1000U) % 86400U;
    const unsigned hh = static_cast<unsigned>(seconds / 3600U);
    const unsigned mm = static_cast<unsigned>((seconds / 60U) % 60U);
    const unsigned ss = static_cast<unsigned>(seconds % 60U);
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", hh, mm, ss);
    return buf;
}

void drawDashedLine(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 color, float dash, float gap)
{
    const float dx = b.x - a.x;
    const float dy = b.y - a.y;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len <= 1.0f) {
        return;
    }
    const float ux = dx / len;
    const float uy = dy / len;
    float pos = 0.0f;
    while (pos < len) {
        const float end = std::min(pos + dash, len);
        dl->AddLine(ImVec2(a.x + ux * pos, a.y + uy * pos),
                    ImVec2(a.x + ux * end, a.y + uy * end), color, 1.0f);
        pos += dash + gap;
    }
}

uint64_t nowUtcMs()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

void drawDecodeText(const std::string& text, bool highlight, bool auto_scroll)
{
    if (text.empty()) {
        return;
    }
    if (!highlight) {
        ImGui::TextUnformatted(text.c_str());
        if (auto_scroll) {
            ImGui::SetScrollHereY(1.0f);
        }
        return;
    }
    struct Span {
        std::string text_;
        bool is_call = false;
        std::string info;
    };
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string line = text.substr(start, end - start);
        const ImVec4 base_color = decodeLineColor(line);
        std::vector<Span> spans;
        size_t pos = 0;
        while (pos < line.size()) {
            const unsigned char c = static_cast<unsigned char>(line[pos]);
            if (std::isalnum(c) || line[pos] == '/') {
                size_t tok_end = pos;
                bool has_digit = false;
                bool has_alpha = false;
                while (tok_end < line.size()) {
                    const unsigned char tc = static_cast<unsigned char>(line[tok_end]);
                    if (!std::isalnum(tc) && line[tok_end] != '/') {
                        break;
                    }
                    if (std::isdigit(tc)) {
                        has_digit = true;
                    } else if (std::isalpha(tc)) {
                        has_alpha = true;
                    }
                    ++tok_end;
                }
                const std::string token = line.substr(pos, tok_end - pos);
                engine::CallsignInfo info;
                if (has_digit && has_alpha && token.size() >= 3 &&
                    engine::lookupCallsign(token, &info)) {
                    if (!spans.empty() && !spans.back().is_call &&
                        spans.back().text_.empty()) {
                        spans.pop_back();
                    }
                    spans.push_back({token, true, info.text});
                } else {
                    spans.push_back({token, false, {}});
                }
                pos = tok_end;
            } else {
                if (!spans.empty() && !spans.back().is_call &&
                    spans.back().text_.empty()) {
                    spans.back().text_.push_back(line[pos]);
                } else {
                    spans.push_back({std::string(1, line[pos]), false, {}});
                }
                ++pos;
            }
        }
        // Merge adjacent non-call spans to reduce draw calls.
        std::vector<Span> merged;
        for (Span& span : spans) {
            if (!span.is_call && !merged.empty() && !merged.back().is_call) {
                merged.back().text_ += span.text_;
            } else {
                merged.push_back(std::move(span));
            }
        }
        if (merged.empty()) {
            ImGui::TextColored(base_color, "%s", "");
        }
        for (size_t i = 0; i < merged.size(); ++i) {
            if (i > 0) {
                ImGui::SameLine(0.0f, 0.0f);
            }
            const ImVec4 color = merged[i].is_call ? ImVec4(0.35f, 0.90f, 0.72f, 1.0f)
                                                   : base_color;
            ImGui::TextColored(color, "%s", merged[i].text_.c_str());
            if (merged[i].is_call && ImGui::IsItemHovered()) {
                ImGui::SetTooltip("%s\n%s", merged[i].text_.c_str(), merged[i].info.c_str());
            }
        }
        if (end == text.size()) {
            break;
        }
        start = end + 1;
    }
    if (auto_scroll) {
        ImGui::SetScrollHereY(1.0f);
    }
}

void applyUiStyleImpl(ImGuiStyle& style, bool light, float scale)
{
    style = ImGuiStyle();
    style.WindowRounding = 6.0f;
    style.FrameRounding = 4.0f;
    style.GrabRounding = 4.0f;
    style.WindowPadding = ImVec2(10, 8);
    style.FramePadding = ImVec2(7, 4);
    style.ItemSpacing = ImVec2(7, 5);
    if (light) {
        style.Colors[ImGuiCol_WindowBg] = ImVec4(0.93f, 0.94f, 0.95f, 1.00f);
        style.Colors[ImGuiCol_ChildBg] = ImVec4(0.97f, 0.98f, 0.99f, 1.00f);
        style.Colors[ImGuiCol_PopupBg] = ImVec4(0.98f, 0.98f, 0.99f, 0.98f);
        style.Colors[ImGuiCol_Border] = ImVec4(0.65f, 0.68f, 0.72f, 1.00f);
        style.Colors[ImGuiCol_FrameBg] = ImVec4(0.88f, 0.90f, 0.93f, 1.00f);
        style.Colors[ImGuiCol_FrameBgHovered] = ImVec4(0.82f, 0.86f, 0.91f, 1.00f);
        style.Colors[ImGuiCol_FrameBgActive] = ImVec4(0.78f, 0.83f, 0.89f, 1.00f);
        style.Colors[ImGuiCol_TitleBg] = ImVec4(0.90f, 0.92f, 0.94f, 1.00f);
        style.Colors[ImGuiCol_TitleBgActive] = ImVec4(0.82f, 0.86f, 0.90f, 1.00f);
        style.Colors[ImGuiCol_Header] = ImVec4(0.75f, 0.83f, 0.92f, 0.80f);
        style.Colors[ImGuiCol_HeaderHovered] = ImVec4(0.66f, 0.78f, 0.90f, 0.90f);
        style.Colors[ImGuiCol_HeaderActive] = ImVec4(0.58f, 0.72f, 0.87f, 0.95f);
        style.Colors[ImGuiCol_Button] = ImVec4(0.24f, 0.50f, 0.78f, 1.00f);
        style.Colors[ImGuiCol_ButtonHovered] = ImVec4(0.30f, 0.58f, 0.86f, 1.00f);
        style.Colors[ImGuiCol_ButtonActive] = ImVec4(0.19f, 0.42f, 0.68f, 1.00f);
        style.Colors[ImGuiCol_CheckMark] = ImVec4(0.05f, 0.55f, 0.42f, 1.00f);
        style.Colors[ImGuiCol_SliderGrab] = ImVec4(0.20f, 0.45f, 0.75f, 1.00f);
        style.Colors[ImGuiCol_Text] = ImVec4(0.08f, 0.10f, 0.13f, 1.00f);
        style.Colors[ImGuiCol_TextDisabled] = ImVec4(0.42f, 0.45f, 0.49f, 1.00f);
    } else {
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
    style.ScaleAllSizes(std::clamp(scale, 0.8f, 1.6f));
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
    loadUiPrefs();
    applyUiStyle();
    ImGui_ImplSDL2_InitForOpenGL(window_, gl_context_);
    ImGui_ImplOpenGL3_Init("#version 150");

    audio::loadAudioPreferences("tef-console-audio.cfg", &audio_prefs_);
    favorites_.load("tef-console-favorites.json");
    monitor_enabled_ = audio_prefs_.monitor_enabled;
    monitor_volume_ = audio_prefs_.monitor_volume;
    engine_.audio().setMonitorEnabled(monitor_enabled_);
    engine_.audio().setMonitorVolume(monitor_volume_);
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
    if (gl_context_ != nullptr && SDL_GL_MakeCurrent(window_, gl_context_) == 0) {
        if (image_texture_ != 0) {
            glDeleteTextures(1, &image_texture_);
            image_texture_ = 0;
        }
        if (waterfall_texture_ != 0) {
            glDeleteTextures(1, &waterfall_texture_);
            waterfall_texture_ = 0;
        }
    }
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

void DesktopApp::loadUiPrefs()
{
    std::ifstream in("tef-console-ui.cfg");
    if (!in) {
        return;
    }
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        const size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = line.substr(0, eq);
        const std::string value = line.substr(eq + 1);
        if (key == "language") {
            ui_chinese_ = value == "zh";
        } else if (key == "theme") {
            ui_light_ = value == "light";
        } else if (key == "scale") {
            char* endp = nullptr;
            const double v = std::strtod(value.c_str(), &endp);
            if (endp != nullptr && *endp == '\0' && std::isfinite(v)) {
                ui_scale_ = static_cast<float>(std::clamp(v, 0.8, 1.6));
            }
        }
    }
}

void DesktopApp::saveUiPrefs()
{
    std::ofstream out("tef-console-ui.cfg", std::ios::trunc);
    if (!out) {
        return;
    }
    out << "language=" << (ui_chinese_ ? "zh" : "en") << "\n";
    out << "theme=" << (ui_light_ ? "light" : "dark") << "\n";
    out << "scale=" << ui_scale_ << "\n";
}

void DesktopApp::applyUiStyle()
{
    applyUiStyleImpl(ImGui::GetStyle(), ui_light_, ui_scale_);
    ImGui::GetIO().FontGlobalScale = ui_scale_;
}

void DesktopApp::drawAboutModal()
{
    if (about_open_requested_) {
        ImGui::OpenPopup("About TEF668X Console");
        about_open_requested_ = false;
    }
    if (ImGui::BeginPopupModal("About TEF668X Console", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.65f, 1.0f), "TEF668X Console 0.1.0");
        ImGui::Separator();
        ImGui::TextWrapped("%s", tr(
            "Native cross-platform companion for the TEF668X FMDX/XDR firmware: full legacy + V3 @ protocol, stereo audio capture/monitor/recording with mute-pause gate, RDS history, interactive spectral scan, GL-texture spectrum/waterfall, favorites, offline callsign/DXCC lookup, and host decoders (CW/RTTY/PSK31/NAVTEX/APRS/SSTV/WEFAX/WSPR/FT8/DRM30 front-end).",
            "TEF668X FMDX/XDR 固件原生跨平台上位机：完整 legacy + V3 @ 协议、立体声采集/监听/带门限录音、RDS 历史、交互扫描图、GL 纹理频谱瀑布、收藏夹、离线呼号/DXCC 查询，以及主机端解码器（CW、RTTY、PSK31、NAVTEX、APRS、SSTV、WEFAX、WSPR、FT8、DRM30 前端）。"));
        ImGui::Separator();
        ImGui::TextUnformatted(tr("Keyboard shortcuts", "快捷键"));
        ImGui::BulletText("%s", tr("F1: About / shortcuts", "F1: 关于 / 快捷键"));
        ImGui::BulletText("%s", tr("F2: Start / stop audio capture", "F2: 开始/停止音频采集"));
        ImGui::BulletText("%s", tr("F5: Start / stop scan", "F5: 开始/停止扫描"));
        ImGui::BulletText("%s", tr("F6: Start / stop recording", "F6: 开始/停止录音"));
        ImGui::BulletText("%s", tr("M: Mute / unmute monitor", "M: 静音/取消静音监听"));
        ImGui::BulletText("%s", tr("[ / ]: Tune down / up by step", "[ / ]: 按步进减/增频率"));
        ImGui::BulletText("%s", tr("Ctrl+L: Toggle dark / light theme", "Ctrl+L: 切换深色/浅色主题"));
        ImGui::BulletText("%s", tr("Ctrl+G: Toggle English / Chinese UI", "Ctrl+G: 切换英文/中文界面"));
        ImGui::Separator();
        ImGui::TextUnformatted(tr("Credits", "致谢"));
        ImGui::BulletText("Dear ImGui (MIT), miniaudio (MIT-0/PD), nlohmann/json (MIT), ft8_lib (MIT)");
        ImGui::BulletText("%s", tr("AD1C country-files callsign/DXCC prefix data",
                                   "AD1C country-files 呼号/DXCC 前缀数据"));
        ImGui::BulletText("%s", tr("Architecture conventions: OnAir, DTV Viewer; reference web console",
                                   "架构参考：OnAir、DTV Viewer 与参考网页版控制台"));
        ImGui::TextUnformatted(tr("License: GPL-3.0 (repository)", "许可证：GPL-3.0（仓库）"));
        if (ImGui::Button(tr("Close", "关闭"))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void DesktopApp::handleShortcuts()
{
    ImGuiIO& io = ImGui::GetIO();
    if (io.WantTextInput) {
        return;
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F1)) {
        about_open_requested_ = true;
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_L)) {
        ui_light_ = !ui_light_;
        applyUiStyle();
        saveUiPrefs();
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_G)) {
        ui_chinese_ = !ui_chinese_;
        saveUiPrefs();
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F2)) {
        if (!engine_.audio().isRunning()) {
            audio_prefs_.input_id =
                inputs_.empty() ? "" : inputs_[static_cast<size_t>(input_index_)].id;
            audio_prefs_.output_id =
                outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
            persistAudioPrefs();
            if (!engine_.startAudio(audio_prefs_.input_id, audio_prefs_.output_id)) {
                audio_error_ = engine_.audio().lastError();
            } else {
                audio_error_.clear();
            }
        } else {
            engine_.stopAudio();
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F5)) {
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
                                      std::max(0, scan_bw_khz_) * 1000, scan_repeat_);
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_F6)) {
        if (engine_.isRecording()) {
            engine_.stopRecording();
        } else {
            audio_error_.clear();
            engine_.recorder().configureGate(rec_gate_enabled_,
                                             static_cast<double>(rec_gate_threshold_db_),
                                             static_cast<double>(rec_gate_hold_sec_) * 1000.0);
            if (!engine_.startRecording(record_path_)) {
                audio_error_ = engine_.recorder().lastError();
            }
        }
    }
    if (ImGui::IsKeyPressed(ImGuiKey_M)) {
        monitor_enabled_ = !monitor_enabled_;
        engine_.audio().setMonitorEnabled(monitor_enabled_);
        audio_prefs_.monitor_enabled = monitor_enabled_;
        persistAudioPrefs();
    }
    const int step = std::max(1, static_cast<int>(radio_.step_khz > 0 ? radio_.step_khz : 1));
    auto stepTune = [&](int delta) {
        const int nf = std::clamp(freq_khz_ + delta, 1, 327100);
        freq_khz_ = nf;
        last_snapshot_freq_ = nf;
        has_last_snapshot_freq_ = true;
        engine_.radio().setExtTuneHz(static_cast<uint32_t>(nf) * 1000U);
    };
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) {
        stepTune(-step);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) {
        stepTune(step);
    }
}

bool DesktopApp::refreshDevices()
{
    auto new_inputs = engine_.audio().listInputDevices();
    auto new_outputs = engine_.audio().listOutputDevices();
    bool changed = new_inputs.size() != inputs_.size() ||
                   new_outputs.size() != outputs_.size();
    if (!changed) {
        for (size_t i = 0; i < new_inputs.size(); ++i) {
            if (new_inputs[i].id != inputs_[i].id || new_inputs[i].name != inputs_[i].name) {
                changed = true;
                break;
            }
        }
    }
    if (!changed) {
        for (size_t i = 0; i < new_outputs.size(); ++i) {
            if (new_outputs[i].id != outputs_[i].id || new_outputs[i].name != outputs_[i].name) {
                changed = true;
                break;
            }
        }
    }
    inputs_ = std::move(new_inputs);
    outputs_ = std::move(new_outputs);
    auto resolve = [](const std::vector<audio::AudioDeviceInfo>& list,
                      const std::string& wanted) {
        if (wanted.empty()) {
            return 0;
        }
        for (size_t i = 0; i < list.size(); ++i) {
            if (list[i].id == wanted || list[i].name == wanted) {
                return static_cast<int>(i);
            }
        }
        return 0;
    };
    input_index_ = resolve(inputs_, audio_prefs_.input_id);
    output_index_ = resolve(outputs_, audio_prefs_.output_id);
    if (inputs_.empty()) {
        input_index_ = 0;
    } else if (audio_prefs_.input_id.empty()) {
        audio_prefs_.input_id = inputs_[static_cast<size_t>(input_index_)].id;
    }
    if (outputs_.empty()) {
        output_index_ = 0;
    } else if (audio_prefs_.output_id.empty()) {
        audio_prefs_.output_id = outputs_[static_cast<size_t>(output_index_)].id;
    }
    return changed;
}

void DesktopApp::persistAudioPrefs()
{
    if (!audio::saveAudioPreferences("tef-console-audio.cfg", audio_prefs_)) {
        audio_error_ = "Failed to save tef-console-audio.cfg";
    }
}

void DesktopApp::applyHandshakeDefaults()
{
    auto& radio = engine_.radio();
    // FMDX/XDR firmware dumps T/M/B on handshake; query capabilities and sync
    // UI-side controls without overwriting the device's current band/frequency.
    radio.requestCapabilities();
    radio.setVolume(volume_);
    radio.setDeemphasis(deemphasis_);
    radio.setAgc(agc_);
    radio.setOutputMode(output_mode_);
    radio.setAntenna(antenna_);
    radio.setSquelch(squelch_);
    radio.setEqIms(eq_, ims_, nr_);
}

void DesktopApp::pollEngine()
{
    engine_.poll();
    radio_ = engine_.radio().snapshot();
    const uint64_t now = nowMs();
    if (last_device_check_ms_ == 0) {
        last_device_check_ms_ = now;
    } else if (now - last_device_check_ms_ >= 3000U) {
        last_device_check_ms_ = now;
        const bool changed = refreshDevices();
        if (changed) {
            const auto snap = engine_.audio().snapshot();
            if (snap.running) {
                bool input_found = false;
                for (const auto& dev : inputs_) {
                    if (dev.id == snap.input_name || dev.name == snap.input_name) {
                        input_found = true;
                        break;
                    }
                }
                if (!input_found) {
                    engine_.stopAudio();
                    audio_error_ = "Audio input disconnected: " + snap.input_name;
                }
            }
            status_message_ = "Audio devices changed (" +
                              std::to_string(inputs_.size()) + " in / " +
                              std::to_string(outputs_.size()) + " out)";
        }
    }

    decode::SstvImage sstv_done;
    if (engine_.decoders().takeCompletedSstvImage(&sstv_done)) {
        sstv_gallery_.push_back(std::move(sstv_done));
        if (sstv_gallery_.size() > 8) {
            sstv_gallery_.erase(sstv_gallery_.begin());
        }
    }
    decode::WefaxImage wefax_done;
    if (engine_.decoders().takeCompletedWefaxImage(&wefax_done)) {
        wefax_gallery_.push_back(std::move(wefax_done));
        if (wefax_gallery_.size() > 8) {
            wefax_gallery_.erase(wefax_gallery_.begin());
        }
    }
    if (decoder_auto_save_) {
        const uint64_t now = nowMs();
        const uint64_t interval =
            static_cast<uint64_t>(std::max(5, decoder_auto_save_sec_)) * 1000U;
        if (last_auto_save_ms_ == 0 || now - last_auto_save_ms_ >= interval) {
            last_auto_save_ms_ = now;
            if (!engine_.decoders().text().empty()) {
                exportDecoderText(0);
            }
        }
    }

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
    band_index_ = static_cast<int>(radio_.band);
    demod_index_ = engine::signalPresetIndex(radio_.raw_mode, radio_.demod);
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
    ImGui::BeginChild("toolbar", ImVec2(0, ImGui::GetFrameHeight() + 10.0f),
                      ImGuiChildFlags_Border);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(tr("Port", "端口"));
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
    if (ImGui::Button(tr("Refresh", "刷新"))) {
        ports_ = io::listSerialPorts();
        if (!ports_.empty()) {
            port_index_ = std::clamp(port_index_, 0, static_cast<int>(ports_.size()) - 1);
        }
    }
    ImGui::SameLine();
    if (!radio_.connected) {
        if (ImGui::Button(tr("Connect", "连接"))) {
            std::string err;
            if (!engine_.radio().connect(port_input_, baud_)) {
                status_message_ = std::string(tr("Connect failed: ", "连接失败: ")) +
                                  engine_.radio().lastError();
            } else {
                status_message_.clear();
            }
        }
    } else {
        if (ImGui::Button(tr("Disconnect", "断开"))) {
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
        ImGui::Text("%s  %s  %s", tr("Connected", "已连接"), protocol::modeName(radio_.mode),
                    protocol::stereoName(radio_.stereo));
    } else if (radio_.connected) {
        ImGui::TextUnformatted(tr("Connected (waiting for OK)", "已连接（等待 OK）"));
    } else {
        ImGui::TextUnformatted(tr("Disconnected", "未连接"));
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(ui_chinese_ ? "EN" : "中文")) {
        ui_chinese_ = !ui_chinese_;
        saveUiPrefs();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(ui_light_ ? tr("Dark", "深色") : tr("Light", "浅色"))) {
        ui_light_ = !ui_light_;
        applyUiStyle();
        saveUiPrefs();
    }
    static const float kScales[] = {0.85f, 1.0f, 1.15f, 1.3f, 1.5f};
    static const char* const kScaleNames[] = {"85%", "100%", "115%", "130%", "150%"};
    int scale_index = 1;
    for (int i = 0; i < 5; ++i) {
        if (std::fabs(kScales[i] - ui_scale_) < std::fabs(kScales[scale_index] - ui_scale_)) {
            scale_index = i;
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    if (ImGui::Combo("##uiscale", &scale_index, kScaleNames, 5)) {
        ui_scale_ = kScales[scale_index];
        applyUiStyle();
        saveUiPrefs();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("About", "关于"))) {
        about_open_requested_ = true;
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
    ImGui::SeparatorText(tr("FMDX / XDR Tuner", "FMDX / XDR 调谐器"));

    static const protocol::Band k_bands[] = {
        protocol::Band::FM, protocol::Band::LW, protocol::Band::MW,
        protocol::Band::SW, protocol::Band::OIRT, protocol::Band::AIR,
    };
    static const char* const k_band_names[] = {"FM", "LW", "MW", "SW", "OIRT", "AIR"};
    if (ImGui::Combo(tr("Band", "波段"), &band_index_, k_band_names, IM_ARRAYSIZE(k_band_names))) {
        const protocol::Band new_band = k_bands[band_index_];
        radio.setExtBand(new_band);
        const engine::ScanContext ctx =
            engine::scanContextFor(radio_.demod, new_band, radio_.raw_mode);
        if (!radio_.scan_active) {
            scan_from_khz_ = static_cast<int>(ctx.from_khz);
            scan_to_khz_ = static_cast<int>(ctx.to_khz);
            scan_step_khz_ = static_cast<int>(ctx.step_khz);
            scan_view_from_khz_ = 0.0;
            scan_view_to_khz_ = 0.0;
        }
        if (new_band == protocol::Band::AIR) {
            radio.setExtStep(engine::airBandStepHz());
            ext_step_hz_ = static_cast<int>(engine::airBandStepHz());
        }
        status_message_ = ctx.hint;
    }

    ImGui::TextDisabled("%s", tr("Signal path (demod / raw)", "信号通路（解调 / 原始）"));
    const auto& signal_presets = engine::signalPresets();
    for (int i = 0; i < static_cast<int>(signal_presets.size()); ++i) {
        if (i > 0 && i % 4 != 0) {
            ImGui::SameLine();
        }
        const engine::SignalPreset& preset = signal_presets[static_cast<size_t>(i)];
        const bool active = demod_index_ == i;
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.42f, 0.66f, 1.0f));
        }
        if (ImGui::Button(preset.label, ImVec2(82, 0))) {
            demod_index_ = i;
            if (preset.raw_mode == protocol::RawMode::DISC) {
                static const protocol::DiscProfile k_profiles[] = {
                    protocol::DiscProfile::Auto, protocol::DiscProfile::Nfm12,
                    protocol::DiscProfile::Nfm17, protocol::DiscProfile::Fm28,
                    protocol::DiscProfile::Fm32, protocol::DiscProfile::Fm36,
                    protocol::DiscProfile::Fm42, protocol::DiscProfile::Fm48,
                };
                disc_profile_index_ = std::clamp(disc_profile_index_, 0, 7);
                if (k_profiles[disc_profile_index_] == protocol::DiscProfile::Auto) {
                    (void)radio.sendRaw(protocol::commandExtModeRaw(protocol::RawMode::DISC));
                } else {
                    radio.setExtDisc(k_profiles[disc_profile_index_]);
                }
            } else if (preset.raw_mode == protocol::RawMode::IQ) {
                const std::optional<int> bw = iq_bw_index_ == 0 ? std::optional<int>(12)
                                                                : std::optional<int>(17);
                static const int k_offsets[] = {6000, 8000, 12000};
                iq_offset_index_ = std::clamp(iq_offset_index_, 0, 2);
                if (iq_mode_index_ == 0) {
                    radio.enterIqLowif12(bw);
                } else if (iq_mode_index_ == 1) {
                    radio.enterIqOffset(k_offsets[iq_offset_index_], bw);
                } else {
                    radio.enterIqZeroIf(bw);
                }
            } else {
                radio.setExtMode(preset.demod);
                const engine::ScanContext ctx =
                    engine::scanContextFor(preset.demod, radio_.band, radio_.raw_mode);
                if (!radio_.scan_active) {
                    scan_from_khz_ = static_cast<int>(ctx.from_khz);
                    scan_to_khz_ = static_cast<int>(ctx.to_khz);
                    scan_step_khz_ = static_cast<int>(ctx.step_khz);
                    scan_view_from_khz_ = 0.0;
                    scan_view_to_khz_ = 0.0;
                }
                status_message_ = ctx.hint;
            }
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", preset.group);
        }
        if (active) {
            ImGui::PopStyleColor();
        }
    }
    if (radio_.raw_mode != protocol::RawMode::Off) {
        ImGui::SameLine();
        if (ImGui::Button("Exit Raw")) {
            radio.sendRaw(radio_.raw_mode == protocol::RawMode::IQ
                              ? protocol::commandExtIqOff()
                              : protocol::commandExtModeRaw(protocol::RawMode::Off));
        }
    }

    ImGui::Spacing();
    ImGui::SetNextItemWidth(130);
    if (ImGui::InputInt("kHz", &freq_khz_, 1, 100)) {
        freq_khz_ = std::max(1, freq_khz_);
    }
    ImGui::SameLine();
    if (ImGui::Button("Tune", ImVec2(62, 0))) {
        last_snapshot_freq_ = freq_khz_;
        radio.setExtTuneHz(static_cast<uint32_t>(freq_khz_) * 1000U);
    }
    ImGui::SameLine();
    if (ImGui::Button("<<", ImVec2(34, 0))) {
        radio.seek(1);
    }
    ImGui::SameLine();
    if (ImGui::Button(">>", ImVec2(34, 0))) {
        radio.seek(2);
    }
    {
        const auto presets = engine::quickTunePresets(radio_.band);
        if (!presets.empty()) {
            ImGui::TextDisabled("%s (%s):", tr("Quick tune", "快捷调谐"), protocol::bandName(radio_.band));
            for (int i = 0; i < static_cast<int>(presets.size()); ++i) {
                const auto& qp = presets[static_cast<size_t>(i)];
                if (i > 0 && i % 4 != 0) {
                    ImGui::SameLine();
                }
                ImGui::PushID(i);
                if (ImGui::SmallButton(qp.label)) {
                    freq_khz_ = static_cast<int>(qp.freq_khz);
                    last_snapshot_freq_ = freq_khz_;
                    has_last_snapshot_freq_ = true;
                    radio.setExtTuneHz(qp.freq_khz * 1000U);
                    if (radio_.band == protocol::Band::AIR) {
                        radio.setExtStep(engine::airBandStepHz());
                        ext_step_hz_ = static_cast<int>(engine::airBandStepHz());
                    }
                    status_message_ = std::string("Quick tune ") + qp.label;
                }
                ImGui::PopID();
            }
        }
        const engine::ScanContext ctx =
            engine::scanContextFor(radio_.demod, radio_.band, radio_.raw_mode);
        ImGui::TextDisabled("%s", ctx.hint);
    }
    ImGui::Text("Display: %.3f MHz / %d kHz   Band:%s Demod:%s", static_cast<double>(freq_khz_) / 1000.0,
                freq_khz_, protocol::bandName(radio_.band), protocol::demodName(radio_.demod));
    if (radio_.raw_mode != protocol::RawMode::Off) {
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.95f, 0.70f, 0.25f, 1.0f), "RAW:%s",
                           protocol::rawModeName(radio_.raw_mode));
    }
    if (radio_.band == protocol::Band::AIR) {
        ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.30f, 1.0f),
                           "AIR 8.33 kHz channel spacing: @STEP %u Hz",
                           engine::airBandStepHz());
        ImGui::SameLine();
        if (ImGui::SmallButton("Set 8.33k")) {
            radio.setExtStep(engine::airBandStepHz());
            ext_step_hz_ = static_cast<int>(engine::airBandStepHz());
        }
    }

    if (radio_.raw_mode == protocol::RawMode::Off) {
        const auto bw_options = protocol::bandwidthOptionsForDemod(radio_.demod);
        if (!bw_options.empty()) {
            int bw_idx = 0;
            for (int i = 0; i < static_cast<int>(bw_options.size()); ++i) {
                if (bw_options[static_cast<size_t>(i)].value == radio_.bandwidth) {
                    bw_idx = i;
                    break;
                }
            }
            ImGui::SetNextItemWidth(210);
            if (ImGui::Combo(tr("Bandwidth", "带宽"), &bw_idx, [](void* data, int idx) {
                    auto* list = static_cast<std::vector<protocol::BandwidthOption>*>(data);
                    return idx >= 0 && idx < static_cast<int>(list->size())
                               ? (*list)[static_cast<size_t>(idx)].label
                               : "";
                }, const_cast<std::vector<protocol::BandwidthOption>*>(&bw_options),
                static_cast<int>(bw_options.size()))) {
                radio.setBandwidth(bw_options[static_cast<size_t>(bw_idx)].value);
            }
            const char* bw_hint = "Select demod bandwidth";
            if (radio_.demod == protocol::Demod::WFM) {
                bw_hint = "FM: W0 auto / stock wide filters / 28-48 kHz custom narrow";
            } else if (radio_.demod == protocol::Demod::AM ||
                       radio_.demod == protocol::Demod::NFM) {
                bw_hint = "AM/NFM: 14 fixed filters, W0 -> 3 kHz";
            } else if (radio_.demod == protocol::Demod::SAM) {
                bw_hint = "SAM: W0 4 kHz / W3000 / W4000 / W6000 / W8000";
            } else {
                bw_hint = "USB/LSB/CW/RTTY/PSK: W0 / W200 / W1500 / W2100 / W2700";
            }
            ImGui::TextDisabled("%s", bw_hint);
            if (radio_.bandwidth == 200) {
                const int suggested = engine::narrowPitchForDemod(
                    radio_.demod, cw_tone_hz_, rtty_mark_hz_, rtty_space_hz_, psk_tone_hz_);
                ImGui::Text("W200 narrow pitch helper: suggested %d Hz (current %d Hz)",
                            suggested, narrow_pitch_);
                ImGui::SameLine();
                if (ImGui::SmallButton("Use suggested N")) {
                    narrow_pitch_ = suggested;
                    radio.setNarrowPitch(suggested);
                }
            }
        }
    }

    ImGui::SetNextItemWidth(-1);
    ImGui::SliderInt("Volume", &volume_, 0, 100);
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

    ImGui::SeparatorText("V3 / @ Extension Commands");
    ImGui::SetNextItemWidth(80);
    ImGui::InputInt("AM filter", &am_filter_, 1, 1);
    ImGui::SameLine();
    if (ImGui::Button("Set @FILTER am")) {
        am_filter_ = std::clamp(am_filter_, 0, 14);
        if (am_filter_ > 0) {
            radio.setExtFilterAm(am_filter_);
        }
    }
    static const int k_fm_bw_values[] = {0, 28, 32, 36, 42, 48};
    static const char* const k_fm_bw_names[] = {"Default", "28 kHz", "32 kHz", "36 kHz", "42 kHz", "48 kHz"};
    int fm_bw_index = 0;
    for (int i = 0; i < IM_ARRAYSIZE(k_fm_bw_values); ++i) {
        if (k_fm_bw_values[i] == fm_custom_bw_) {
            fm_bw_index = i;
            break;
        }
    }
    if (ImGui::Combo("FM custom filter", &fm_bw_index, k_fm_bw_names, IM_ARRAYSIZE(k_fm_bw_names))) {
        fm_custom_bw_ = k_fm_bw_values[fm_bw_index];
        if (fm_custom_bw_ > 0) {
            radio.setExtFilterFm(fm_custom_bw_);
        }
    }
    ImGui::SetNextItemWidth(110);
    ImGui::InputInt("@BW Hz", &ext_bw_hz_, 100, 1000);
    ImGui::SameLine();
    if (ImGui::Button("Set @BW")) {
        if (ext_bw_hz_ > 0) {
            radio.setExtBandwidth(static_cast<uint32_t>(ext_bw_hz_));
        }
    }
    ImGui::SetNextItemWidth(110);
    ImGui::InputInt("@STEP Hz", &ext_step_hz_, 10, 100);
    ImGui::SameLine();
    if (ImGui::Button("Set @STEP")) {
        if (ext_step_hz_ > 0) {
            radio.setExtStep(static_cast<uint32_t>(ext_step_hz_));
        }
    }
    if (ImGui::Checkbox("Mute while tuning (inverted)", &no_mute_tuning_)) {
        radio.setExtMuteTune(!no_mute_tuning_);
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("SSB AGC fast", &ssb_agc_fast_)) {
        radio.setExtSsbAgc(ssb_agc_fast_);
    }
    const char* sam_side_items[] = {"SAM both", "SAM USB", "SAM LSB"};
    if (ImGui::Combo("SAM side", &sam_side_, sam_side_items, IM_ARRAYSIZE(sam_side_items))) {
        radio.setExtSamSide(sam_side_);
    }
    const char* polar_items[] = {"Polar off", "Polar stereo", "Polar mono"};
    if (ImGui::Combo("Polar", &polar_mode_, polar_items, IM_ARRAYSIZE(polar_items))) {
        radio.setExtPolar(polar_mode_);
    }
    if (ImGui::Checkbox("FMSI", &fmsi_enabled_)) {
        radio.setExtFmsi(fmsi_enabled_);
    }
    ImGui::SameLine();
    if (ImGui::Button("Query FMSI")) {
        radio.setExtFmsi(std::nullopt);
    }

    static const char* const k_disc_names[] = {
        "disc auto", "nfm12", "nfm17", "fm28", "fm32", "fm36", "fm42", "fm48"};
    ImGui::Combo("DISC profile", &disc_profile_index_, k_disc_names, IM_ARRAYSIZE(k_disc_names));
    static const char* const k_iq_mode_names[] = {"lowif12", "offset (draft)", "iq0 (draft)"};
    ImGui::Combo("IQ mode", &iq_mode_index_, k_iq_mode_names, IM_ARRAYSIZE(k_iq_mode_names));
    static const int k_iq_offsets[] = {6000, 8000, 12000};
    static const char* const k_iq_offset_names[] = {"6 kHz", "8 kHz", "12 kHz"};
    ImGui::Combo("IQ offset", &iq_offset_index_, k_iq_offset_names, IM_ARRAYSIZE(k_iq_offset_names));
    static const char* const k_iq_bw_names[] = {"12 kHz", "17 kHz"};
    ImGui::Combo("IQ bw", &iq_bw_index_, k_iq_bw_names, IM_ARRAYSIZE(k_iq_bw_names));
    static const char* const k_decoder_items[] = {"Dec off", "Dec CW", "Dec RTTY", "Dec PSK31"};
    static int firmware_decoder_index = 0;
    ImGui::Combo("Firmware @DECODER", &firmware_decoder_index, k_decoder_items, 4);
    ImGui::SameLine();
    if (ImGui::Button("Send @DECODER")) {
        static const char* const k_dec_atoms[] = {"off", "cw", "rtty", "psk"};
        static const decode::DecoderMode k_route_modes[] = {
            decode::DecoderMode::Off, decode::DecoderMode::CW,
            decode::DecoderMode::RTTY, decode::DecoderMode::PSK31,
        };
        if (firmware_decoder_index > 0) {
            (void)engine::applyDecoderPreset(radio, k_route_modes[firmware_decoder_index]);
        }
        radio.setExtDecoder(k_dec_atoms[firmware_decoder_index], 0, false, 700);
    }
    ImGui::SetNextItemWidth(120);
    ImGui::InputInt("Narrow pitch", &narrow_pitch_, 50, 100);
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
    if (ImGui::Button("V?")) {
        radio.statusDump();
    }
    ImGui::SameLine();
    if (ImGui::Button("VQ")) {
        radio.debugSnapshot();
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("Auto squelch", &auto_squelch_)) {
        radio.setAutoSquelch(auto_squelch_ != 0);
    }
    ImGui::SameLine();
    if (ImGui::Checkbox("DX scan", &dx_scan_)) {
        radio.setDxScan(dx_scan_ != 0);
    }
}

void DesktopApp::drawSignalPanel()
{
    ImGui::SeparatorText(tr("Signal & RDS", "信号与 RDS"));
    ImGui::Text("Mode: %s   Stereo: %s", protocol::modeName(radio_.mode),
                protocol::stereoName(radio_.stereo));
    if (radio_.has_capabilities) {
        ImGui::TextWrapped("Firmware %s  chip=%d (%s)  FMSI:%s/%s  IQ:%s (lowif12=%d offset=%d zero=%d draft=%d)",
                           radio_.firmware_version.c_str(), radio_.chip_version,
                           radio_.chip_model.c_str(),
                           radio_.cap_fmsi ? "yes" : "no",
                           radio_.cap_fmsi_unlocked ? "unlocked" : "locked",
                           radio_.cap_iq_supported ? "yes" : "no",
                           radio_.cap_iq_lowif12 ? 1 : 0,
                           radio_.cap_iq_stereo_offset ? 1 : 0,
                           radio_.cap_iq_zero_if ? 1 : 0,
                           radio_.cap_iq_draft_q ? 1 : 0);
    }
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
        ImGui::TextUnformatted("AF (click to tune):");
        for (size_t i = 0; i < radio_.rds.af.size(); ++i) {
            const uint8_t code = radio_.rds.af[i];
            const int khz = protocol::RdsDecoder::afToFreqKhz(code);
            char label[32];
            if (khz > 0) {
                std::snprintf(label, sizeof(label), "%.1f", static_cast<double>(khz) / 1000.0);
            } else {
                std::snprintf(label, sizeof(label), "AF%u", static_cast<unsigned>(code));
            }
            if (i > 0) {
                ImGui::SameLine();
            }
            ImGui::PushID(static_cast<int>(code));
            if (ImGui::SmallButton(label) && khz > 0) {
                if (radio_.band != protocol::Band::FM) {
                    engine_.radio().setExtBand(protocol::Band::FM);
                    band_index_ = 0;
                }
                engine_.radio().setExtTuneHz(static_cast<uint32_t>(khz) * 1000U);
                freq_khz_ = khz;
                last_snapshot_freq_ = khz;
                has_last_snapshot_freq_ = true;
                char msg[64];
                std::snprintf(msg, sizeof(msg), "AF tune %.1f MHz",
                              static_cast<double>(khz) / 1000.0);
                status_message_ = msg;
            }
            ImGui::PopID();
        }
    }
    if (!radio_.rds.history.empty()) {
        ImGui::TextDisabled("%s", tr("RDS history:", "RDS 历史:"));
        ImGui::BeginChild("rds_history", ImVec2(0, 84), ImGuiChildFlags_Border);
        const auto& hist = radio_.rds.history;
        const size_t start = hist.size() > 30 ? hist.size() - 30 : 0;
        for (size_t i = start; i < hist.size(); ++i) {
            ImGui::TextUnformatted(hist[i].c_str());
        }
        ImGui::SetScrollHereY(1.0f);
        ImGui::EndChild();
    }
}

void DesktopApp::drawScanPanel()
{
    ImGui::SeparatorText(tr("Spectral Scan", "频谱扫描"));
    ImGui::SetNextItemWidth(100);
    ImGui::InputInt("From", &scan_from_khz_, 100, 1000);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100);
    ImGui::InputInt("To", &scan_to_khz_, 100, 1000);
    ImGui::SetNextItemWidth(70);
    ImGui::InputInt("Step", &scan_step_khz_, 1, 10);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(70);
    ImGui::InputInt("BWk", &scan_bw_khz_, 0, 0);
    ImGui::Checkbox(tr("Repeat", "重复"), &scan_repeat_);
    ImGui::SameLine();
    ImGui::Checkbox(tr("Max hold", "最大值保持"), &scan_max_hold_);

    scan_from_khz_ = std::clamp(scan_from_khz_, 1, 327100);
    scan_to_khz_ = std::clamp(scan_to_khz_, 1, 327100);
    scan_step_khz_ = std::max(1, scan_step_khz_);
    const double full_from = static_cast<double>(scan_from_khz_);
    const double full_to = static_cast<double>(std::max(scan_from_khz_ + 1, scan_to_khz_));
    const double full_span = full_to - full_from;
    const double min_span =
        std::min(full_span, std::max(0.5, static_cast<double>(scan_step_khz_) * 1.5));
    auto clampView = [&]() {
        if (scan_view_to_khz_ <= scan_view_from_khz_) {
            scan_view_from_khz_ = full_from;
            scan_view_to_khz_ = full_to;
            return;
        }
        const double span = std::clamp(scan_view_to_khz_ - scan_view_from_khz_, min_span,
                                       full_span);
        scan_view_from_khz_ =
            std::clamp(scan_view_from_khz_, full_from, full_to - span);
        scan_view_to_khz_ = scan_view_from_khz_ + span;
        if (std::fabs(span - full_span) < 1e-9) {
            scan_view_from_khz_ = full_from;
            scan_view_to_khz_ = full_to;
        }
    };
    auto zoomBy = [&](double factor, double anchor_ratio) {
        clampView();
        const double span = scan_view_to_khz_ - scan_view_from_khz_;
        const double new_span = std::clamp(span * factor, min_span, full_span);
        const double anchor = scan_view_from_khz_ + span * anchor_ratio;
        double nf = anchor - new_span * anchor_ratio;
        nf = std::clamp(nf, full_from, full_to - new_span);
        scan_view_from_khz_ = nf;
        scan_view_to_khz_ = nf + new_span;
        if (std::fabs(new_span - full_span) < 1e-9) {
            scan_view_from_khz_ = full_from;
            scan_view_to_khz_ = full_to;
        }
    };
    clampView();

    if (ImGui::Button(radio_.scan_active ? tr("Stop Scan", "停止扫描")
                                         : tr("Start Scan", "开始扫描"))) {
        if (radio_.scan_active) {
            engine_.radio().stopScan();
        } else {
            engine_.radio().setScanMaxHold(scan_max_hold_);
            engine_.radio().startScan(static_cast<uint32_t>(scan_from_khz_),
                                      static_cast<uint32_t>(scan_to_khz_),
                                      static_cast<uint32_t>(scan_step_khz_),
                                      std::max(0, scan_bw_khz_) * 1000,
                                      scan_repeat_);
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Tune Peak", "调谐峰值"))) {
        engine_.radio().tuneToScanPeak();
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Zoom +", "放大"))) {
        zoomBy(1.0 / 1.25, 0.5);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Zoom -", "缩小"))) {
        zoomBy(1.25, 0.5);
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Reset", "重置"))) {
        scan_view_from_khz_ = full_from;
        scan_view_to_khz_ = full_to;
    }
    ImGui::SameLine();
    if (ImGui::Button(tr("Defaults", "默认范围"))) {
        const engine::ScanContext ctx =
            engine::scanContextFor(radio_.demod, radio_.band, radio_.raw_mode);
        scan_from_khz_ = static_cast<int>(ctx.from_khz);
        scan_to_khz_ = static_cast<int>(ctx.to_khz);
        scan_step_khz_ = static_cast<int>(ctx.step_khz);
        scan_view_from_khz_ = 0.0;
        scan_view_to_khz_ = 0.0;
        status_message_ = ctx.hint;
    }

    const int total_points =
        radio_.scan_total_points > 0
            ? radio_.scan_total_points
            : (scan_to_khz_ >= scan_from_khz_
                   ? (scan_to_khz_ - scan_from_khz_) / scan_step_khz_ + 1
                   : 0);
    if (radio_.scan_active) {
        char status[192];
        std::snprintf(status, sizeof(status),
                      "Scanning... %d/%d  last %.1f kHz %.1f dBf%s  (%.1f-%.1f kHz)",
                      radio_.scan_round_points, std::max(1, total_points),
                      static_cast<double>(radio_.scan_last_freq_khz),
                      radio_.scan_last_level,
                      radio_.scan_max_hold ? " [max hold]" : "",
                      scan_view_from_khz_, scan_view_to_khz_);
        ImGui::TextColored(ImVec4(0.35f, 0.85f, 0.65f, 1.0f), "%s", status);
    } else if (!radio_.scan_points.empty()) {
        if (radio_.has_scan_peak) {
            ImGui::Text("%zu pts%s  Peak %.2f kHz / %.1f dBf  View %.1f-%.1f kHz",
                        radio_.scan_points.size(),
                        radio_.scan_max_hold ? " [max hold]" : "",
                        static_cast<double>(radio_.scan_peak.freq_khz),
                        radio_.scan_peak.level, scan_view_from_khz_, scan_view_to_khz_);
        } else {
            ImGui::Text("%zu pts  View %.1f-%.1f kHz", radio_.scan_points.size(),
                        scan_view_from_khz_, scan_view_to_khz_);
        }
    } else {
        ImGui::TextDisabled("No scan data yet (scroll zoom, drag pan, click to tune)");
    }

    ImVec2 size(ImGui::GetContentRegionAvail().x, 180.0f);
    if (size.x <= 10.0f) {
        return;
    }
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("scan_chart_interact", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool activated = ImGui::IsItemActivated();
    const bool deactivated = ImGui::IsItemDeactivated();
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    dl->AddRectFilled(p0, p1, IM_COL32(12, 16, 20, 255), 4.0f);
    dl->AddRect(p0, p1, IM_COL32(45, 55, 65, 255), 4.0f);

    if (hovered && io.MouseWheel != 0.0f &&
        !ImGui::IsAnyItemActive()) {
        const double ratio =
            std::clamp(static_cast<double>((io.MousePos.x - p0.x) / size.x), 0.0, 1.0);
        zoomBy(io.MouseWheel > 0 ? 1.0 / 1.25 : 1.25, ratio);
    }
    if (activated) {
        scan_drag_start_x_ = io.MousePos.x;
        scan_drag_view_from_ = scan_view_from_khz_;
        scan_drag_view_to_ = scan_view_to_khz_;
        scan_drag_moved_ = false;
    }
    if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const double dx = io.MousePos.x - scan_drag_start_x_;
        if (std::fabs(dx) > 4.0) {
            scan_drag_moved_ = true;
        }
        if (scan_drag_moved_) {
            const double span = scan_drag_view_to_ - scan_drag_view_from_;
            if (span < full_span - 1e-9) {
                const double shift = (-dx / std::max(1.0, static_cast<double>(size.x))) * span;
                double nf = std::clamp(scan_drag_view_from_ + shift, full_from,
                                       full_to - span);
                scan_view_from_khz_ = nf;
                scan_view_to_khz_ = nf + span;
                scan_hover_freq_khz_ = -1.0;
            }
        }
    }
    clampView();
    const double x_min = scan_view_from_khz_;
    const double x_max = scan_view_to_khz_;
    const double x_span = std::max(1e-6, x_max - x_min);
    const uint32_t tune_step = radio_.step_khz > 0 ? radio_.step_khz : 1;
    if (hovered && !scan_drag_moved_) {
        const double ratio =
            std::clamp(static_cast<double>((io.MousePos.x - p0.x) / size.x), 0.0, 1.0);
        const double raw = x_min + ratio * x_span;
        scan_hover_freq_khz_ = static_cast<double>(
            engine::snapScanFrequencyKhz(raw, tune_step, static_cast<uint32_t>(full_from),
                                         static_cast<uint32_t>(full_to)));
    } else if (!hovered) {
        scan_hover_freq_khz_ = -1.0;
    }
    if (deactivated && !scan_drag_moved_ && hovered &&
        scan_hover_freq_khz_ >= 0.0 && !radio_.scan_points.empty()) {
        protocol::ScanPoint nearest;
        if (engine::nearestScanPoint(radio_.scan_points, scan_hover_freq_khz_, &nearest)) {
            engine_.radio().tuneToScanFrequency(nearest.freq_khz);
            char msg[96];
            std::snprintf(msg, sizeof(msg), "Tuned scan point %.2f kHz / %.1f dBf",
                          static_cast<double>(nearest.freq_khz), nearest.level);
            status_message_ = msg;
        }
    }

    const ImVec2 plot_min(p0.x + 4, p0.y + 4);
    const ImVec2 plot_max(p1.x - 4, p1.y - 14);
    const float plot_w = std::max(1.0f, plot_max.x - plot_min.x);
    const float plot_h = std::max(1.0f, plot_max.y - plot_min.y);
    const auto& pts = radio_.scan_points;
    double y_min = 0.0;
    double y_max = 90.0;
    if (!pts.empty()) {
        double lo = pts.front().level;
        double hi = pts.front().level;
        for (const auto& pt : pts) {
            lo = std::min(lo, pt.level);
            hi = std::max(hi, pt.level);
        }
        y_min = std::floor((lo - 5.0) / 5.0) * 5.0;
        y_max = std::ceil((hi + 5.0) / 5.0) * 5.0;
        if (y_max - y_min < 20.0) {
            y_max = y_min + 20.0;
        }
    }
    const double y_span = std::max(1e-6, y_max - y_min);
    auto xOf = [&](double khz) {
        return plot_min.x + plot_w * static_cast<float>(std::clamp((khz - x_min) / x_span, 0.0, 1.0));
    };
    auto yOf = [&](double level) {
        return plot_max.y - plot_h * static_cast<float>(std::clamp((level - y_min) / y_span, 0.0, 1.0));
    };
    for (int i = 0; i <= 4; ++i) {
        const float gx = plot_min.x + plot_w * static_cast<float>(i) / 4.0f;
        const float gy = plot_min.y + plot_h * static_cast<float>(i) / 4.0f;
        dl->AddLine(ImVec2(gx, plot_min.y), ImVec2(gx, plot_max.y),
                    IM_COL32(30, 40, 50, 150));
        dl->AddLine(ImVec2(plot_min.x, gy), ImVec2(plot_max.x, gy),
                    IM_COL32(30, 40, 50, 150));
        const double f = x_min + x_span * static_cast<double>(i) / 4.0;
        char label[32];
        if (x_max >= 1000.0) {
            std::snprintf(label, sizeof(label), "%.3f", f / 1000.0);
        } else {
            std::snprintf(label, sizeof(label), "%.0f", f);
        }
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const float lx = std::clamp(gx - ts.x / 2.0f, p0.x + 2.0f, p1.x - ts.x - 2.0f);
        dl->AddText(ImVec2(lx, p1.y - ts.y - 1.0f), IM_COL32(111, 131, 148, 255), label);
    }
    {
        char label[32];
        std::snprintf(label, sizeof(label), "%.0f dBf", y_max);
        dl->AddText(ImVec2(plot_min.x + 2, plot_min.y + 1),
                    IM_COL32(111, 131, 148, 220), label);
        std::snprintf(label, sizeof(label), "%.0f dBf", y_min);
        dl->AddText(ImVec2(plot_min.x + 2, plot_max.y - 13),
                    IM_COL32(111, 131, 148, 220), label);
    }

    if (!pts.empty()) {
        std::vector<const protocol::ScanPoint*> visible;
        for (const auto& pt : pts) {
            if (static_cast<double>(pt.freq_khz) >= x_min &&
                static_cast<double>(pt.freq_khz) <= x_max) {
                visible.push_back(&pt);
            }
        }
        const ImU32 fill_color = IM_COL32(54, 169, 255, 36);
        for (size_t i = 1; i < visible.size(); ++i) {
            const ImVec2 a(xOf(visible[i - 1]->freq_khz), yOf(visible[i - 1]->level));
            const ImVec2 b(xOf(visible[i]->freq_khz), yOf(visible[i]->level));
            dl->AddQuadFilled(ImVec2(a.x, plot_max.y), a, b, ImVec2(b.x, plot_max.y),
                              fill_color);
            dl->AddLine(a, b, IM_COL32(72, 190, 220, 255), 1.6f);
        }
        for (const auto& pt : visible) {
            const ImVec2 p(xOf(pt->freq_khz), yOf(pt->level));
            dl->AddCircleFilled(p, 2.0f, IM_COL32(80, 225, 190, 255));
        }
        if (radio_.has_scan_peak &&
            static_cast<double>(radio_.scan_peak.freq_khz) >= x_min &&
            static_cast<double>(radio_.scan_peak.freq_khz) <= x_max) {
            const ImVec2 pp(xOf(radio_.scan_peak.freq_khz), yOf(radio_.scan_peak.level));
            dl->AddCircle(pp, 5.0f, IM_COL32(255, 210, 63, 255), 0, 1.5f);
            char label[64];
            if (radio_.scan_peak.freq_khz >= 1000) {
                std::snprintf(label, sizeof(label), "Peak %.3f MHz %.1f dBf",
                              static_cast<double>(radio_.scan_peak.freq_khz) / 1000.0,
                              radio_.scan_peak.level);
            } else {
                std::snprintf(label, sizeof(label), "Peak %u kHz %.1f dBf",
                              radio_.scan_peak.freq_khz, radio_.scan_peak.level);
            }
            dl->AddText(ImVec2(std::min(pp.x + 6.0f, plot_max.x - 140.0f),
                               std::max(plot_min.y, pp.y - 14.0f)),
                        IM_COL32(255, 210, 63, 255), label);
        }
    }
    if (scan_hover_freq_khz_ >= x_min && scan_hover_freq_khz_ <= x_max) {
        const double hf = scan_hover_freq_khz_;
        double bw_khz = 0.0;
        if (scan_bw_khz_ > 0) {
            bw_khz = static_cast<double>(scan_bw_khz_);
        } else if (radio_.demod == protocol::Demod::AM ||
                   radio_.demod == protocol::Demod::NFM ||
                   radio_.demod == protocol::Demod::SAM ||
                   radio_.demod == protocol::Demod::CW ||
                   radio_.demod == protocol::Demod::RTTY ||
                   radio_.demod == protocol::Demod::PSK) {
            bw_khz = 3.0;
        } else if (radio_.bw_khz > 0) {
            bw_khz = static_cast<double>(radio_.bw_khz);
        }
        const float hx = xOf(hf);
        if (bw_khz > 0.0) {
            const float bx0 = xOf(hf - bw_khz / 2.0);
            const float bx1 = xOf(hf + bw_khz / 2.0);
            dl->AddRectFilled(ImVec2(std::min(bx0, bx1), plot_min.y),
                              ImVec2(std::max(bx0, bx1), plot_max.y),
                              IM_COL32(255, 255, 255, 32));
        }
        dl->AddLine(ImVec2(hx, plot_min.y), ImVec2(hx, plot_max.y),
                    IM_COL32(255, 82, 82, 220), 1.0f);
        double nearest_y = plot_min.y + 16.0;
        protocol::ScanPoint near;
        if (engine::nearestScanPoint(pts, hf, &near)) {
            nearest_y = yOf(near.level) - 4.0;
        }
        const float apex_y = std::max(plot_min.y + 18.0f, static_cast<float>(nearest_y));
        dl->AddTriangleFilled(ImVec2(hx, apex_y), ImVec2(hx - 5, apex_y - 8),
                              ImVec2(hx + 5, apex_y - 8), IM_COL32(255, 210, 63, 255));
        char label[32];
        if (hf >= 1000.0) {
            std::snprintf(label, sizeof(label), "%.3f MHz", hf / 1000.0);
        } else {
            std::snprintf(label, sizeof(label), "%.1f kHz", hf);
        }
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const float lx = std::clamp(hx - ts.x / 2.0f, p0.x + 3.0f, p1.x - ts.x - 3.0f);
        dl->AddText(ImVec2(lx, apex_y - 22.0f), IM_COL32(255, 210, 63, 255), label);
    } else if (pts.empty()) {
        dl->AddText(ImVec2(p0.x + 8, p0.y + 8), IM_COL32(110, 122, 134, 255),
                    "No scan data yet");
    }
}

void DesktopApp::saveFavorites()
{
    if (!favorites_.save("tef-console-favorites.json")) {
        status_message_ = "Failed to save tef-console-favorites.json";
    }
}

void DesktopApp::applyFavorite(const engine::FavoriteItem& item)
{
    auto& radio = engine_.radio();
    protocol::Band band = protocol::Band::FM;
    if (item.freq_khz >= 150 && item.freq_khz <= 300) {
        band = protocol::Band::LW;
    } else if (item.freq_khz >= 520 && item.freq_khz <= 1710) {
        band = protocol::Band::MW;
    } else if (item.freq_khz > 1710 && item.freq_khz <= 30000) {
        band = protocol::Band::SW;
    } else if (item.freq_khz >= 46000 && item.freq_khz < 108000) {
        band = (item.freq_khz >= 65000 && item.freq_khz <= 74000) ? protocol::Band::OIRT
                                                                 : protocol::Band::FM;
    } else if (item.freq_khz >= 108000 && item.freq_khz <= 137000 &&
               (item.demod == protocol::Demod::AM || item.demod == protocol::Demod::NFM)) {
        band = protocol::Band::AIR;
    } else if (item.freq_khz >= 46000) {
        band = protocol::Band::FM;
    } else {
        band = protocol::Band::SW;
    }
    if (radio_.raw_mode != protocol::RawMode::Off) {
        radio.setExtMode(item.demod);
    }
    radio.setExtBand(band);
    radio.setExtMode(item.demod);
    if (item.freq_khz > 0) {
        radio.setExtTuneHz(item.freq_khz * 1000U);
    }
    if (item.fine_10hz > 0) {
        radio.setFine(item.fine_10hz);
    }
    if (item.bandwidth > 0) {
        radio.setBandwidth(item.bandwidth);
    }
    radio.setNarrowPitch(item.narrow_pitch_hz);
    freq_khz_ = static_cast<int>(item.freq_khz);
    last_snapshot_freq_ = freq_khz_;
    has_last_snapshot_freq_ = true;
    band_index_ = static_cast<int>(band);
    demod_index_ = engine::signalPresetIndex(protocol::RawMode::Off, item.demod);
    fine_10hz_ = item.fine_10hz;
    narrow_pitch_ = item.narrow_pitch_hz;
    status_message_ = "Tuned favorite: " + item.name;
}

void DesktopApp::drawFavoritesPanel()
{
    ImGui::SeparatorText(tr("Favorites", "收藏夹"));
    std::vector<engine::FavoriteCategory> all_categories;
    all_categories.push_back({"broadcast", "Broadcast"});
    all_categories.push_back({"ham", "HAM"});
    for (const auto& category : favorites_.categories()) {
        all_categories.push_back(category);
    }
    fav_category_index_ =
        std::clamp(fav_category_index_, 0, static_cast<int>(all_categories.size()) - 1);
    fav_filter_index_ =
        std::clamp(fav_filter_index_, 0, static_cast<int>(all_categories.size()));

    ImGui::SetNextItemWidth(150);
    ImGui::Combo("Category", &fav_category_index_, [](void* data, int idx) {
        auto* list = static_cast<std::vector<engine::FavoriteCategory>*>(data);
        return idx >= 0 && idx < static_cast<int>(list->size())
                   ? (*list)[static_cast<size_t>(idx)].name.c_str()
                   : "";
    }, &all_categories, static_cast<int>(all_categories.size()));
    ImGui::SameLine();
    ImGui::SetNextItemWidth(150);
    ImGui::InputText("Name", fav_name_, sizeof(fav_name_));
    if (ImGui::Button(tr("Add current", "添加当前"))) {
        engine::FavoriteItem item;
        item.category = all_categories[static_cast<size_t>(fav_category_index_)].id;
        item.name = fav_name_;
        item.freq_khz = radio_.freq_khz > 0 ? radio_.freq_khz
                                            : static_cast<uint32_t>(std::max(0, freq_khz_));
        item.demod = radio_.demod;
        item.bandwidth = radio_.bandwidth;
        item.fine_10hz = fine_10hz_;
        item.narrow_pitch_hz = narrow_pitch_;
        if (favorites_.addItem(item)) {
            saveFavorites();
            fav_name_[0] = '\0';
            status_message_ = "Favorite added";
        }
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(100);
    ImGui::InputText("New cat", fav_new_category_, sizeof(fav_new_category_));
    ImGui::SameLine();
    if (ImGui::Button(tr("Add cat", "新建分类")) && fav_new_category_[0] != '\0') {
        if (favorites_.addCategory(fav_new_category_)) {
            saveFavorites();
            fav_new_category_[0] = '\0';
        }
    }
    ImGui::SetNextItemWidth(150);
    ImGui::Combo("Filter", &fav_filter_index_, [](void* data, int idx) {
        auto* list = static_cast<std::vector<engine::FavoriteCategory>*>(data);
        if (idx == 0) {
            return "All";
        }
        if (idx > 0 && idx <= static_cast<int>(list->size())) {
            return (*list)[static_cast<size_t>(idx - 1)].name.c_str();
        }
        return "";
    }, &all_categories, static_cast<int>(all_categories.size()) + 1);
    ImGui::SameLine();
    if (fav_filter_index_ > 0 && fav_filter_index_ <= static_cast<int>(all_categories.size())) {
        const std::string filter_id =
            all_categories[static_cast<size_t>(fav_filter_index_ - 1)].id;
        if (filter_id != "broadcast" && filter_id != "ham") {
            if (ImGui::SmallButton(tr("Delete category", "删除分类"))) {
                if (favorites_.deleteCategory(filter_id)) {
                    saveFavorites();
                    fav_filter_index_ = 0;
                }
            }
        }
    }

    ImGui::BeginChild("fav_list", ImVec2(0, 120), ImGuiChildFlags_Border);
    const auto& items = favorites_.items();
    if (items.empty()) {
        ImGui::TextDisabled("No favorites yet.");
    }
    std::string remove_id;
    const std::string filter_id =
        fav_filter_index_ > 0
            ? all_categories[static_cast<size_t>(fav_filter_index_ - 1)].id
            : std::string();
    for (const engine::FavoriteItem& item : items) {
        if (!filter_id.empty() && item.category != filter_id) {
            continue;
        }
        ImGui::PushID(item.id.c_str());
        if (ImGui::SmallButton("Tune")) {
            applyFavorite(item);
        }
        ImGui::SameLine();
        char label[160];
        if (item.freq_khz >= 1000) {
            std::snprintf(label, sizeof(label), "%s  [%s]  %.3f MHz %s", item.name.c_str(),
                          favorites_.categoryName(item.category).c_str(),
                          static_cast<double>(item.freq_khz) / 1000.0,
                          protocol::demodName(item.demod));
        } else {
            std::snprintf(label, sizeof(label), "%s  [%s]  %u kHz %s", item.name.c_str(),
                          favorites_.categoryName(item.category).c_str(), item.freq_khz,
                          protocol::demodName(item.demod));
        }
        ImGui::TextUnformatted(label);
        ImGui::SameLine();
        if (ImGui::SmallButton("Del")) {
            remove_id = item.id;
        }
        ImGui::PopID();
    }
    if (!remove_id.empty()) {
        favorites_.removeItem(remove_id);
        saveFavorites();
    }
    ImGui::EndChild();
}

void DesktopApp::drawSpectrumPanel()
{
    ImGui::SeparatorText(tr("Audio Spectrum & Waterfall", "音频频谱与瀑布"));
    auto spec = engine_.spectrum().snapshot();
    static const int kRangeValues[] = {2000, 4000, 6000, 12000, 24000};
    static const char* const kRangeNames[] = {"0-2 kHz", "0-4 kHz", "0-6 kHz", "0-12 kHz",
                                              "0-24 kHz"};
    wf_range_index_ = std::clamp(wf_range_index_, 0, 4);
    ImGui::SetNextItemWidth(110);
    ImGui::Combo("Range", &wf_range_index_, kRangeNames, 5);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(130);
    ImGui::SliderInt("Gain dB", &wf_gain_db_, -20, 40);
    ImGui::SameLine();
    ImGui::Checkbox("FT8 slots", &wf_mark_ft8_);
    ImGui::SameLine();
    ImGui::Checkbox("WSPR slots", &wf_mark_wspr_);
    if (wf_marker_hz_ > 0) {
        ImGui::SameLine();
        if (ImGui::Button("Clear marker")) {
            wf_marker_hz_ = 0;
        }
    }
    const float max_freq = static_cast<float>(kRangeValues[wf_range_index_]);
    ImGui::Text("FFT %d @ %.0f Hz   Peak %.1f dB @ %.0f Hz   Marker: %s", spec.fft_size,
                spec.sample_rate, spec.peak_db, spec.peak_freq_hz,
                wf_marker_hz_ > 0 ? (std::to_string(wf_marker_hz_) + " Hz").c_str() : "--");

    ImVec2 avail = ImGui::GetContentRegionAvail();
    ImVec2 spec_size(avail.x, 140.0f);
    if (spec_size.x < 20.0f) {
        return;
    }
    int visible_cols = spec.waterfall_cols;
    if (spec.frequencies_hz.size() == static_cast<size_t>(spec.waterfall_cols) &&
        spec.waterfall_cols > 0) {
        visible_cols = 0;
        for (float f : spec.frequencies_hz) {
            if (f <= max_freq) {
                ++visible_cols;
            }
        }
        visible_cols = std::max(2, std::min(visible_cols, spec.waterfall_cols));
    }
    const float max_bin_freq =
        visible_cols > 1 && spec.frequencies_hz.size() >= static_cast<size_t>(visible_cols)
            ? spec.frequencies_hz[static_cast<size_t>(visible_cols - 1)]
            : max_freq;
    const float freq_scale = max_bin_freq > 1.0f ? max_bin_freq : max_freq;

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(spec_size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + spec_size.x, p0.y + spec_size.y),
                      IM_COL32(10, 14, 18, 255), 4.0f);
    dl->AddRect(p0, ImVec2(p0.x + spec_size.x, p0.y + spec_size.y),
                IM_COL32(45, 55, 65, 255), 4.0f);
    for (int i = 1; i <= 3; ++i) {
        const float x = p0.x + spec_size.x * static_cast<float>(i) / 4.0f;
        dl->AddLine(ImVec2(x, p0.y + 1), ImVec2(x, p0.y + spec_size.y - 1),
                    IM_COL32(28, 36, 44, 180));
    }
    if (spec.bins_db.size() >= 2 && !spec.frequencies_hz.empty()) {
        const float min_db = -110.0f + static_cast<float>(wf_gain_db_) * 0.5f;
        const float max_db = 0.0f + static_cast<float>(wf_gain_db_) * 0.5f;
        const size_t bins = std::min(spec.bins_db.size(), spec.frequencies_hz.size());
        bool first = true;
        ImVec2 prev;
        for (size_t i = 1; i < bins; ++i) {
            const float f = spec.frequencies_hz[i];
            if (f > freq_scale) {
                break;
            }
            const float x = p0.x + spec_size.x * (f / freq_scale);
            const float y = p0.y + spec_size.y - 3 -
                            (spec_size.y - 10) * levelToNorm(spec.bins_db[i], min_db, max_db);
            ImVec2 cur(x, y);
            if (!first) {
                dl->AddLine(prev, cur, IM_COL32(58, 210, 159, 255), 1.4f);
            }
            first = false;
            prev = cur;
        }
        char label[32];
        std::snprintf(label, sizeof(label), "%.1f kHz", static_cast<double>(freq_scale) / 1000.0);
        dl->AddText(ImVec2(p0.x + spec_size.x - 62, p0.y + spec_size.y - 15),
                    IM_COL32(111, 131, 148, 255), label);
        dl->AddText(ImVec2(p0.x + 4, p0.y + spec_size.y - 15),
                    IM_COL32(111, 131, 148, 255), "0 Hz");
    } else {
        dl->AddText(ImVec2(p0.x + 8, p0.y + 8), IM_COL32(110, 122, 134, 255),
                    "Start audio capture to see spectrum");
    }

    ImVec2 wf_size(avail.x, 140.0f);
    if (wf_size.x < 20.0f) {
        return;
    }
    ImVec2 w0 = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(w0);
    ImGui::InvisibleButton("waterfall_interact", wf_size);
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(w0, ImVec2(w0.x + wf_size.x, w0.y + wf_size.y),
                      IM_COL32(8, 11, 15, 255), 4.0f);
    dl->AddRect(w0, ImVec2(w0.x + wf_size.x, w0.y + wf_size.y),
                IM_COL32(45, 55, 65, 255), 4.0f);
    const bool have_wf = spec.waterfall_rows > 0 && spec.waterfall_cols > 1 &&
                         visible_cols >= 2 &&
                         spec.waterfall_db.size() >=
                             static_cast<size_t>(spec.waterfall_rows) *
                                 static_cast<size_t>(spec.waterfall_cols);
    if (have_wf) {
        const int rows = spec.waterfall_rows;
        const int cols = visible_cols;
        const bool dims_changed = wf_tex_cols_ != cols || wf_tex_rows_ != rows;
        const uint64_t now = nowMs();
        const bool frame_changed = wf_tex_frame_ != spec.frames_analyzed;
        if (dims_changed || (frame_changed && now - wf_tex_last_upload_ms_ >= 30U)) {
            wf_rgba_scratch_.resize(static_cast<size_t>(rows) * static_cast<size_t>(cols) * 4U);
            const float lo = -100.0f - static_cast<float>(wf_gain_db_);
            const float hi = -static_cast<float>(wf_gain_db_);
            for (int r = 0; r < rows; ++r) {
                const size_t src_row = static_cast<size_t>(r) *
                                       static_cast<size_t>(spec.waterfall_cols);
                for (int c = 0; c < cols; ++c) {
                    const float db = spec.waterfall_db[src_row + static_cast<size_t>(c)];
                    const ImU32 color = heatColor(db, lo, hi);
                    uint8_t* dst = wf_rgba_scratch_.data() +
                                   (static_cast<size_t>(r) * static_cast<size_t>(cols) +
                                    static_cast<size_t>(c)) *
                                       4U;
                    dst[0] = static_cast<uint8_t>(color & 0xFFU);
                    dst[1] = static_cast<uint8_t>((color >> 8) & 0xFFU);
                    dst[2] = static_cast<uint8_t>((color >> 16) & 0xFFU);
                    dst[3] = 255;
                }
            }
            if (waterfall_texture_ == 0) {
                glGenTextures(1, &waterfall_texture_);
            }
            glBindTexture(GL_TEXTURE_2D, waterfall_texture_);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, cols, rows, 0, GL_RGBA,
                         GL_UNSIGNED_BYTE, wf_rgba_scratch_.data());
            wf_tex_cols_ = cols;
            wf_tex_rows_ = rows;
            wf_tex_frame_ = spec.frames_analyzed;
            wf_tex_last_upload_ms_ = now;
        }
        if (waterfall_texture_ != 0) {
            dl->AddImage(reinterpret_cast<ImTextureID>(
                             static_cast<uintptr_t>(waterfall_texture_)),
                         w0, ImVec2(w0.x + wf_size.x, w0.y + wf_size.y),
                         ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
        }

        // FT8 / WSPR slot marker lines aligned to waterfall row timestamps.
        const bool have_times =
            spec.waterfall_times_ms.size() == static_cast<size_t>(rows) && rows >= 2 &&
            spec.waterfall_times_ms.back() > spec.waterfall_times_ms.front() + 1000U;
        if (have_times && (wf_mark_ft8_ || wf_mark_wspr_)) {
            const uint64_t newest = spec.waterfall_times_ms.back();
            const uint64_t oldest = spec.waterfall_times_ms.front();
            const uint64_t now_utc = nowUtcMs();
            auto drawSlots = [&](uint64_t period, uint64_t offset, const char* label,
                                 ImU32 color, int max_lines) {
                uint64_t t = now_utc >= offset
                                 ? ((now_utc - offset) / period) * period + offset
                                 : 0;
                for (int i = 0; i < max_lines && t >= oldest; ++i) {
                    if (t <= newest) {
                        const double frac = static_cast<double>(newest - t) /
                                            static_cast<double>(newest - oldest);
                        const float y = w0.y + static_cast<float>(frac) * wf_size.y;
                        if (y >= w0.y + 1 && y <= w0.y + wf_size.y - 1) {
                            drawDashedLine(dl, ImVec2(w0.x + 1, y),
                                           ImVec2(w0.x + wf_size.x - 1, y), color, 5.0f,
                                           3.0f);
                            const std::string text =
                                std::string(label) + " " + utcHmsText(t) + " UTC";
                            dl->AddText(ImVec2(w0.x + wf_size.x - 126, y - 12), color,
                                        text.c_str());
                        }
                    }
                    if (t < period) {
                        break;
                    }
                    t -= period;
                }
            };
            if (wf_mark_ft8_) {
                drawSlots(15000U, 0U, "FT8", IM_COL32(61, 220, 132, 235), 12);
            }
            if (wf_mark_wspr_) {
                drawSlots(120000U, 1000U, "WSPR", IM_COL32(90, 176, 255, 235), 6);
            }
        }
    } else {
        dl->AddText(ImVec2(w0.x + 8, w0.y + 8), IM_COL32(110, 122, 134, 255),
                    "Start audio capture to see waterfall");
    }

    // Hover cursor, click marker and click-to-tune for decoder tone params.
    wf_hover_hz_ = -1.0f;
    if (hovered && wf_size.x > 0.0f) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const float frac = std::clamp((mouse.x - w0.x) / wf_size.x, 0.0f, 1.0f);
        const float hz = frac * freq_scale;
        wf_hover_hz_ = hz;
        if (clicked) {
            const int marker = std::clamp(static_cast<int>(std::lround(hz)), 0, 24000);
            wf_marker_hz_ = marker;
            const decode::DecoderMode mode = engine_.decoders().activeMode();
            if (mode == decode::DecoderMode::CW) {
                cw_tone_hz_ = std::clamp(marker, 300, 1500);
                engine_.decoders().configureCw(cw_tone_hz_, cw_wpm_);
            } else if (mode == decode::DecoderMode::PSK31) {
                psk_tone_hz_ = std::clamp(marker, 200, 4000);
                engine_.decoders().configurePsk31(psk_tone_hz_, psk_auto_tone_, psk_afc_,
                                                  psk_invert_);
            } else if (mode == decode::DecoderMode::RTTY) {
                const int shift = std::max(10, std::abs(rtty_space_hz_ - rtty_mark_hz_));
                rtty_mark_hz_ = std::clamp(marker - shift / 2, 200, 4000);
                rtty_space_hz_ = std::clamp(marker + shift / 2, 200, 4000);
                static const double kBauds[] = {45.45, 50.0, 75.0, 110.0};
                engine_.decoders().configureRtty(
                    static_cast<double>(rtty_mark_hz_),
                    static_cast<double>(rtty_space_hz_),
                    kBauds[std::clamp(rtty_baud_index_, 0, 3)], rtty_reverse_);
            } else if (mode == decode::DecoderMode::NAVTEX) {
                const int shift = std::max(10, std::abs(navtex_space_hz_ - navtex_mark_hz_));
                navtex_mark_hz_ = std::clamp(marker - shift / 2, 200, 5000);
                navtex_space_hz_ = std::clamp(marker + shift / 2, 200, 5000);
                engine_.decoders().configureNavtex(navtex_mark_hz_, navtex_space_hz_,
                                                   navtex_auto_tone_, navtex_invert_);
            }
            status_message_ = "Audio marker " + std::to_string(marker) + " Hz";
        }
    }
    const ImVec2 total_min(p0.x, p0.y);
    const ImVec2 total_max(w0.x + wf_size.x, w0.y + wf_size.y);
    if (wf_marker_hz_ > 0 && static_cast<float>(wf_marker_hz_) <= freq_scale && wf_size.x > 0) {
        const float x = p0.x + spec_size.x * (static_cast<float>(wf_marker_hz_) / freq_scale);
        drawDashedLine(dl, ImVec2(x, total_min.y + 1), ImVec2(x, total_max.y - 1),
                       IM_COL32(255, 210, 63, 220), 4.0f, 3.0f);
        const std::string label = std::to_string(wf_marker_hz_) + " Hz";
        dl->AddText(ImVec2(std::min(x + 3.0f, total_max.x - 60.0f), total_min.y + 2),
                    IM_COL32(255, 210, 63, 255), label.c_str());
    }
    if (wf_hover_hz_ >= 0.0f && wf_size.x > 0) {
        const float x = p0.x + spec_size.x * (wf_hover_hz_ / freq_scale);
        drawDashedLine(dl, ImVec2(x, total_min.y + 1), ImVec2(x, total_max.y - 1),
                       IM_COL32(180, 210, 240, 140), 3.0f, 3.0f);
        char label[32];
        std::snprintf(label, sizeof(label), "%.0f Hz", static_cast<double>(wf_hover_hz_));
        dl->AddText(ImVec2(std::min(x + 4.0f, total_max.x - 54.0f), total_max.y - 15),
                    IM_COL32(180, 210, 240, 220), label);
    }
}

void DesktopApp::drawAudioPanel()
{
    ImGui::SeparatorText(tr("Audio Capture / Monitor / Recorder", "音频采集 / 监听 / 录音"));
    auto snap = engine_.audio().snapshot();
    ImGui::Text("Capture: %s   Monitor: %s", snap.running ? "running" : "stopped",
                snap.monitor_available ? (snap.monitor_enabled ? "on" : "muted") : "unavailable");

    auto applyDeviceSelection = [&]() {
        if (snap.running && !engine_.isRecording()) {
            engine_.stopAudio();
            const std::string in_id =
                inputs_.empty() ? "" : inputs_[static_cast<size_t>(input_index_)].id;
            const std::string out_id =
                outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
            if (!engine_.startAudio(in_id, out_id)) {
                audio_error_ = engine_.audio().lastError();
            } else {
                audio_error_.clear();
            }
        }
    };
    if (ImGui::Button(tr("Refresh Audio", "刷新音频"))) {
        if (refreshDevices()) {
            status_message_ = "Audio devices refreshed (" +
                              std::to_string(inputs_.size()) + " in / " +
                              std::to_string(outputs_.size()) + " out)";
        }
    }
    ImGui::SameLine();
    if (!snap.running) {
        if (ImGui::Button(tr("Start Audio", "开始采集"))) {
            audio_prefs_.input_id =
                inputs_.empty() ? "" : inputs_[static_cast<size_t>(input_index_)].id;
            audio_prefs_.output_id =
                outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
            audio_prefs_.monitor_enabled = monitor_enabled_;
            audio_prefs_.monitor_volume = monitor_volume_;
            persistAudioPrefs();
            if (!engine_.startAudio(audio_prefs_.input_id, audio_prefs_.output_id)) {
                audio_error_ = engine_.audio().lastError();
            } else {
                audio_error_.clear();
            }
        }
    } else {
        if (ImGui::Button(tr("Stop Audio", "停止采集"))) {
            engine_.stopAudio();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button(snap.running ? tr("Stop Monitor", "停止监听")
                                   : tr("Start Monitor", "开始监听"))) {
        monitor_enabled_ = !snap.monitor_enabled;
        engine_.audio().setMonitorEnabled(monitor_enabled_);
        engine_.audio().setMonitorVolume(monitor_volume_);
        audio_prefs_.monitor_enabled = monitor_enabled_;
        persistAudioPrefs();
    }

    if (!inputs_.empty()) {
        if (ImGui::Combo("Input", &input_index_, [](void* data, int idx) {
                auto* list = static_cast<std::vector<audio::AudioDeviceInfo>*>(data);
                return idx >= 0 && idx < static_cast<int>(list->size())
                           ? (*list)[static_cast<size_t>(idx)].name.c_str()
                           : "";
            }, &inputs_, static_cast<int>(inputs_.size()))) {
            audio_prefs_.input_id = inputs_[static_cast<size_t>(input_index_)].id;
            persistAudioPrefs();
            applyDeviceSelection();
        }
    }
    if (!outputs_.empty()) {
        if (ImGui::Combo("Output", &output_index_, [](void* data, int idx) {
                auto* list = static_cast<std::vector<audio::AudioDeviceInfo>*>(data);
                return idx >= 0 && idx < static_cast<int>(list->size())
                           ? (*list)[static_cast<size_t>(idx)].name.c_str()
                           : "";
            }, &outputs_, static_cast<int>(outputs_.size()))) {
            audio_prefs_.output_id = outputs_[static_cast<size_t>(output_index_)].id;
            persistAudioPrefs();
            applyDeviceSelection();
        }
    }
    if (ImGui::SliderFloat("Monitor Volume", &monitor_volume_, 0.0f, 1.5f, "%.2f")) {
        engine_.audio().setMonitorVolume(monitor_volume_);
        audio_prefs_.monitor_volume = monitor_volume_;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        persistAudioPrefs();
    }
    if (ImGui::Checkbox("Monitor enabled", &monitor_enabled_)) {
        engine_.audio().setMonitorEnabled(monitor_enabled_);
        audio_prefs_.monitor_enabled = monitor_enabled_;
        persistAudioPrefs();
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

    ImGui::SeparatorText(tr("Recording", "录音"));
    ImGui::SetNextItemWidth(-120.0f);
    ImGui::InputText("##recpath", record_path_, sizeof(record_path_));
    ImGui::SameLine();
    if (engine_.isRecording()) {
        if (ImGui::Button(tr("Stop Rec", "停止录音"))) {
            engine_.stopRecording();
        }
    } else {
        if (ImGui::Button(tr("Record", "开始录音"))) {
            audio_error_.clear();
            engine_.recorder().configureGate(rec_gate_enabled_,
                                             static_cast<double>(rec_gate_threshold_db_),
                                             static_cast<double>(rec_gate_hold_sec_) * 1000.0);
            if (!engine_.startRecording(record_path_)) {
                audio_error_ = engine_.recorder().lastError();
            }
        }
    }
    bool gate_changed = ImGui::Checkbox(tr("Mute-pause gate", "静音暂停"), &rec_gate_enabled_);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    if (ImGui::InputInt("dBFS", &rec_gate_threshold_db_, 1, 5)) {
        rec_gate_threshold_db_ = std::clamp(rec_gate_threshold_db_, -80, 0);
        gate_changed = true;
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(80);
    if (ImGui::InputFloat("Hold s", &rec_gate_hold_sec_, 0.1f, 1.0f, "%.1f")) {
        rec_gate_hold_sec_ = std::clamp(rec_gate_hold_sec_, 0.0f, 10.0f);
        gate_changed = true;
    }
    if (gate_changed) {
        engine_.recorder().configureGate(rec_gate_enabled_,
                                         static_cast<double>(rec_gate_threshold_db_),
                                         static_cast<double>(rec_gate_hold_sec_) * 1000.0);
    }
    ImGui::TextDisabled("Format: WAV PCM16 stereo (record_format=wav; MP3 export disabled — no encoder vendored)");
    const auto& rec = engine_.recorder();
    if (engine_.isRecording()) {
        const std::string time_text = formatRecTime(rec.elapsedSeconds());
        if (rec.gatePaused()) {
            ImGui::TextColored(ImVec4(0.95f, 0.70f, 0.25f, 1.0f),
                               "Recording PAUSED: %.1f dBFS < %.0f dBFS  [%s] skipped %llu",
                               rec.lastLevelDb(), rec.gateThresholdDb(), time_text.c_str(),
                               static_cast<unsigned long long>(rec.framesSkipped()));
        } else if (rec.gateEnabled()) {
            ImGui::Text("Recording %s  %.1f dBFS  gate %.0f dBFS / hold %.1f s  frames %llu",
                        time_text.c_str(), rec.lastLevelDb(), rec.gateThresholdDb(),
                        rec.gateHoldMs() / 1000.0,
                        static_cast<unsigned long long>(rec.framesWritten()));
        } else {
            ImGui::Text("Recording %s  %.1f dBFS  frames %llu", time_text.c_str(),
                        rec.lastLevelDb(),
                        static_cast<unsigned long long>(rec.framesWritten()));
        }
        if (!rec.gateEnabled() || !rec.gatePaused()) {
            ImGui::TextDisabled("Skipped frames: %llu",
                                static_cast<unsigned long long>(rec.framesSkipped()));
        }
    }
}

void DesktopApp::exportDecoderText(int format)
{
    const decode::DecoderMode mode = engine_.decoders().activeMode();
    const std::string text = engine_.decoders().text();
    const std::string path = format == 0 ? "tef-console-decode.txt"
                           : format == 1 ? "tef-console-decode.csv"
                                         : "tef-console-decode.json";
    std::string content;
    if (format == 0) {
        content = std::string("# decoder: ") + decode::decoderModeId(mode) + "\n" + text;
        if (!radio_.decoder_text.empty()) {
            content += "\n# firmware @DEC (" + radio_.decoder_mode + ")\n" + radio_.decoder_text;
        }
    } else if (format == 1) {
        content = "source,text\n";
        auto addLines = [&content](const std::string& source, const std::string& block) {
            size_t start = 0;
            while (start <= block.size()) {
                size_t end = block.find('\n', start);
                if (end == std::string::npos) {
                    end = block.size();
                }
                const std::string line = block.substr(start, end - start);
                if (!line.empty()) {
                    content += csvEscape(source) + "," + csvEscape(line) + "\n";
                }
                if (end == block.size()) {
                    break;
                }
                start = end + 1;
            }
        };
        addLines(std::string("decoder:") + decode::decoderModeId(mode), text);
        if (!radio_.decoder_text.empty()) {
            addLines(std::string("firmware:") + radio_.decoder_mode, radio_.decoder_text);
        }
    } else {
        content = "{\n";
        content += "  \"decoder_mode\": \"" +
                   jsonEscape(decode::decoderModeId(mode)) + "\",\n";
        content += "  \"decoder_name\": \"" +
                   jsonEscape(decode::decoderModeName(mode)) + "\",\n";
        content += "  \"text\": \"" + jsonEscape(text) + "\",\n";
        content += "  \"firmware_mode\": \"" + jsonEscape(radio_.decoder_mode) +
                   "\",\n";
        content += "  \"firmware_text\": \"" + jsonEscape(radio_.decoder_text) +
                   "\"\n}\n";
    }
    if (writeTextFile(path, content)) {
        status_message_ = "Exported " + path;
    } else {
        status_message_ = "Export failed: " + path;
    }
}

void DesktopApp::drawDecoderParameters(decode::DecoderMode mode)
{
    if (mode == decode::DecoderMode::CW) {
        ImGui::SeparatorText("CW parameters");
        ImGui::SetNextItemWidth(120);
        bool changed = ImGui::SliderInt("Tone Hz", &cw_tone_hz_, 300, 1500);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(120);
        changed |= ImGui::SliderInt("WPM", &cw_wpm_, 5, 60);
        if (changed) {
            engine_.decoders().configureCw(cw_tone_hz_, cw_wpm_);
        }
    } else if (mode == decode::DecoderMode::RTTY) {
        ImGui::SeparatorText("RTTY parameters");
        ImGui::SetNextItemWidth(110);
        bool changed = ImGui::InputInt("Mark Hz", &rtty_mark_hz_, 5, 50);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110);
        changed |= ImGui::InputInt("Space Hz", &rtty_space_hz_, 5, 50);
        rtty_mark_hz_ = std::clamp(rtty_mark_hz_, 200, 4000);
        rtty_space_hz_ = std::clamp(rtty_space_hz_, 200, 4000);
        static const char* const kBaudNames[] = {"45.45", "50", "75", "110"};
        static const double kBaudValues[] = {45.45, 50.0, 75.0, 110.0};
        rtty_baud_index_ = std::clamp(rtty_baud_index_, 0, 3);
        ImGui::SetNextItemWidth(100);
        changed |= ImGui::Combo("Baud", &rtty_baud_index_, kBaudNames, 4);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Reverse bits", &rtty_reverse_);
        if (changed) {
            engine_.decoders().configureRtty(
                static_cast<double>(rtty_mark_hz_), static_cast<double>(rtty_space_hz_),
                kBaudValues[rtty_baud_index_], rtty_reverse_);
        }
    } else if (mode == decode::DecoderMode::PSK31) {
        ImGui::SeparatorText("PSK31 parameters");
        ImGui::SetNextItemWidth(120);
        bool changed = ImGui::SliderInt("Tone Hz", &psk_tone_hz_, 200, 4000);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Auto tone", &psk_auto_tone_);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("AFC", &psk_afc_);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Invert", &psk_invert_);
        if (changed) {
            engine_.decoders().configurePsk31(psk_tone_hz_, psk_auto_tone_, psk_afc_,
                                              psk_invert_);
        }
    } else if (mode == decode::DecoderMode::NAVTEX) {
        ImGui::SeparatorText("NAVTEX parameters");
        ImGui::SetNextItemWidth(110);
        bool changed = ImGui::InputInt("Mark Hz", &navtex_mark_hz_, 5, 50);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(110);
        changed |= ImGui::InputInt("Space Hz", &navtex_space_hz_, 5, 50);
        navtex_mark_hz_ = std::clamp(navtex_mark_hz_, 200, 5000);
        navtex_space_hz_ = std::clamp(navtex_space_hz_, 200, 5000);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Auto tone", &navtex_auto_tone_);
        ImGui::SameLine();
        changed |= ImGui::Checkbox("Invert", &navtex_invert_);
        if (changed) {
            engine_.decoders().configureNavtex(navtex_mark_hz_, navtex_space_hz_,
                                               navtex_auto_tone_, navtex_invert_);
        }
    } else if (mode == decode::DecoderMode::WEFAX) {
        ImGui::SeparatorText("WEFAX parameters");
        static const char* const kLpmNames[] = {"60 LPM", "120 LPM", "240 LPM"};
        static const int kLpmValues[] = {60, 120, 240};
        wefax_lpm_index_ = std::clamp(wefax_lpm_index_, 0, 2);
        ImGui::SetNextItemWidth(120);
        if (ImGui::Combo("LPM", &wefax_lpm_index_, kLpmNames, 3)) {
            engine_.decoders().configureWefaxLpm(kLpmValues[wefax_lpm_index_]);
        }
    }
}

void DesktopApp::drawDecoderImages(decode::DecoderMode mode)
{
    if (mode != decode::DecoderMode::SSTV && mode != decode::DecoderMode::WEFAX) {
        return;
    }
    const uint8_t* rgba = nullptr;
    int w = 0;
    int h = 0;
    uint32_t image_id = 0;
    int kind = 0;
    int key_rows = 0;
    const decode::SstvImage* sstv_shown = nullptr;
    const decode::WefaxImage* wefax_shown = nullptr;

    if (mode == decode::DecoderMode::SSTV) {
        if (!sstv_gallery_.empty()) {
            sstv_gallery_index_ = std::clamp(
                sstv_gallery_index_, 0, static_cast<int>(sstv_gallery_.size()));
            char preview[64];
            if (sstv_gallery_index_ == 0) {
                std::snprintf(preview, sizeof(preview), "Live");
            } else {
                std::snprintf(preview, sizeof(preview), "Saved #%d", sstv_gallery_index_);
            }
            if (ImGui::BeginCombo("Gallery", preview)) {
                if (ImGui::Selectable("Live", sstv_gallery_index_ == 0)) {
                    sstv_gallery_index_ = 0;
                }
                for (int i = 0; i < static_cast<int>(sstv_gallery_.size()); ++i) {
                    char label[64];
                    std::snprintf(label, sizeof(label), "Saved #%d (%s %dx%d)", i + 1,
                                  sstv_gallery_[static_cast<size_t>(i)].mode.c_str(),
                                  sstv_gallery_[static_cast<size_t>(i)].width,
                                  sstv_gallery_[static_cast<size_t>(i)].height);
                    if (ImGui::Selectable(label, sstv_gallery_index_ == i + 1)) {
                        sstv_gallery_index_ = i + 1;
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            sstv_gallery_index_ = 0;
        }
        const decode::SstvImage* img =
            sstv_gallery_index_ == 0
                ? &engine_.decoders().sstvImage()
                : &sstv_gallery_[static_cast<size_t>(sstv_gallery_index_ - 1)];
        if (img->width > 0 && img->height > 0 &&
            img->rgb.size() >= static_cast<size_t>(img->width) *
                                  static_cast<size_t>(img->height) * 3U) {
            const size_t pixels = static_cast<size_t>(img->width) *
                                  static_cast<size_t>(img->height);
            image_rgba_scratch_.resize(pixels * 4U);
            for (size_t i = 0; i < pixels; ++i) {
                image_rgba_scratch_[i * 4 + 0] = img->rgb[i * 3 + 0];
                image_rgba_scratch_[i * 4 + 1] = img->rgb[i * 3 + 1];
                image_rgba_scratch_[i * 4 + 2] = img->rgb[i * 3 + 2];
                image_rgba_scratch_[i * 4 + 3] = 255;
            }
            rgba = image_rgba_scratch_.data();
            w = img->width;
            h = img->height;
            image_id = img->id;
            key_rows = img->rows;
            kind = 1;
            sstv_shown = img;
        }
    } else {
        if (!wefax_gallery_.empty()) {
            wefax_gallery_index_ = std::clamp(
                wefax_gallery_index_, 0, static_cast<int>(wefax_gallery_.size()));
            char preview[64];
            if (wefax_gallery_index_ == 0) {
                std::snprintf(preview, sizeof(preview), "Live");
            } else {
                std::snprintf(preview, sizeof(preview), "Saved #%d", wefax_gallery_index_);
            }
            if (ImGui::BeginCombo("Gallery", preview)) {
                if (ImGui::Selectable("Live", wefax_gallery_index_ == 0)) {
                    wefax_gallery_index_ = 0;
                }
                for (int i = 0; i < static_cast<int>(wefax_gallery_.size()); ++i) {
                    char label[64];
                    std::snprintf(label, sizeof(label), "Saved #%d (%d LPM %d lines)",
                                  i + 1, wefax_gallery_[static_cast<size_t>(i)].lpm,
                                  wefax_gallery_[static_cast<size_t>(i)].lines);
                    if (ImGui::Selectable(label, wefax_gallery_index_ == i + 1)) {
                        wefax_gallery_index_ = i + 1;
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            wefax_gallery_index_ = 0;
        }
        const decode::WefaxImage* img =
            wefax_gallery_index_ == 0
                ? &engine_.decoders().wefaxImage()
                : &wefax_gallery_[static_cast<size_t>(wefax_gallery_index_ - 1)];
        if (img->width > 0 && img->lines > 0 && !img->gray.empty() &&
            img->gray.size() >= static_cast<size_t>(img->width) *
                                    static_cast<size_t>(img->lines)) {
            const size_t pixels = static_cast<size_t>(img->width) *
                                  static_cast<size_t>(img->lines);
            image_rgba_scratch_.resize(pixels * 4U);
            for (size_t i = 0; i < pixels; ++i) {
                const uint8_t g = img->gray[i];
                image_rgba_scratch_[i * 4 + 0] = g;
                image_rgba_scratch_[i * 4 + 1] = g;
                image_rgba_scratch_[i * 4 + 2] = g;
                image_rgba_scratch_[i * 4 + 3] = 255;
            }
            rgba = image_rgba_scratch_.data();
            w = img->width;
            h = img->lines;
            image_id = img->id;
            key_rows = img->lines;
            kind = 2;
            wefax_shown = img;
        }
    }

    if (rgba == nullptr) {
        if (mode == decode::DecoderMode::SSTV) {
            ImGui::TextDisabled("SSTV: waiting for VIS/image...");
        } else {
            ImGui::TextDisabled("WEFAX: waiting for start tone/image...");
        }
        return;
    }

    if (image_texture_ == 0) {
        glGenTextures(1, &image_texture_);
    }
    if (texture_key_mode_ != kind || texture_key_id_ != image_id ||
        texture_key_rows_ != key_rows) {
        glBindTexture(GL_TEXTURE_2D, image_texture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, rgba);
        texture_key_mode_ = kind;
        texture_key_id_ = image_id;
        texture_key_rows_ = key_rows;
    }
    const float avail = std::max(120.0f, ImGui::GetContentRegionAvail().x);
    float scale = std::min(avail, 520.0f) / static_cast<float>(w);
    if (h * scale > 280.0f) {
        scale = 280.0f / static_cast<float>(h);
    }
    const float dw = static_cast<float>(w) * scale;
    const float dh = static_cast<float>(h) * scale;
    ImGui::Image(reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(image_texture_)),
                 ImVec2(dw, dh), ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
    if (sstv_shown != nullptr) {
        if (ImGui::Button("Save PPM")) {
            if (writePpmFile("tef-console-sstv.ppm", sstv_shown->width,
                             sstv_shown->height, sstv_shown->rgb.data())) {
                status_message_ = "Saved tef-console-sstv.ppm";
            } else {
                status_message_ = "Save failed: tef-console-sstv.ppm";
            }
        }
        ImGui::SameLine();
        ImGui::Text("%s %dx%d rows %d/%d%s", sstv_shown->mode.c_str(),
                    sstv_shown->width, sstv_shown->height, sstv_shown->rows,
                    sstv_shown->height, sstv_shown->complete ? " complete" : "");
    } else if (wefax_shown != nullptr) {
        if (ImGui::Button("Save PGM")) {
            if (writePgmFile("tef-console-wefax.pgm", wefax_shown->width,
                             wefax_shown->lines, wefax_shown->gray.data())) {
                status_message_ = "Saved tef-console-wefax.pgm";
            } else {
                status_message_ = "Save failed: tef-console-wefax.pgm";
            }
        }
        ImGui::SameLine();
        ImGui::Text("WEFAX %d LPM %d lines %d px%s", wefax_shown->lpm,
                    wefax_shown->lines, wefax_shown->width,
                    wefax_shown->complete ? " complete" : "");
    }
}

void DesktopApp::drawDecoderPanel()
{
    ImGui::SeparatorText(tr("Data decoder (host audio)", "数据解码（主机音频）"));
    decode::DecoderMode current = engine_.decoders().activeMode();
    const auto& presets = engine::decoderPresets();
    int current_index = engine::decoderPresetIndex(current);
    if (ImGui::Combo("Mode", &current_index, [](void* data, int idx) {
            const auto* list = static_cast<const std::vector<engine::DecoderPreset>*>(data);
            if (idx < 0 || idx >= static_cast<int>(list->size())) {
                return "";
            }
            return (*list)[static_cast<size_t>(idx)].label;
        }, const_cast<std::vector<engine::DecoderPreset>*>(&presets),
        static_cast<int>(presets.size()))) {
        const engine::DecoderPreset& preset = presets[static_cast<size_t>(current_index)];
        engine_.decoders().selectMode(preset.mode);
        auto route = engine::applyDecoderPreset(engine_.radio(), preset.mode);
        if (!route.message.empty()) {
            status_message_ = route.message;
        }
    }
    const engine::DecoderPreset* active_preset = engine::findDecoderPreset(current);
    if (active_preset != nullptr) {
        ImGui::TextWrapped("%s", active_preset->hint);
        if (!engine::decoderPresetMatchesSignal(*active_preset, radio_.raw_mode, radio_.demod)) {
            ImGui::TextColored(ImVec4(0.95f, 0.70f, 0.25f, 1.0f),
                               "Signal path differs from preset route.");
            ImGui::SameLine();
            if (ImGui::Button("Apply route")) {
                auto route = engine::applyDecoderPreset(engine_.radio(), current);
                if (!route.message.empty()) {
                    status_message_ = route.message;
                }
            }
        }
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
        if (status.snr_db > 0.0) {
            ImGui::Text(" %.1f dB", status.snr_db);
        }
    }
    if (ImGui::Button(tr("Clear Decoder", "清空解码"))) {
        engine_.decoders().clearText();
    }
    ImGui::SameLine();
    ImGui::Checkbox(tr("Auto-scroll", "自动滚动"), &decoder_auto_scroll_);
    ImGui::SameLine();
    ImGui::Checkbox(tr("Highlight", "高亮"), &decoder_highlight_);
    ImGui::SameLine();
    if (ImGui::Button(tr("Export TXT", "导出 TXT"))) {
        exportDecoderText(0);
    }
    ImGui::SameLine();
    if (ImGui::Button("CSV")) {
        exportDecoderText(1);
    }
    ImGui::SameLine();
    if (ImGui::Button("JSON")) {
        exportDecoderText(2);
    }
    ImGui::SameLine();
    ImGui::Checkbox("Auto-save", &decoder_auto_save_);
    if (decoder_auto_save_) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(70);
        if (ImGui::InputInt("s", &decoder_auto_save_sec_, 10, 60)) {
            decoder_auto_save_sec_ = std::clamp(decoder_auto_save_sec_, 5, 3600);
            last_auto_save_ms_ = 0;
        }
    }

    drawDecoderParameters(current);
    drawDecoderImages(current);

    const std::string& text = engine_.decoders().text();
    ImGui::BeginChild("decoder_text", ImVec2(0, 170), ImGuiChildFlags_Border);
    if (text.empty() && radio_.decoder_text.empty()) {
        ImGui::TextDisabled("Select a decoder and start audio capture.");
    } else {
        if (!text.empty()) {
            drawDecodeText(text, decoder_highlight_, decoder_auto_scroll_);
        }
        if (!radio_.decoder_text.empty()) {
            ImGui::Separator();
            ImGui::TextDisabled("Firmware @DEC (%s):", radio_.decoder_mode.c_str());
            drawDecodeText(radio_.decoder_text, decoder_highlight_, decoder_auto_scroll_);
        }
        if (decoder_auto_scroll_ && text.empty()) {
            ImGui::SetScrollHereY(1.0f);
        }
    }
    ImGui::EndChild();
}

void DesktopApp::drawLogPanel()
{
    ImGui::SeparatorText(tr("Protocol Log", "协议日志"));
    if (ImGui::Button(tr("Clear Log", "清空日志"))) {
        engine_.radio().clearLogs();
    }
    ImGui::SameLine();
    if (!status_message_.empty()) {
        ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.25f, 1.0f), "%s", status_message_.c_str());
    }
    ImGui::SetNextItemWidth(130);
    ImGui::InputText("Call", call_query_, sizeof(call_query_));
    ImGui::SameLine();
    if (ImGui::Button(tr("Lookup call", "查询呼号"))) {
        engine::CallsignInfo info;
        if (engine::lookupCallsign(call_query_, &info)) {
            call_result_ = info.call + "  |  " + info.text + "  |  prefix " + info.matched +
                           (info.exact ? " (exact)" : "");
        } else {
            call_result_ = "No prefix match";
        }
    }
    if (!call_result_.empty()) {
        ImGui::SameLine();
        ImGui::TextWrapped("%s", call_result_.c_str());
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
    handleShortcuts();
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("TEF668X Console", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoSavedSettings);
    drawToolbar();
    ImGui::Spacing();
    ImGui::BeginChild("left_panel", ImVec2(370.0f * ui_scale_, 0), ImGuiChildFlags_Border);
    drawTunerPanel();
    ImGui::Separator();
    drawScanPanel();
    ImGui::Separator();
    drawFavoritesPanel();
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
    drawAboutModal();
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
