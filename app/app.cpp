#include "app.h"
#include "app_icon_data.h"

#include "tefdeck/audio/audio_prefs.h"
#include "tefdeck/engine/callsign_lookup.h"
#include "tefdeck/engine/operating_mode.h"
#include "tefdeck/io/tcp_transport.h"
#include "tefdeck/io/transport.h"
#include "tefdeck/protocol/protocol.h"

#include "imgui.h"
#include "imgui_impl_opengl3.h"
#include "imgui_impl_sdl2.h"

#include <SDL_opengl.h>

#include <algorithm>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <cerrno>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace tefdeck::app {
namespace {

constexpr int kHistoryPoints = 360;

struct ThemePalette {
    ImVec4 canvas_bg;
    ImVec4 card_bg;
    ImVec4 control_bg;
    ImVec4 control_hover;
    ImVec4 control_active;
    ImVec4 inset_bg;
    ImVec4 border;
    ImVec4 text_primary;
    ImVec4 text_secondary;
    ImVec4 text_muted;
    ImVec4 accent;
    ImVec4 accent_soft;
    ImVec4 accent_ink;
    ImVec4 good;
    ImVec4 warn;
    ImVec4 danger;

    ImU32 u32_inset;
    ImU32 u32_border;
    ImU32 u32_grid;
    ImU32 u32_axis;
    ImU32 u32_accent;
    ImU32 u32_accent_fill;
    ImU32 u32_good;
    ImU32 u32_warn;
    ImU32 u32_danger;
    ImU32 u32_muted_seg;
    ImU32 u32_text_primary;
    ImU32 u32_text_secondary;
};

ThemePalette makePalette(bool light)
{
    ThemePalette p {};
    if (light) {
        p.canvas_bg = ImVec4(0.945f, 0.957f, 0.973f, 1.0f);       // #F1F4F8
        p.card_bg = ImVec4(1.000f, 1.000f, 1.000f, 1.0f);         // #FFFFFF
        p.control_bg = ImVec4(0.902f, 0.925f, 0.953f, 1.0f);      // #E6ECF3
        p.control_hover = ImVec4(0.847f, 0.882f, 0.925f, 1.0f);   // #D8E1EC
        p.control_active = ImVec4(0.788f, 0.839f, 0.902f, 1.0f);  // #C9D6E6
        p.inset_bg = ImVec4(0.925f, 0.941f, 0.961f, 1.0f);        // #ECF0F5
        p.border = ImVec4(0.808f, 0.843f, 0.886f, 1.0f);          // #CED7E2
        p.text_primary = ImVec4(0.067f, 0.094f, 0.153f, 1.0f);    // #111827
        p.text_secondary = ImVec4(0.322f, 0.376f, 0.443f, 1.0f);  // #526071
        p.text_muted = ImVec4(0.518f, 0.569f, 0.631f, 1.0f);      // #8491A1
        p.accent = ImVec4(0.008f, 0.518f, 0.780f, 1.0f);          // #0284C7
        p.accent_soft = ImVec4(0.008f, 0.518f, 0.780f, 0.14f);
        p.accent_ink = ImVec4(1.000f, 1.000f, 1.000f, 1.0f);
        p.good = ImVec4(0.020f, 0.588f, 0.412f, 1.0f);            // #059669
        p.warn = ImVec4(0.851f, 0.467f, 0.024f, 1.0f);            // #D97706
        p.danger = ImVec4(0.863f, 0.149f, 0.149f, 1.0f);          // #DC2626

        p.u32_inset = IM_COL32(236, 240, 246, 255);
        p.u32_border = IM_COL32(204, 214, 226, 255);
        p.u32_grid = IM_COL32(212, 221, 232, 220);
        p.u32_axis = IM_COL32(82, 96, 113, 255);
        p.u32_accent = IM_COL32(2, 132, 199, 255);
        p.u32_accent_fill = IM_COL32(2, 132, 199, 36);
        p.u32_good = IM_COL32(5, 150, 105, 255);
        p.u32_warn = IM_COL32(217, 119, 6, 255);
        p.u32_danger = IM_COL32(220, 38, 38, 255);
        p.u32_muted_seg = IM_COL32(214, 222, 232, 255);
        p.u32_text_primary = IM_COL32(17, 24, 39, 255);
        p.u32_text_secondary = IM_COL32(82, 96, 113, 255);
    } else {
        p.canvas_bg = ImVec4(0.039f, 0.055f, 0.078f, 1.0f);       // #0A0E14
        p.card_bg = ImVec4(0.071f, 0.094f, 0.125f, 1.0f);         // #121820
        p.control_bg = ImVec4(0.102f, 0.133f, 0.176f, 1.0f);      // #1A222D
        p.control_hover = ImVec4(0.137f, 0.180f, 0.235f, 1.0f);   // #232E3C
        p.control_active = ImVec4(0.165f, 0.220f, 0.286f, 1.0f);  // #2A3849
        p.inset_bg = ImVec4(0.043f, 0.063f, 0.086f, 1.0f);        // #0B1016
        p.border = ImVec4(0.145f, 0.188f, 0.243f, 1.0f);          // #25303E
        p.text_primary = ImVec4(0.949f, 0.961f, 0.976f, 1.0f);    // #F2F5F9
        p.text_secondary = ImVec4(0.541f, 0.600f, 0.675f, 1.0f);  // #8A99AC
        p.text_muted = ImVec4(0.329f, 0.384f, 0.451f, 1.0f);      // #546273
        p.accent = ImVec4(0.220f, 0.741f, 0.973f, 1.0f);          // #38BDF8
        p.accent_soft = ImVec4(0.220f, 0.741f, 0.973f, 0.18f);
        p.accent_ink = ImVec4(0.020f, 0.078f, 0.114f, 1.0f);      // #05141D
        p.good = ImVec4(0.204f, 0.827f, 0.600f, 1.0f);            // #34D399
        p.warn = ImVec4(0.961f, 0.620f, 0.043f, 1.0f);            // #F59E0B
        p.danger = ImVec4(0.973f, 0.443f, 0.443f, 1.0f);          // #F87171

        p.u32_inset = IM_COL32(11, 16, 22, 255);
        p.u32_border = IM_COL32(37, 48, 62, 255);
        p.u32_grid = IM_COL32(34, 45, 58, 180);
        p.u32_axis = IM_COL32(120, 136, 156, 255);
        p.u32_accent = IM_COL32(56, 189, 248, 255);
        p.u32_accent_fill = IM_COL32(56, 189, 248, 42);
        p.u32_good = IM_COL32(52, 211, 153, 255);
        p.u32_warn = IM_COL32(245, 158, 11, 255);
        p.u32_danger = IM_COL32(248, 113, 113, 255);
        p.u32_muted_seg = IM_COL32(28, 38, 50, 255);
        p.u32_text_primary = IM_COL32(242, 245, 249, 255);
        p.u32_text_secondary = IM_COL32(138, 153, 172, 255);
    }
    return p;
}

bool fileExists(const char* path)
{
    if (path == nullptr || *path == '\0') {
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    return static_cast<bool>(in);
}

const char* findFirstExistingFont(const char* const* candidates, size_t count)
{
    for (size_t i = 0; i < count; ++i) {
        if (fileExists(candidates[i])) {
            return candidates[i];
        }
    }
    return nullptr;
}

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

uint64_t nowUtcMs()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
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

int portPriority(const std::string& port)
{
    const std::string lo = lowerCopy(port);
    if (lo.find("usbmodem") != std::string::npos || lo.find("usbserial") != std::string::npos ||
        lo.find("ttyacm") != std::string::npos || lo.find("ttyusb") != std::string::npos ||
        lo.find("slab_usb") != std::string::npos || lo.find("wchusb") != std::string::npos ||
        lo.rfind("com", 0) == 0) {
        return 0;
    }
    if (lo.find("bluetooth") != std::string::npos || lo.find("debug-console") != std::string::npos ||
        lo.find("wlan-debug") != std::string::npos) {
        return 2;
    }
    return 1;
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

ImVec4 decodeLineColor(const std::string& line, const ThemePalette& pal)
{
    static const char* const kCritical[] = {
        "MAYDAY", "DISTRESS", "SEARCH AND RESCUE", "TSUNAMI", "URGENT", "CRITICAL", "SOS"};
    static const char* const kWarning[] = {
        "ZCZC", "WARNING", "GALE", "STORM", "HURRICANE", "TYPHOON", "CYCLONE",
        "ALERT", "CQ ", "RR73", "CQ K", "DRM30"};
    for (const char* word : kCritical) {
        if (containsNoCase(line, word)) {
            return pal.danger;
        }
    }
    for (const char* word : kWarning) {
        if (containsNoCase(line, word)) {
            return pal.warn;
        }
    }
    return pal.text_primary;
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

void drawDecodeText(const std::string& text, bool highlight, bool auto_scroll,
                    const ThemePalette& pal)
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
        const ImVec4 base_color = decodeLineColor(line, pal);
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
                    spans.push_back({token, true, info.text});
                } else {
                    spans.push_back({token, false, {}});
                }
                pos = tok_end;
            } else {
                spans.push_back({std::string(1, line[pos]), false, {}});
                ++pos;
            }
        }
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
            const ImVec4 color = merged[i].is_call ? pal.good : base_color;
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

float levelToNorm(float v, float min_v, float max_v)
{
    if (max_v <= min_v) {
        return 0.0f;
    }
    return std::clamp((v - min_v) / (max_v - min_v), 0.0f, 1.0f);
}

// Perceptually smooth deep-navy -> cyan -> amber -> warm-white SDR waterfall LUT.
ImU32 heatColor(float db, float min_db, float max_db)
{
    const float t = levelToNorm(db, min_db, max_db);
    struct Stop { float t; float r; float g; float b; };
    static const Stop kStops[] = {
        {0.00f, 0.03f, 0.05f, 0.09f},
        {0.25f, 0.05f, 0.16f, 0.34f},
        {0.52f, 0.08f, 0.56f, 0.72f},
        {0.78f, 0.96f, 0.65f, 0.10f},
        {1.00f, 1.00f, 0.96f, 0.86f},
    };
    for (int i = 0; i < 4; ++i) {
        if (t <= kStops[i + 1].t) {
            const float u = (t - kStops[i].t) / (kStops[i + 1].t - kStops[i].t);
            const float r = kStops[i].r + (kStops[i + 1].r - kStops[i].r) * u;
            const float g = kStops[i].g + (kStops[i + 1].g - kStops[i].g) * u;
            const float b = kStops[i].b + (kStops[i + 1].b - kStops[i].b) * u;
            return IM_COL32(static_cast<int>(r * 255.0f), static_cast<int>(g * 255.0f),
                            static_cast<int>(b * 255.0f), 255);
        }
    }
    return IM_COL32(255, 245, 220, 255);
}

// Zero-deadzone cobalt/paper waterfall LUT aligned with the ESP32 web UI.
ImU32 cobaltColor(float norm, bool light)
{
    const float t = std::clamp(norm, 0.0f, 1.0f);
    struct Stop { float t; float r; float g; float b; };
    static const Stop kDarkStops[] = {
        {0.000f, 6, 14, 30},     {0.143f, 12, 38, 88},    {0.286f, 12, 86, 158},
        {0.429f, 10, 148, 184},  {0.571f, 44, 198, 128},  {0.714f, 198, 224, 62},
        {0.857f, 252, 158, 28},  {1.000f, 255, 244, 196},
    };
    static const Stop kLightStops[] = {
        {0.000f, 246, 241, 231}, {0.143f, 224, 209, 185}, {0.286f, 188, 162, 130},
        {0.429f, 146, 115, 82},  {0.571f, 108, 74, 48},   {0.714f, 172, 78, 34},
        {0.857f, 228, 128, 36},  {1.000f, 250, 204, 76},
    };
    const Stop* stops = light ? kLightStops : kDarkStops;
    for (int i = 0; i < 7; ++i) {
        if (t <= stops[i + 1].t) {
            const float u = (t - stops[i].t) / (stops[i + 1].t - stops[i].t);
            const float r = stops[i].r + (stops[i + 1].r - stops[i].r) * u;
            const float g = stops[i].g + (stops[i + 1].g - stops[i].g) * u;
            const float b = stops[i].b + (stops[i + 1].b - stops[i].b) * u;
            return IM_COL32(static_cast<int>(r), static_cast<int>(g),
                            static_cast<int>(b), 255);
        }
    }
    const Stop& last = stops[7];
    return IM_COL32(static_cast<int>(last.r), static_cast<int>(last.g),
                    static_cast<int>(last.b), 255);
}

bool primaryButton(const char* label, const ThemePalette& pal, const ImVec2& size = ImVec2(0, 0))
{
    ImGui::PushStyleColor(ImGuiCol_Button, pal.accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          ImVec4(std::min(1.0f, pal.accent.x * 1.08f),
                                 std::min(1.0f, pal.accent.y * 1.08f),
                                 std::min(1.0f, pal.accent.z * 1.08f), 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          ImVec4(pal.accent.x * 0.88f, pal.accent.y * 0.88f,
                                 pal.accent.z * 0.88f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, pal.accent_ink);
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return clicked;
}

bool dangerButton(const char* label, const ThemePalette& pal, const ImVec2& size = ImVec2(0, 0))
{
    ImGui::PushStyleColor(ImGuiCol_Button, pal.danger);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                          ImVec4(std::min(1.0f, pal.danger.x * 1.06f),
                                 pal.danger.y * 0.92f, pal.danger.z * 0.92f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                          ImVec4(pal.danger.x * 0.85f, pal.danger.y * 0.85f,
                                 pal.danger.z * 0.85f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleColor(4);
    return clicked;
}

bool segmentButton(const char* label, bool active, const ThemePalette& pal,
                   const ImVec2& size = ImVec2(0, 0))
{
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, pal.accent_soft);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered,
                              ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, 0.28f));
        ImGui::PushStyleColor(ImGuiCol_ButtonActive,
                              ImVec4(pal.accent.x, pal.accent.y, pal.accent.z, 0.35f));
        ImGui::PushStyleColor(ImGuiCol_Border, pal.accent);
        ImGui::PushStyleColor(ImGuiCol_Text, pal.accent);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    } else {
        ImGui::PushStyleColor(ImGuiCol_Button, pal.control_bg);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, pal.control_hover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, pal.control_active);
        ImGui::PushStyleColor(ImGuiCol_Border, pal.border);
        ImGui::PushStyleColor(ImGuiCol_Text, pal.text_secondary);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    }
    const bool clicked = ImGui::Button(label, size);
    ImGui::PopStyleVar(1);
    ImGui::PopStyleColor(5);
    return clicked;
}

void applyUiStyleImpl(ImGuiStyle& style, bool light, float scale)
{
    style = ImGuiStyle();
    const ThemePalette p = makePalette(light);
    style.WindowRounding = 8.0f;
    style.ChildRounding = 8.0f;
    style.FrameRounding = 6.0f;
    style.PopupRounding = 8.0f;
    style.GrabRounding = 5.0f;
    style.TabRounding = 6.0f;
    style.ScrollbarRounding = 6.0f;
    style.WindowBorderSize = 1.0f;
    style.ChildBorderSize = 1.0f;
    style.FrameBorderSize = 1.0f;
    style.WindowPadding = ImVec2(10, 8);
    style.FramePadding = ImVec2(8, 4);
    style.ItemSpacing = ImVec2(7, 5);
    style.ScrollbarSize = 10.0f;

    style.Colors[ImGuiCol_WindowBg] = p.canvas_bg;
    style.Colors[ImGuiCol_ChildBg] = p.card_bg;
    style.Colors[ImGuiCol_PopupBg] = p.card_bg;
    style.Colors[ImGuiCol_Border] = p.border;
    style.Colors[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_FrameBg] = p.inset_bg;
    style.Colors[ImGuiCol_FrameBgHovered] = p.control_hover;
    style.Colors[ImGuiCol_FrameBgActive] = p.control_active;
    style.Colors[ImGuiCol_TitleBg] = p.card_bg;
    style.Colors[ImGuiCol_TitleBgActive] = p.control_bg;
    style.Colors[ImGuiCol_MenuBarBg] = p.card_bg;
    style.Colors[ImGuiCol_Header] = p.accent_soft;
    style.Colors[ImGuiCol_HeaderHovered] = ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.25f);
    style.Colors[ImGuiCol_HeaderActive] = ImVec4(p.accent.x, p.accent.y, p.accent.z, 0.35f);
    style.Colors[ImGuiCol_Button] = p.control_bg;
    style.Colors[ImGuiCol_ButtonHovered] = p.control_hover;
    style.Colors[ImGuiCol_ButtonActive] = p.control_active;
    style.Colors[ImGuiCol_CheckMark] = p.accent;
    style.Colors[ImGuiCol_SliderGrab] = p.accent;
    style.Colors[ImGuiCol_SliderGrabActive] = p.accent;
    style.Colors[ImGuiCol_Tab] = p.control_bg;
    style.Colors[ImGuiCol_TabHovered] = p.control_hover;
    style.Colors[ImGuiCol_TabActive] = p.accent_soft;
    style.Colors[ImGuiCol_TabUnfocused] = p.control_bg;
    style.Colors[ImGuiCol_TabUnfocusedActive] = p.accent_soft;
    style.Colors[ImGuiCol_Separator] = p.border;
    style.Colors[ImGuiCol_Text] = p.text_primary;
    style.Colors[ImGuiCol_TextDisabled] = p.text_secondary;
    style.Colors[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    style.Colors[ImGuiCol_ScrollbarGrab] = p.border;
    style.Colors[ImGuiCol_ScrollbarGrabHovered] = p.text_muted;
    style.Colors[ImGuiCol_ScrollbarGrabActive] = p.accent;

    style.ScaleAllSizes(std::clamp(scale, 0.85f, 1.5f));
}

} // namespace

DesktopApp::DesktopApp() = default;

DesktopApp::~DesktopApp()
{
    shutdown();
}

void DesktopApp::loadFonts(float dpi_scale)
{
    ImGuiIO& io = ImGui::GetIO();
    io.Fonts->Clear();

    const float scale = std::clamp(dpi_scale, 1.0f, 3.0f);

    static const char* const kSansCandidates[] = {
#if defined(__APPLE__)
        "/System/Library/Fonts/SFNS.ttf",
        "/System/Library/Fonts/Helvetica.ttc",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
#elif defined(_WIN32)
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
#else
        "/usr/share/fonts/truetype/inter/Inter-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
#endif
    };
    static const char* const kCjkCandidates[] = {
#if defined(__APPLE__)
        "/System/Library/Fonts/Hiragino Sans GB.ttc",
        "/System/Library/Fonts/STHeiti Medium.ttc",
        "/System/Library/Fonts/STHeiti Light.ttc",
        "/System/Library/Fonts/Supplemental/Arial Unicode.ttf",
#elif defined(_WIN32)
        "C:/Windows/Fonts/msyh.ttc",
        "C:/Windows/Fonts/simhei.ttf",
#else
        "/usr/share/fonts/opentype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/noto/NotoSansCJK-Regular.ttc",
        "/usr/share/fonts/truetype/wqy/wqy-zenhei.ttc",
#endif
    };
    static const char* const kMonoCandidates[] = {
#if defined(__APPLE__)
        "/System/Library/Fonts/SFNSMono.ttf",
        "/System/Library/Fonts/Menlo.ttc",
#elif defined(_WIN32)
        "C:/Windows/Fonts/consola.ttf",
        "C:/Windows/Fonts/lucon.ttf",
#else
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf",
#endif
    };

    const char* sans_path = findFirstExistingFont(kSansCandidates, IM_ARRAYSIZE(kSansCandidates));
    const char* cjk_path = findFirstExistingFont(kCjkCandidates, IM_ARRAYSIZE(kCjkCandidates));
    const char* mono_path = findFirstExistingFont(kMonoCandidates, IM_ARRAYSIZE(kMonoCandidates));

    // Store glyph ranges as instance members (avoid static ImVector teardown after DestroyContext).
    latin_ranges_.clear();
    cjk_ranges_.clear();
    hero_ranges_.clear();
    {
        ImVector<ImWchar> tmp;
        ImFontGlyphRangesBuilder lb;
        lb.AddRanges(io.Fonts->GetGlyphRangesDefault());
        static const ImWchar kExtraPunct[] = {
            0x00B0, 0x00B7, // degree, micro, middle dot
            0x2010, 0x203A, // dashes, quotes, ellipsis, guillemets
            0x2190, 0x2193, // arrows
            0x2212, 0x2212, // minus sign
            0x25CF, 0x25CF, // bullet
            0x2605, 0x2606, // stars
            0,
        };
        lb.AddRanges(kExtraPunct);
        lb.BuildRanges(&tmp);
        latin_ranges_.assign(tmp.begin(), tmp.end());

        tmp.clear();
        ImFontGlyphRangesBuilder cb;
        // Common simplified CJK (~2500 glyphs) + explicit radio/audio UI glyphs keeps Retina atlas small & crisp.
        cb.AddRanges(io.Fonts->GetGlyphRangesChineseSimplifiedCommon());
        cb.AddText(
            "频谱瀑布调谐静噪射降拖拽麦克风扬声备选离线访客重连退避脱敏标尺"
            "锁帧音频带宽滤波增益校准端口天线立体单声波段扫描收藏解码日志"
            "认证拒绝停滞待机就绪主机广播快捷删除编辑保存导出取消关闭显示隐藏"
            "环形快照连续块对间隙周期吞吐镜像错误未连接只读释放开始停止深色");
        cb.AddRanges(kExtraPunct);
        cb.BuildRanges(&tmp);
        cjk_ranges_.assign(tmp.begin(), tmp.end());

        tmp.clear();
        ImFontGlyphRangesBuilder hb;
        hb.AddText("0123456789.-+MHzkHz ");
        hb.BuildRanges(&tmp);
        hero_ranges_.assign(tmp.begin(), tmp.end());
    }

    auto addWithCjk = [&](const char* base_path, float px, bool merge_cjk) -> ImFont* {
        ImFontConfig cfg;
        cfg.OversampleH = 2;
        cfg.OversampleV = 2;
        cfg.PixelSnapH = true;
        ImFont* font = nullptr;
        if (base_path != nullptr) {
            font = io.Fonts->AddFontFromFileTTF(base_path, px * scale, &cfg,
                                                reinterpret_cast<const ImWchar*>(latin_ranges_.data()));
        }
        if (font == nullptr && cjk_path != nullptr) {
            ImFontConfig fallback_cfg = cfg;
            fallback_cfg.OversampleH = 1;
            fallback_cfg.OversampleV = 1;
            font = io.Fonts->AddFontFromFileTTF(cjk_path, px * scale, &fallback_cfg,
                                                reinterpret_cast<const ImWchar*>(cjk_ranges_.data()));
            if (font != nullptr) {
                return font;
            }
        }
        if (font == nullptr) {
            font = io.Fonts->AddFontDefault(&cfg);
        }
        if (merge_cjk && cjk_path != nullptr && font != nullptr) {
            ImFontConfig cjk_cfg;
            cjk_cfg.MergeMode = true;
            cjk_cfg.OversampleH = 1;
            cjk_cfg.OversampleV = 1;
            cjk_cfg.PixelSnapH = true;
            io.Fonts->AddFontFromFileTTF(cjk_path, px * scale, &cjk_cfg,
                                         reinterpret_cast<const ImWchar*>(cjk_ranges_.data()));
        }
        return font;
    };

    io.Fonts->TexDesiredWidth = 4096;
    font_ui_ = addWithCjk(sans_path, 15.0f, true);
    font_label_ = addWithCjk(sans_path, 13.0f, true);
    font_mono_ = addWithCjk(mono_path ? mono_path : sans_path, 13.5f, true);

    {
        ImFontConfig hero_cfg;
        hero_cfg.OversampleH = 2;
        hero_cfg.OversampleV = 2;
        hero_cfg.PixelSnapH = true;
        const char* hero_path = mono_path ? mono_path : sans_path;
        if (hero_path != nullptr) {
            font_freq_hero_ = io.Fonts->AddFontFromFileTTF(
                hero_path, 44.0f * scale, &hero_cfg,
                reinterpret_cast<const ImWchar*>(hero_ranges_.data()));
        }
        if (font_freq_hero_ == nullptr) {
            font_freq_hero_ = font_ui_;
        }
    }

    io.FontDefault = font_ui_;
    io.Fonts->Build();
}

bool DesktopApp::init(const char* title, int width, int height)
{
#if defined(SDL_MAIN_HANDLED)
    SDL_SetMainReady();
#endif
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

    loadUiPrefs();

    window_ = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                               width, height,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (window_ == nullptr) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        return false;
    }
    if (SDL_Surface* icon_surface = SDL_CreateRGBSurfaceWithFormatFrom(
            const_cast<uint8_t*>(kAppIconRgba), kAppIconWidth, kAppIconHeight, 32,
            kAppIconWidth * 4, SDL_PIXELFORMAT_RGBA32)) {
        SDL_SetWindowIcon(window_, icon_surface);
        SDL_FreeSurface(icon_surface);
    }
    gl_context_ = SDL_GL_CreateContext(window_);
    if (gl_context_ == nullptr) {
        std::fprintf(stderr, "SDL_GL_CreateContext failed: %s\n", SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(window_, gl_context_);
    SDL_GL_SetSwapInterval(1);

    // Paint the themed canvas background immediately so the window never flashes
    // system gray while font atlases are being built.
    {
        int fb_w = width, fb_h = height;
        SDL_GL_GetDrawableSize(window_, &fb_w, &fb_h);
        glViewport(0, 0, fb_w, fb_h);
        const ThemePalette pal = makePalette(ui_light_);
        glClearColor(pal.canvas_bg.x, pal.canvas_bg.y, pal.canvas_bg.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        SDL_GL_SwapWindow(window_);
    }

    int win_w = width, win_h = height;
    int draw_w = width, draw_h = height;
    SDL_GetWindowSize(window_, &win_w, &win_h);
    SDL_GL_GetDrawableSize(window_, &draw_w, &draw_h);
    dpi_scale_ = win_w > 0 ? std::clamp(static_cast<float>(draw_w) / static_cast<float>(win_w),
                                        1.0f, 3.0f)
                           : 1.0f;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    loadFonts(dpi_scale_);
    applyUiStyle();
    ImGui_ImplSDL2_InitForOpenGL(window_, gl_context_);
    ImGui_ImplOpenGL3_Init("#version 150");

    audio::loadAudioPreferences("tefdeck-audio.cfg", &audio_prefs_);
    favorites_.load("tefdeck-favorites.json");
    server_profiles_.load("tefdeck-servers.json");
    if (!server_profiles_.profiles().empty()) {
        selected_server_index_ = 0;
    }

    monitor_enabled_ = audio_prefs_.monitor_enabled;
    monitor_volume_ = audio_prefs_.monitor_volume;
    engine_.audio().setMonitorEnabled(monitor_enabled_);
    engine_.audio().setMonitorVolume(monitor_volume_);

    // Populate lightweight placeholders immediately; actual serial port and audio
    // device enumeration runs asynchronously on device_worker_ so startup never stalls.
    inputs_ = {{"", "System default input", true}};
    outputs_ = {{"", "System default output", true}};
    input_index_ = 0;
    output_index_ = 0;
    has_audio_device_list_ = false;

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

    conn_worker_stop_ = false;
    conn_worker_ = std::thread([this]() {
        while (true) {
            std::function<void()> task;
            {
                std::unique_lock<std::mutex> lock(conn_worker_mutex_);
                conn_worker_cv_.wait(lock, [this]() {
                    return conn_worker_stop_ || !conn_tasks_.empty();
                });
                if (conn_worker_stop_ && conn_tasks_.empty()) {
                    break;
                }
                task = std::move(conn_tasks_.front());
                conn_tasks_.pop_front();
            }
            if (task) {
                task();
            }
        }
    });

    startDeviceWorker();
    requestSerialPortsRefresh();
    requestAudioDevicesRefresh();

    // Throttled (24h) silent startup update check against GitHub Releases.
    const int64_t now_epoch = std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count();
    if (engine::shouldAutoCheckUpdates(update_prefs_, now_epoch)) {
        startUpdateCheck(false);
    }

    return true;
}

void DesktopApp::enqueueConnTask(std::function<void()> task)
{
    {
        std::lock_guard<std::mutex> lock(conn_worker_mutex_);
        if (conn_worker_stop_) {
            return;
        }
        conn_tasks_.push_back(std::move(task));
    }
    conn_worker_cv_.notify_one();
}

void DesktopApp::stopConnWorker()
{
    {
        std::lock_guard<std::mutex> lock(conn_worker_mutex_);
        conn_worker_stop_ = true;
        conn_tasks_.clear();
    }
    conn_worker_cv_.notify_all();
    if (conn_worker_.joinable()) {
        conn_worker_.join();
    }
}

void DesktopApp::startDeviceWorker()
{
    stopDeviceWorker();
    auto state = device_scan_state_;
    {
        std::lock_guard<std::mutex> lock(state->mutex);
        state->stop = false;
    }
    device_worker_ = std::thread([state]() {
        while (true) {
            bool do_serial = false;
            bool do_audio = false;
            {
                std::unique_lock<std::mutex> lock(state->mutex);
                state->cv.wait(lock, [&state]() {
                    return state->stop || state->want_serial || state->want_audio;
                });
                if (state->stop) {
                    break;
                }
                do_serial = state->want_serial;
                do_audio = state->want_audio;
                state->want_serial = false;
                state->want_audio = false;
            }
            if (do_serial) {
                auto found_ports = io::listSerialPorts();
                std::lock_guard<std::mutex> lock(state->mutex);
                if (!state->stop) {
                    state->ports = std::move(found_ports);
                    state->serial_ready = true;
                }
            }
            if (do_audio) {
                std::vector<audio::AudioDeviceInfo> found_inputs;
                std::vector<audio::AudioDeviceInfo> found_outputs;
                audio::AudioEngine::listDevices(&found_inputs, &found_outputs);
                std::lock_guard<std::mutex> lock(state->mutex);
                if (!state->stop) {
                    state->inputs = std::move(found_inputs);
                    state->outputs = std::move(found_outputs);
                    state->audio_ready = true;
                }
            }
        }
    });
}

void DesktopApp::stopDeviceWorker()
{
    if (device_scan_state_) {
        std::lock_guard<std::mutex> lock(device_scan_state_->mutex);
        device_scan_state_->stop = true;
        device_scan_state_->want_serial = false;
        device_scan_state_->want_audio = false;
    }
    if (device_scan_state_) {
        device_scan_state_->cv.notify_all();
    }
    if (device_worker_.joinable()) {
        device_worker_.join();
    }
}

void DesktopApp::requestSerialPortsRefresh()
{
    if (!device_scan_state_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(device_scan_state_->mutex);
        if (device_scan_state_->stop) {
            return;
        }
        device_scan_state_->want_serial = true;
    }
    device_scan_state_->cv.notify_one();
}

void DesktopApp::requestAudioDevicesRefresh()
{
    if (!device_scan_state_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(device_scan_state_->mutex);
        if (device_scan_state_->stop) {
            return;
        }
        device_scan_state_->want_audio = true;
    }
    device_scan_state_->cv.notify_one();
}

void DesktopApp::applySerialPorts(std::vector<std::string> new_ports)
{
    const std::string prev_port(port_input_);
    ports_ = std::move(new_ports);
    std::stable_sort(ports_.begin(), ports_.end(),
                     [](const std::string& a, const std::string& b) {
                         return portPriority(a) < portPriority(b);
                     });
    if (!ports_.empty()) {
        int matched = -1;
        if (!prev_port.empty()) {
            for (int i = 0; i < static_cast<int>(ports_.size()); ++i) {
                if (ports_[static_cast<size_t>(i)] == prev_port) {
                    matched = i;
                    break;
                }
            }
        }
        if (matched >= 0) {
            port_index_ = matched;
        } else if (port_index_ < 0 || port_index_ >= static_cast<int>(ports_.size())) {
            port_index_ = 0;
        }
        if (!custom_port_mode_) {
            std::snprintf(port_input_, sizeof(port_input_), "%s",
                          ports_[static_cast<size_t>(port_index_)].c_str());
        }
    } else {
        port_index_ = -1;
    }
}

void DesktopApp::consumeAsyncDeviceResults()
{
    if (!device_scan_state_) {
        return;
    }
    bool have_serial = false;
    bool have_audio = false;
    std::vector<std::string> next_ports;
    std::vector<audio::AudioDeviceInfo> next_inputs;
    std::vector<audio::AudioDeviceInfo> next_outputs;
    {
        std::lock_guard<std::mutex> lock(device_scan_state_->mutex);
        if (device_scan_state_->serial_ready) {
            next_ports.swap(device_scan_state_->ports);
            device_scan_state_->serial_ready = false;
            have_serial = true;
        }
        if (device_scan_state_->audio_ready) {
            next_inputs.swap(device_scan_state_->inputs);
            next_outputs.swap(device_scan_state_->outputs);
            device_scan_state_->audio_ready = false;
            have_audio = true;
        }
    }
    if (have_serial) {
        applySerialPorts(std::move(next_ports));
    }
    if (have_audio) {
        const bool had_list = has_audio_device_list_;
        const bool changed = applyAudioDevices(std::move(next_inputs), std::move(next_outputs));
        has_audio_device_list_ = true;
        if (had_list && changed) {
            const auto snap = engine_.audio().snapshot();
            if (snap.running && !snap.input_name.empty() && snap.input_name != "Network Audio") {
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
        }
    }
}

void DesktopApp::shutdown()
{
    if (update_thread_.joinable()) {
        // Detach if an async HTTPS check is still in-flight so window close never stalls;
        // the worker only touches the ref-counted UpdateAsyncState.
        update_thread_.detach();
    }
    stopDeviceWorker();
    engine_.radio().requestStop();
    engine_.requestStopNetAudio();
    stopConnWorker();
    engine_.stopNetAudio();
    engine_.radio().disconnect();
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
    std::ifstream in("tefdeck-ui.cfg");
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
        } else if (key == "conn_mode") {
            if (value == "tcp") conn_mode_ = 1;
            else if (value == "audio_only") conn_mode_ = 2;
            else conn_mode_ = 0;
        } else if (key == "signal_mode") {
            engine::SignalMode parsed_sm = engine::SignalMode::Audio;
            if (engine::parseSignalMode(value, &parsed_sm)) {
                signal_mode_ = parsed_sm;
                iq_sdr_enabled_ = (signal_mode_ == engine::SignalMode::Iq40k);
                engine_.setSignalMode(signal_mode_);
            }
        } else if (key == "signal_unit") {
            protocol::SignalUnit parsed_u = protocol::SignalUnit::Dbf;
            if (protocol::parseSignalUnit(value, &parsed_u)) {
                signal_unit_ = parsed_u;
            }
        } else if (key == "scale") {
            char* endp = nullptr;
            const double v = std::strtod(value.c_str(), &endp);
            if (endp != nullptr && *endp == '\0' && std::isfinite(v)) {
                ui_scale_ = static_cast<float>(std::clamp(v, 0.85, 1.5));
            }
        } else if (key == "auto_check_updates") {
            update_prefs_.auto_check_updates = (value != "0" && value != "false");
        } else if (key == "last_update_check") {
            char* endp = nullptr;
            const long long v = std::strtoll(value.c_str(), &endp, 10);
            if (endp != nullptr && *endp == '\0' && v >= 0) {
                update_prefs_.last_check_epoch = static_cast<int64_t>(v);
            }
        } else if (key == "skipped_version") {
            update_prefs_.skipped_version = engine::normalizeVersionString(value);
        } else if (key == "update_source") {
            const int src = std::atoi(value.c_str());
            if (src == 1) update_prefs_.update_source = engine::UpdateSource::GitHubOnly;
            else if (src == 2) update_prefs_.update_source = engine::UpdateSource::MirrorOnly;
            else update_prefs_.update_source = engine::UpdateSource::Auto;
        } else if (key == "update_mirror") {
            update_prefs_.mirror_template = value;
            std::snprintf(update_mirror_buf_, sizeof(update_mirror_buf_), "%s", value.c_str());
        } else if (key == "wf_auto_scale") {
            wf_auto_scale_ = (value != "0" && value != "false");
        }
    }
}

void DesktopApp::saveUiPrefs()
{
    std::ofstream out("tefdeck-ui.cfg", std::ios::trunc);
    if (!out) {
        return;
    }
    auto sanitizeLine = [](const std::string& raw) {
        std::string clean;
        clean.reserve(raw.size());
        for (unsigned char ch : raw) {
            if (ch != '\r' && ch != '\n' && ch != '\0') {
                clean.push_back(static_cast<char>(ch));
            }
        }
        return clean;
    };
    out << "language=" << (ui_chinese_ ? "zh" : "en") << "\n";
    out << "theme=" << (ui_light_ ? "light" : "dark") << "\n";
    const char* conn_mode_str = conn_mode_ == 1 ? "tcp" : (conn_mode_ == 2 ? "audio_only" : "serial");
    out << "conn_mode=" << conn_mode_str << "\n";
    out << "signal_mode=" << engine::signalModeKey(signal_mode_) << "\n";
    out << "signal_unit=" << protocol::signalUnitKey(signal_unit_) << "\n";
    out << "scale=" << ui_scale_ << "\n";
    out << "auto_check_updates=" << (update_prefs_.auto_check_updates ? "1" : "0") << "\n";
    out << "last_update_check=" << update_prefs_.last_check_epoch << "\n";
    out << "skipped_version=" << sanitizeLine(update_prefs_.skipped_version) << "\n";
    out << "update_source=" << static_cast<int>(update_prefs_.update_source) << "\n";
    out << "update_mirror=" << sanitizeLine(update_prefs_.mirror_template) << "\n";
    out << "wf_auto_scale=" << (wf_auto_scale_ ? "1" : "0") << "\n";
}

void DesktopApp::openReleaseUrl(const std::string& url)
{
    if (!engine::isOfficialReleaseUrl(url)) {
        return;
    }
#ifdef _WIN32
    ShellExecuteA(nullptr, "open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
#else
#if defined(__APPLE__)
    std::string cmd = "open";
#else
    std::string cmd = "xdg-open";
#endif
    std::string target = url;
    char* argv[] = {cmd.data(), target.data(), nullptr};
    pid_t pid = -1;
    if (::posix_spawnp(&pid, cmd.c_str(), nullptr, nullptr, argv, environ) == 0 && pid > 0) {
        // Reap launcher asynchronously so no zombie process leaks without blocking UI.
        std::thread([pid]() {
            int st = 0;
            while (::waitpid(pid, &st, 0) < 0 && errno == EINTR) {
            }
        }).detach();
    }
#endif
}

void DesktopApp::startUpdateCheck(bool manual)
{
    {
        std::lock_guard<std::mutex> lock(update_state_->mutex);
        if (update_state_->checking) {
            return;
        }
        update_state_->checking = true;
        if (manual) {
            update_state_->status_en = "Checking for updates...";
            update_state_->status_zh = "正在检查更新...";
        }
    }
    if (update_thread_.joinable()) {
        update_thread_.join();
    }

    const int64_t now_epoch = std::chrono::duration_cast<std::chrono::seconds>(
                                  std::chrono::system_clock::now().time_since_epoch())
                                  .count();
    update_prefs_.last_check_epoch = now_epoch;
    saveUiPrefs();

    auto shared = update_state_;
    const engine::UpdatePrefs prefs_copy = update_prefs_;
    const std::string cur_ver = engine::appVersionString();
    const engine::TargetPlatform platform = engine::currentHostPlatform();

    update_thread_ = std::thread([shared, prefs_copy, cur_ver, platform, manual]() {
        std::string body;
        std::string err;
        const bool ok = engine::fetchLatestReleaseJson(cur_ver, prefs_copy, &body, &err);
        engine::ReleaseInfo rel;
        const bool parsed = ok && engine::parseLatestReleaseJson(body, platform, &rel);

        std::lock_guard<std::mutex> lock(shared->mutex);
        shared->checking = false;
        if (!ok) {
            if (manual) {
                shared->status_en = "Update check failed: " + (err.empty() ? "network error" : err);
                shared->status_zh = "检查更新失败：" + (err.empty() ? "网络错误" : err);
            }
            return;
        }
        if (!parsed) {
            if (manual) {
                shared->status_en = "No valid release found.";
                shared->status_zh = "暂无可用发布版本。";
            }
            return;
        }

        shared->release = rel;
        if (engine::shouldNotifyUpdate(cur_ver, rel, prefs_copy, manual)) {
            shared->available = true;
            shared->banner_dismissed = false;
            shared->status_en = "New version " + rel.tag + " available!";
            shared->status_zh = "发现新版本 " + rel.tag + "！";
        } else if (engine::compareSemVer(rel.version, cur_ver) <= 0) {
            shared->available = false;
            if (manual) {
                shared->status_en = "You are up to date (v" + cur_ver + ").";
                shared->status_zh = "当前已是最新版本（v" + cur_ver + "）。";
            }
        } else if (manual) {
            shared->available = true;
            shared->status_en = "New version " + rel.tag + " available!";
            shared->status_zh = "发现新版本 " + rel.tag + "！";
        }
    });
}

void DesktopApp::applyUiStyle()
{
    applyUiStyleImpl(ImGui::GetStyle(), ui_light_, ui_scale_);
    ImGui::GetIO().FontGlobalScale = ui_scale_ / std::max(1.0f, dpi_scale_);
}

void DesktopApp::saveFavorites()
{
    if (!favorites_.save("tefdeck-favorites.json")) {
        status_message_ = tr("Failed to save favorites", "保存收藏夹失败");
    }
}

void DesktopApp::saveServerProfiles()
{
    if (!server_profiles_.save("tefdeck-servers.json", true)) {
        status_message_ = tr("Failed to save server profiles", "保存服务器配置失败");
    }
}

void DesktopApp::connectServerProfile(const engine::ServerProfile& profile)
{
    engine::TcpConnectOptions opts;
    opts.host = profile.host;
    opts.port = profile.port;
    opts.password = profile.password;
    opts.guest_only = profile.guest_only;
    opts.auto_reconnect = profile.auto_reconnect;
    opts.profile_id = profile.id;
    opts.profile_name = profile.name;

    active_tcp_profile_id_ = profile.id;
    active_tcp_host_ = profile.host;
    active_tcp_port_ = profile.port;
    active_tcp_password_ = profile.password;
    active_tcp_guest_ = profile.guest_only;
    active_tcp_auto_reconnect_ = profile.auto_reconnect;
    status_message_.clear();

    enqueueConnTask([this, opts]() {
        (void)engine_.radio().connectTcp(opts);
    });

    // Apply companion network audio mode from the server profile.
    // Never reuse stale cap_net from a previous server; use fresh default state until
    // the new server advertises its own @CAP,net.
    active_profile_has_custom_audio_url_ = !profile.audio_stream_url.empty();
    applied_cap_net_endpoints_ = false;
    audio::NetAudioMode amode = audio::NetAudioMode::None;
    (void)audio::parseNetAudioMode(profile.audio_mode, &amode);
    const std::string effective_url =
        profile.audio_stream_url.empty()
            ? (amode == audio::NetAudioMode::WsPull
                   ? audio::defaultWsAudioUrlForHost(profile.host)
                   : engine::buildCompanionHttpAudioUrl(profile.host, engine::RadioState {}))
            : profile.audio_stream_url;
    std::snprintf(net_audio_url_buf_, sizeof(net_audio_url_buf_), "%s", effective_url.c_str());
    net_audio_rtp_port_ = profile.rtp_port > 0 ? profile.rtp_port : 5004;
    net_audio_mode_idx_ = static_cast<int>(amode);
    if (amode != audio::NetAudioMode::None &&
        (amode != audio::NetAudioMode::HttpPull || !effective_url.empty())) {
        audio::NetAudioConfig acfg;
        acfg.mode = amode;
        acfg.http_url = effective_url;
        acfg.password = profile.password;
        acfg.rtp_port = static_cast<uint16_t>(std::clamp(net_audio_rtp_port_, 1, 65535));
        const std::string out_id =
            outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
        audio_error_.clear();
        engine_.requestStopNetAudio();
        enqueueConnTask([this, acfg, out_id]() {
            (void)engine_.startNetAudio(acfg, out_id);
        });
    } else if (engine_.isNetAudioRunning()) {
        engine_.requestStopNetAudio();
        enqueueConnTask([this]() {
            engine_.stopNetAudio();
        });
    }
}

void DesktopApp::connectSelectedServer()
{
    const auto& profiles = server_profiles_.profiles();
    if (selected_server_index_ >= 0 &&
        selected_server_index_ < static_cast<int>(profiles.size())) {
        connectServerProfile(profiles[static_cast<size_t>(selected_server_index_)]);
        return;
    }
    std::string host;
    uint16_t port = 7373;
    if (!io::TcpTransport::parseEndpoint(quick_tcp_endpoint_, &host, &port, 7373)) {
        status_message_ = tr("Invalid host:port", "无效的 host:port 地址");
        return;
    }
    engine::ServerProfile tmp;
    tmp.name = host + ":" + std::to_string(port);
    tmp.host = host;
    tmp.port = port;
    tmp.password = quick_tcp_password_;
    tmp.guest_only = quick_tcp_guest_;
    tmp.auto_reconnect = quick_tcp_auto_reconnect_;
    connectServerProfile(tmp);
}

void DesktopApp::stepTune(int direction)
{
    if (radio_.auth_role == engine::AuthRole::Guest) {
        return;
    }
    int step_khz = 100;
    if (ext_step_hz_ >= 1000) {
        step_khz = ext_step_hz_ / 1000;
    } else if (radio_.step_hz >= 1000) {
        step_khz = static_cast<int>(radio_.step_hz / 1000U);
    } else if (radio_.step_khz > 0) {
        step_khz = radio_.step_khz;
    }
    step_khz = std::max(1, step_khz);
    const bool is_ext = (radio_.protocol_mode == protocol::ProtocolMode::Extended);
    // Clamp by band (not radio_.mode) so AIR/VHF/UHF AM never snaps down to 32.766 MHz.
    const int min_khz = static_cast<int>(protocol::minFreqHz(radio_.band, is_ext) / 1000U);
    const int max_khz = static_cast<int>(protocol::maxFreqHz(radio_.band, is_ext) / 1000U);
    const int nf = std::clamp(freq_khz_ + direction * step_khz, min_khz, max_khz);
    freq_khz_ = nf;
    last_snapshot_freq_ = nf;
    has_last_snapshot_freq_ = true;
    engine_.radio().tuneSmartKhz(static_cast<uint32_t>(nf));
}

void DesktopApp::applyFrequencyInputText(const std::string& raw)
{
    const bool is_ext = (radio_.protocol_mode == protocol::ProtocolMode::Extended);
    const std::optional<uint32_t> parsed_hz =
        protocol::parseFrequencyInputHz(raw, radio_.band, is_ext);
    if (!parsed_hz.has_value()) {
        return;
    }
    const uint32_t hz = *parsed_hz;
    if (is_ext) {
        // Smart band-switching when typing a frequency directly in Extended mode.
        const protocol::Band target_band =
            protocol::inferBandForFrequencyHz(hz, radio_.band);
        if (target_band != radio_.band) {
            engine_.radio().setBandSmart(target_band);
            band_index_ = static_cast<int>(target_band);
        }
    }
    freq_khz_ = static_cast<int>(hz / 1000U);
    last_snapshot_freq_ = freq_khz_;
    has_last_snapshot_freq_ = true;
    engine_.radio().tuneSmartHz(hz);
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
            const auto fmt = static_cast<audio::RecordingFormat>(std::clamp(rec_format_index_, 0, 2));
            const std::string out_path =
                fmt == audio::RecordingFormat::Wav ? "tefdeck-recording.wav"
                                                   : "tefdeck-recording.mp3";
            std::snprintf(record_path_, sizeof(record_path_), "%s", out_path.c_str());
            engine_.recorder().configureGate(rec_gate_enabled_,
                                             static_cast<double>(rec_gate_threshold_db_),
                                             static_cast<double>(rec_gate_hold_sec_) * 1000.0);
            if (!engine_.startRecording(record_path_, fmt)) {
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
    if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) {
        stepTune(-1);
    }
    if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) {
        stepTune(1);
    }
}

bool DesktopApp::applyAudioDevices(std::vector<audio::AudioDeviceInfo> new_inputs,
                                   std::vector<audio::AudioDeviceInfo> new_outputs)
{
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
    if (!audio::saveAudioPreferences("tefdeck-audio.cfg", audio_prefs_)) {
        audio_error_ = "Failed to save tefdeck-audio.cfg";
    }
}

void DesktopApp::applyHandshakeDefaults()
{
    if (radio_.auth_role == engine::AuthRole::Guest) {
        return;
    }
    auto& radio = engine_.radio();
    // Note: RadioController automatically sends @CAP once right after OK.
    if (radio_.transport_kind != engine::TransportKind::XdrTcp) {
        radio.setVolume(volume_);
        radio.setDeemphasis(deemphasis_);
        radio.setAgc(agc_);
        radio.setOutputMode(output_mode_);
        radio.setAntenna(antenna_);
        radio.setSquelch(squelch_);
        radio.setEqIms(eq_, ims_);
    }
}

void DesktopApp::pollEngine()
{
    consumeAsyncDeviceResults();
    engine_.poll();
    radio_ = engine_.radio().snapshot();
    const uint64_t now = nowMs();
    // 机内直采实时循环：空闲后自动续发下一段流式请求，直到暂停或切换来源
    if (dsp_ring_live_running_) {
        const bool can_run = radio_.connected && radio_.session_ready &&
                             radio_.auth_role != engine::AuthRole::Guest &&
                             dsp_ring_iq_view_;
        if (!can_run) {
            dsp_ring_live_running_ = false;
        } else {
            const dsp::DspRingIqStatus iq_st =
                engine_.radio().dspRingIqStatus();
            const uint64_t done_blocks = iq_st.stats.blocks_completed;
            if (done_blocks != dsp_ring_live_last_blocks_) {
                dsp_ring_live_last_blocks_ = done_blocks;
                dsp_ring_live_last_progress_ms_ = now;
            }
            const bool first = dsp_ring_live_last_req_ms_ == 0;
            const bool busy = iq_st.stream_active || iq_st.request_pending;
            const bool idle_ready = !busy && now - dsp_ring_live_last_req_ms_ >= 120U;
            const bool stalled = busy && (now - dsp_ring_live_last_progress_ms_ > 4000U) &&
                                 (now - dsp_ring_live_last_req_ms_ > 3000U);
            if (first || idle_ready || stalled) {
                dsp_ring_live_last_req_ms_ = now;
                if (dsp_ring_live_last_progress_ms_ == 0) {
                    dsp_ring_live_last_progress_ms_ = now;
                }
                if (!engine_.radio().requestExtIqStream(dsp_ring_iq_blocks_)) {
                    dsp_ring_live_running_ = false;
                }
            }
        }
    }
    if (last_device_check_ms_ == 0) {
        last_device_check_ms_ = now;
    } else if (now - last_device_check_ms_ >= 3000U) {
        last_device_check_ms_ = now;
        requestAudioDevicesRefresh();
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

    // Poll WEFAX UTC scheduler once per second (handles midnight wraparound safely).
    const uint64_t now_utc_sec = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
    if (now_utc_sec != last_wefax_sched_poll_sec_) {
        last_wefax_sched_poll_sec_ = now_utc_sec;
        const auto ev = engine_.wefaxScheduler().tick(now_utc_sec);
        if (ev.type == engine::WefaxScheduleEventType::Start) {
            engine_.decoders().configureWefaxLpm(ev.entry.lpm);
            engine_.decoders().configureWefaxSlant(wefax_auto_slant_,
                                                   static_cast<double>(wefax_manual_slant_ppm_));
            engine_.decoders().selectMode(decode::DecoderMode::WEFAX);
            if (radio_.session_ready && radio_.auth_role != engine::AuthRole::Guest &&
                ev.entry.freq_hz > 0) {
                engine_.radio().tune(static_cast<uint32_t>(ev.entry.freq_hz / 1000ULL));
            }
            if (!engine_.audio().isRunning()) {
                (void)engine_.startAudio(audio_prefs_.input_id, audio_prefs_.output_id);
            }
            status_message_ = std::string(tr("WEFAX schedule started: ", "WEFAX 定时接收已启动: ")) +
                              ev.entry.name;
        } else if (ev.type == engine::WefaxScheduleEventType::Stop) {
            if (ev.entry.auto_save_image) {
                const decode::WefaxImage& img = engine_.decoders().wefaxImage();
                if (img.width > 0 && img.lines > 0) {
                    const std::string base_name =
                        "wefax-sched-" + std::to_string(now_utc_sec) + ".png";
                    std::string png_path = base_name;
                    if (!ev.entry.save_dir.empty()) {
                        png_path = ev.entry.save_dir;
                        if (png_path.back() != '/' && png_path.back() != '\\') {
                            png_path.push_back('/');
                        }
                        png_path += base_name;
                    }
                    std::string save_err;
                    if (engine::saveWefaxImagePng(img, png_path, &save_err)) {
                        status_message_ =
                            std::string(tr("WEFAX scheduled image saved: ", "WEFAX 定时图像已保存: ")) +
                            png_path;
                    } else {
                        status_message_ =
                            std::string(tr("WEFAX scheduled save failed: ", "WEFAX 定时保存失败: ")) +
                            save_err;
                    }
                }
            }
        }
    }

    if (radio_.has_level) {
        const float lvl = static_cast<float>(radio_.level_dbf);
        signal_history_.push_back(lvl);
        while (signal_history_.size() > kHistoryPoints) {
            signal_history_.pop_front();
        }
        if (lvl >= smeter_peak_dbf_ || now - smeter_peak_ms_ > 1500U) {
            smeter_peak_dbf_ = lvl;
            smeter_peak_ms_ = now;
        }
    }
    audio_history_.push_back(engine_.audioLevelDbfs());
    while (audio_history_.size() > kHistoryPoints) {
        audio_history_.pop_front();
    }

    const bool endpoint_changed =
        (!radio_.endpoint_label.empty() && radio_.endpoint_label != last_endpoint_label_);
    const bool session_disconnected = (!radio_.connected && was_connected_);
    const bool session_newly_ready = (radio_.session_ready && !was_session_ready_);
    if (endpoint_changed || session_disconnected) {
        has_synced_remote_controls_ = false;
        has_last_snapshot_freq_ = false;
        synced_step_hz_ = 0;
        last_mode_for_options_ = -1;
        last_demod_for_options_ = -1;
        last_band_for_options_ = -1;
        last_bw_for_options_ = -1;
        was_has_info_ = false;
        scan_hover_freq_khz_ = -1.0;
        scan_viewport_.reset();
        signal_history_.clear();
        smeter_peak_dbf_ = -20.0f;
        smeter_peak_ms_ = 0;
        last_surfaced_error_code_.clear();
        dsp_ring_live_running_ = false;
        if (!radio_.endpoint_label.empty()) {
            last_endpoint_label_ = radio_.endpoint_label;
        }
    } else if (session_newly_ready) {
        has_synced_remote_controls_ = false;
        has_last_snapshot_freq_ = false;
        last_mode_for_options_ = -1;
        last_demod_for_options_ = -1;
        last_band_for_options_ = -1;
        last_bw_for_options_ = -1;
        last_surfaced_error_code_.clear();
    }

    const bool info_newly_arrived = (radio_.has_info && !was_has_info_);
    if (info_newly_arrived ||
        (has_last_snapshot_freq_ && static_cast<int>(radio_.freq_khz) != last_snapshot_freq_)) {
        freq_khz_ = static_cast<int>(radio_.freq_khz);
        last_snapshot_freq_ = freq_khz_;
        has_last_snapshot_freq_ = true;
    } else if (!has_last_snapshot_freq_) {
        freq_khz_ = static_cast<int>(radio_.freq_khz);
        last_snapshot_freq_ = freq_khz_;
        has_last_snapshot_freq_ = true;
    }
    const bool band_changed = (static_cast<int>(radio_.band) != last_band_for_options_);
    band_index_ = static_cast<int>(radio_.band);
    demod_index_ = engine::signalPresetIndex(radio_.raw_mode, radio_.demod);
    if (radio_.step_hz != synced_step_hz_) {
        synced_step_hz_ = radio_.step_hz;
        if (radio_.step_hz > 0) {
            ext_step_hz_ = static_cast<int>(radio_.step_hz);
        } else {
            ext_step_hz_ = static_cast<int>(engine::defaultStepHzForBand(radio_.band));
        }
    } else if (band_changed && radio_.step_hz == 0) {
        ext_step_hz_ = static_cast<int>(engine::defaultStepHzForBand(radio_.band));
    }
    if (!radio_.last_error_code.empty() &&
        radio_.last_error_code != last_surfaced_error_code_) {
        last_surfaced_error_code_ = radio_.last_error_code;
        status_message_ = std::string(tr("Device error: @ERR,", "设备返回错误：@ERR,")) +
                          radio_.last_error_code +
                          (radio_.last_error_detail.empty()
                               ? ""
                               : ("," + radio_.last_error_detail));
    } else if (radio_.last_error_code.empty()) {
        last_surfaced_error_code_.clear();
    }
    // Mirror remote echoed receiver settings back into UI widgets when values change on the wire.
    if (radio_.session_ready) {
        if (!has_synced_remote_controls_ || radio_.volume != synced_volume_) {
            volume_ = radio_.volume;
            synced_volume_ = radio_.volume;
        }
        if (!has_synced_remote_controls_ || radio_.squelch != synced_squelch_) {
            squelch_ = radio_.squelch;
            synced_squelch_ = radio_.squelch;
        }
        if (!has_synced_remote_controls_ || radio_.deemphasis != synced_deemphasis_) {
            deemphasis_ = radio_.deemphasis;
            synced_deemphasis_ = radio_.deemphasis;
        }
        if (!has_synced_remote_controls_ || radio_.agc != synced_agc_) {
            agc_ = radio_.agc;
            synced_agc_ = radio_.agc;
        }
        if (!has_synced_remote_controls_ || radio_.output_mode != synced_output_mode_) {
            output_mode_ = radio_.output_mode;
            synced_output_mode_ = radio_.output_mode;
        }
        if (!has_synced_remote_controls_ || radio_.antenna != synced_antenna_) {
            antenna_ = radio_.antenna;
            synced_antenna_ = radio_.antenna;
        }
        if (!has_synced_remote_controls_ || radio_.eq_enabled != synced_eq_) {
            eq_ = radio_.eq_enabled;
            synced_eq_ = radio_.eq_enabled;
        }
        if (!has_synced_remote_controls_ || radio_.ims_enabled != synced_ims_) {
            ims_ = radio_.ims_enabled;
            synced_ims_ = radio_.ims_enabled;
        }
        if (!has_synced_remote_controls_ || radio_.nr_enabled != synced_nr_) {
            nr_ = radio_.nr_enabled;
            synced_nr_ = radio_.nr_enabled;
        }
        if (!has_synced_remote_controls_ || radio_.no_mute_tuning != synced_no_mute_tuning_) {
            no_mute_tuning_ = radio_.no_mute_tuning;
            synced_no_mute_tuning_ = radio_.no_mute_tuning;
        }
        has_synced_remote_controls_ = true;
    } else {
        has_synced_remote_controls_ = false;
    }
    const int effective_bw_hz =
        radio_.bandwidth_hz > 0
            ? radio_.bandwidth_hz
            : (radio_.bandwidth > 0 ? radio_.bandwidth : radio_.bw_khz * 1000);
    if (radio_.mode != static_cast<protocol::TunerMode>(last_mode_for_options_) ||
        static_cast<int>(radio_.demod) != last_demod_for_options_ ||
        static_cast<int>(radio_.band) != last_band_for_options_ ||
        effective_bw_hz != last_bw_for_options_ ||
        info_newly_arrived) {
        last_mode_for_options_ = static_cast<int>(radio_.mode);
        last_demod_for_options_ = static_cast<int>(radio_.demod);
        last_band_for_options_ = static_cast<int>(radio_.band);
        last_bw_for_options_ = effective_bw_hz;
        const auto options = protocol::bandwidthOptionsForDemod(radio_.demod);
        const int matched = protocol::findBandwidthOptionIndex(options, effective_bw_hz);
        bandwidth_index_ = matched >= 0 ? matched : 0;
    }
    was_has_info_ = radio_.has_info;

    if (radio_.session_ready && !was_session_ready_) {
        applyHandshakeDefaults();
        if (radio_.transport_kind == engine::TransportKind::XdrTcp &&
            !radio_.active_profile_id.empty()) {
            if (server_profiles_.touchConnected(radio_.active_profile_id, radio_.rtt_ms)) {
                selected_server_index_ = 0;
                saveServerProfiles();
            }
        }
    }
    // Sync SignalMode back to UI when ConsoleEngine auto-routes from firmware @SIG fmt=...
    const engine::SignalMode eng_sm = engine_.signalMode();
    if (eng_sm != signal_mode_) {
        signal_mode_ = eng_sm;
        iq_sdr_enabled_ = (signal_mode_ == engine::SignalMode::Iq40k);
        if (signal_mode_ == engine::SignalMode::DiscIf) {
            wf_range_index_ = 4;
        }
        if (signal_mode_ == engine::SignalMode::Iq40k &&
            engine::isDspMemoryIqFormat(radio_.sig_format, radio_.iq_mode, radio_.sig_tap)) {
            // 收到固件 @SIG,iq,mem 自动路由时，无缝切入 USB 连续 IQ（48 kHz）来源
            dsp_ring_iq_view_ = false;
            preferred_iq_source_ = engine::IqSourceKind::UsbUacMem;
            const std::string eff_tap = engine::resolveEffectiveSigTap(
                radio_.raw_mode, radio_.sig_format, radio_.iq_mode, radio_.sig_tap);
            (void)eff_tap;
            status_message_ = tr("Switched to USB IQ (48 kHz)",
                                 "已切换到 USB 连续 IQ（48 kHz）");
        }
    }
    // Apply self-described companion network audio endpoints once @CAP,net arrives on XDR TCP.
    if (!radio_.connected) {
        applied_cap_net_endpoints_ = false;
    } else if (radio_.transport_kind == engine::TransportKind::XdrTcp &&
               radio_.has_capabilities && radio_.cap_has_net &&
               !applied_cap_net_endpoints_ && !active_tcp_host_.empty()) {
        applied_cap_net_endpoints_ = true;
        if (!active_profile_has_custom_audio_url_) {
            const std::string resolved_http =
                net_audio_mode_idx_ == 3
                    ? audio::defaultWsAudioUrlForHost(active_tcp_host_)
                    : engine::buildCompanionHttpAudioUrl(active_tcp_host_, radio_);
            if (!resolved_http.empty()) {
                const bool changed = (resolved_http != net_audio_url_buf_);
                std::snprintf(net_audio_url_buf_, sizeof(net_audio_url_buf_), "%s",
                              resolved_http.c_str());
                if (changed && (net_audio_mode_idx_ == 1 || net_audio_mode_idx_ == 3) &&
                    engine_.isNetAudioRunning()) {
                    audio::NetAudioConfig acfg;
                    acfg.mode = net_audio_mode_idx_ == 3 ? audio::NetAudioMode::WsPull
                                                         : audio::NetAudioMode::HttpPull;
                    acfg.http_url = resolved_http;
                    acfg.password = active_tcp_password_;
                    acfg.rtp_port = static_cast<uint16_t>(std::clamp(net_audio_rtp_port_, 1, 65535));
                    const std::string out_id =
                        outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
                    engine_.requestStopNetAudio();
                    enqueueConnTask([this, acfg, out_id]() {
                        (void)engine_.startNetAudio(acfg, out_id);
                    });
                }
            }
        }
        if (radio_.cap_net_rtp_port > 0 && radio_.cap_net_rtp_port <= 65535) {
            net_audio_rtp_port_ = radio_.cap_net_rtp_port;
        }
    }
    was_session_ready_ = radio_.session_ready;
    was_connected_ = radio_.connected;
}

engine::RoutingContext DesktopApp::buildRoutingContext() const
{
    engine::RoutingContext ctx;
    if (radio_.connected) {
        ctx.control_connected = true;
        ctx.control_plane = radio_.transport_kind == engine::TransportKind::XdrTcp
                                ? engine::ControlPlane::XdrTcp
                                : engine::ControlPlane::UsbSerial;
    } else {
        ctx.control_connected = false;
        ctx.control_plane = conn_mode_ == 2
                                ? engine::ControlPlane::AudioOnly
                                : (conn_mode_ == 1 ? engine::ControlPlane::XdrTcp
                                                   : engine::ControlPlane::UsbSerial);
    }

    const auto na_stat = engine_.netAudio().status();
    const auto audio_snap = engine_.audio().snapshot();
    if (na_stat.running) {
        ctx.data_running = true;
        ctx.data_plane = na_stat.mode == audio::NetAudioMode::RtpPush
                             ? engine::DataPlane::RtpPush
                             : engine::DataPlane::HttpPull;
    } else if (audio_snap.running) {
        const engine::DataPlane dp =
            engine::classifyLocalInputDataPlane(audio_snap.input_name, radio_.cap_has_i2s);
        if (dp == engine::DataPlane::None) {
            ctx.data_running = false;
            ctx.data_plane = engine::DataPlane::None;
        } else {
            ctx.data_running = true;
            ctx.data_plane = dp;
        }
    } else {
        ctx.data_running = false;
        ctx.data_plane = engine::DataPlane::None;
    }

    ctx.signal_mode = signal_mode_;
    ctx.active_decoder = engine_.decoders().activeMode();
    ctx.cap_has_i2s = radio_.cap_has_i2s;
    ctx.tuner_band = radio_.band;
    ctx.tuner_demod = radio_.demod;
    ctx.tuner_raw_mode = radio_.raw_mode;
    const auto iq_cfg = engine_.iqDemodulator().config();
    ctx.iq_demod_mode = iq_cfg.mode;
    ctx.iq_bandwidth_hz = iq_cfg.bandwidth_hz;
    ctx.cap_ssb = radio_.cap_ssb;
    ctx.cap_iq_supported = radio_.cap_iq_supported;
    ctx.cap_iq_complex_supported = radio_.cap_iq_complex_supported;
    ctx.cap_disc_supported = radio_.cap_disc_supported;
    return ctx;
}

void DesktopApp::applySpectrumRouting()
{
    engine::SpectrumRoutingInput rin;
    rin.band = radio_.band;
    rin.demod = radio_.demod;
    rin.has_direct_if_iq = engine::hostSupportsDirectIfIq(
        radio_.connected,
        radio_.protocol_mode == protocol::ProtocolMode::Extended,
        radio_.cap_iq_supported,
        radio_.cap_dsp_ring_iq_known,
        radio_.cap_dsp_ring_iq,
        radio_.transport_kind == engine::TransportKind::XdrTcp,
        radio_.demod);
    rin.has_usb_iq = engine::canRequestDspMemoryIq(radio_);
    rin.has_audio_fft = true;
    rin.has_audio_iq = false;
    const auto na = engine_.netAudio().status();
    rin.audio_stream_running =
        engine_.audio().snapshot().running || na.running || na.connected;
    rin.selection = spectrum_source_;
    const auto decision = engine::resolveSpectrumRoute(rin);
    current_spectrum_route_ = decision;
    current_spectrum_route_valid_ = true;

    if (spectrum_disc_override_) {
        return;
    }
    const bool changed = !has_last_routed_spectrum_source_ ||
                         last_routed_spectrum_source_ != decision.effective_source;
    if (!changed) {
        // 切回频谱页后自动恢复机内直采实时流（频谱是状态视图，主界面零启停按钮）。
        if (decision.effective_source == engine::SpectrumSource::DirectIf40k &&
            !dsp_ring_live_running_ && radio_.connected && radio_.session_ready &&
            radio_.auth_role != engine::AuthRole::Guest) {
            dsp_ring_iq_view_ = true;
            dsp_ring_live_running_ = true;
            dsp_ring_live_last_req_ms_ = 0;
            dsp_ring_live_last_progress_ms_ = nowMs();
            dsp_ring_live_last_blocks_ =
                engine_.radio().dspRingIqStatus().stats.blocks_completed;
        }
        return;
    }
    const bool was_direct =
        has_last_routed_spectrum_source_ &&
        last_routed_spectrum_source_ == engine::SpectrumSource::DirectIf40k;
    const bool was_audio_fft =
        has_last_routed_spectrum_source_ &&
        last_routed_spectrum_source_ == engine::SpectrumSource::AudioFft;
    last_routed_spectrum_source_ = decision.effective_source;
    has_last_routed_spectrum_source_ = true;

    const bool writable = radio_.connected && radio_.session_ready &&
                          radio_.auth_role != engine::AuthRole::Guest;
    if (was_direct && decision.effective_source != engine::SpectrumSource::DirectIf40k) {
        dsp_ring_live_running_ = false;
        if (writable) {
            (void)engine_.radio().requestExtIqStop();
        }
    }
    if (decision.effective_source == engine::SpectrumSource::DirectIf40k) {
        if (signal_mode_ != engine::SignalMode::Audio) {
            setSignalMode(engine::SignalMode::Audio);
        }
        dsp_ring_iq_view_ = true;
        preferred_iq_source_ = engine::IqSourceKind::XdrDspRing;
        scope_view_enabled_ = false;
        engine_.dspRingIqSpectrum().clear();
        engine_.spectrum().clear();
        // 进入机内直采时自动开启实时瀑布（离开时发送 @IQ,stop 释放带宽）。
        dsp_ring_live_running_ = false;
        if (writable) {
            dsp_ring_live_running_ = true;
            dsp_ring_live_last_req_ms_ = 0;
            dsp_ring_live_last_progress_ms_ = nowMs();
            dsp_ring_live_last_blocks_ =
                engine_.radio().dspRingIqStatus().stats.blocks_completed;
        }
    } else if (decision.effective_source == engine::SpectrumSource::UsbIq48k) {
        dsp_ring_iq_view_ = false;
        dsp_ring_live_running_ = false;
        preferred_iq_source_ = engine::IqSourceKind::UsbUacMem;
        if (signal_mode_ != engine::SignalMode::Iq40k) {
            setSignalMode(engine::SignalMode::Iq40k);
        }
        engine_.spectrum().clear();
    } else {
        dsp_ring_iq_view_ = false;
        dsp_ring_live_running_ = false;
        if (signal_mode_ != engine::SignalMode::Audio) {
            setSignalMode(engine::SignalMode::Audio);
        }
        if (!was_audio_fft) {
            engine_.spectrum().clear();
        }
    }
}

void DesktopApp::setSignalMode(engine::SignalMode mode)
{
    signal_mode_ = mode;
    dsp_ring_iq_view_ = false;
    dsp_ring_live_running_ = false;
    iq_sdr_enabled_ = (mode == engine::SignalMode::Iq40k);
    dsp::IqDemodConfig cfg;
    cfg.enabled = iq_sdr_enabled_;
    cfg.mode = static_cast<dsp::IqDemodMode>(std::clamp(iq_sdr_mode_index_, 0, 4));
    cfg.offset_hz = static_cast<double>(std::clamp(iq_sdr_offset_hz_, -20000.0f, 20000.0f));
    cfg.bandwidth_hz = static_cast<double>(std::clamp(iq_sdr_bw_hz_, 200, 12000));
    cfg.swap_iq = iq_sdr_swap_;
    cfg.dc_remove = iq_sdr_dc_remove_;
    engine_.iqDemodulator().configure(cfg);
    engine_.setSignalMode(mode);
    if (mode == engine::SignalMode::DiscIf) {
        wf_range_index_ = 4; // 0-24 kHz wideband view for 12 kHz IF / discriminator
    }
    dismissed_hint_key_.clear();
    saveUiPrefs();
}

void DesktopApp::applySceneTemplate(int scene_idx)
{
    auto startLocalAudio = [&](bool prefer_usb) {
        requestAudioDevicesRefresh();
        if (prefer_usb && !inputs_.empty()) {
            for (size_t i = 0; i < inputs_.size(); ++i) {
                std::string lower = inputs_[i].name;
                for (char& ch : lower) {
                    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
                }
                if (lower.find("usb") != std::string::npos ||
                    lower.find("tef") != std::string::npos ||
                    lower.find("uac") != std::string::npos) {
                    input_index_ = static_cast<int>(i);
                    break;
                }
            }
        }
        net_audio_mode_idx_ = 0;
        engine_.requestStopNetAudio();
        const std::string in_id =
            inputs_.empty() ? "" : inputs_[static_cast<size_t>(input_index_)].id;
        const std::string out_id =
            outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
        audio_prefs_.input_id = in_id;
        audio_prefs_.output_id = out_id;
        audio_prefs_.monitor_enabled = monitor_enabled_;
        audio_prefs_.monitor_volume = monitor_volume_;
        persistAudioPrefs();
        const bool needs_dev_switch =
            prefer_usb && !inputs_.empty() &&
            engine_.audio().snapshot().input_name != inputs_[static_cast<size_t>(input_index_)].name;
        if (!engine_.audio().isRunning() || engine_.isNetAudioRunning() || needs_dev_switch) {
            if (engine_.audio().isRunning()) {
                engine_.stopAudio();
            }
            if (!engine_.startAudio(in_id, out_id)) {
                audio_error_ = engine_.audio().lastError();
            } else {
                audio_error_.clear();
            }
        }
    };

    if (scene_idx == 0) {
        // 场景 1：USB 一线数字直连（CDC 控制 + USB 连续 IQ）。
        conn_mode_ = 0;
        startLocalAudio(true);
        setSignalMode(radio_.cap_iq_complex_supported ? engine::SignalMode::Iq40k
                                                      : engine::SignalMode::Audio);
        status_message_ = tr("Scene applied: USB IQ (48 kHz).",
                             "已切换场景：USB 连续 IQ（48 kHz）。");
    } else if (scene_idx == 1) {
        // Scene 2: Remote station (XDR TCP + Companion Network Audio).
        conn_mode_ = 1;
        if (net_audio_mode_idx_ == 0) {
            net_audio_mode_idx_ = 2; // Default RTP Push :5004
        }
        setSignalMode(engine::SignalMode::Audio);
        server_modal_open_requested_ = true;
        status_message_ = tr("Scene applied: Remote XDR TCP + Network Audio.",
                             "已切换场景：远程接收站（XDR TCP + 网络音频）。");
    } else if (scene_idx == 2) {
        // Scene 3: Analog radio + 3.5 mm audio cable (DP-666 / standalone).
        conn_mode_ = 0;
        startLocalAudio(false);
        setSignalMode(engine::SignalMode::Audio);
        status_message_ = tr("Scene applied: Analog tuner + 3.5 mm sound card input.",
                             "已切换场景：模拟机 + 3.5mm 音频线输入。");
    } else if (scene_idx == 3) {
        // Scene 4: Audio-only / external transceiver decoder bench.
        conn_mode_ = 2;
        if (radio_.connected) {
            enqueueConnTask([this]() { engine_.radio().disconnect(); });
        }
        startLocalAudio(false);
        setSignalMode(engine::SignalMode::Audio);
        requested_tab_ = 2; // Jump to Decoders tab
        status_message_ = tr("Scene applied: Audio-only / external transceiver decoder mode.",
                             "已切换场景：纯音频 / 外置电台解码模式。");
    }
    saveUiPrefs();
}

void DesktopApp::applyRoutingHintAction(engine::HintAction action)
{
    switch (action) {
    case engine::HintAction::OpenDataPlane:
        data_plane_modal_open_requested_ = true;
        break;
    case engine::HintAction::SwitchToIq40k: {
        setSignalMode(engine::SignalMode::Iq40k);
        const auto rec = engine::recommendedIqForDecoder(engine_.decoders().activeMode());
        if (rec.should_apply) {
            iq_sdr_mode_index_ = static_cast<int>(rec.mode);
            iq_sdr_bw_hz_ = static_cast<int>(rec.bandwidth_hz);
            setSignalMode(engine::SignalMode::Iq40k);
        }
        status_message_ = tr("Switched signal mode to Continuous IQ (48 kHz).", "已切换到连续 IQ（48 kHz）。");
        break;
    }
    case engine::HintAction::SwitchToDiscIf:
        setSignalMode(engine::SignalMode::DiscIf);
        status_message_ = tr("Switched signal mode to Disc / IF passthrough.",
                             "已切换到 Disc / IF 宽带直通模式。");
        break;
    case engine::HintAction::SwitchToAudio:
        setSignalMode(engine::SignalMode::Audio);
        status_message_ = tr("Switched signal mode to Standard Audio.",
                             "已切回标准音频模式。");
        break;
    case engine::HintAction::None:
    default:
        break;
    }
}

void DesktopApp::selectDecoderWithSmartRouting(decode::DecoderMode mode)
{
    engine_.decoders().selectMode(mode);
    dismissed_hint_key_.clear();
    if (signal_mode_ == engine::SignalMode::Iq40k) {
        const auto rec = engine::recommendedIqForDecoder(mode);
        if (rec.should_apply) {
            iq_sdr_mode_index_ = static_cast<int>(rec.mode);
            iq_sdr_bw_hz_ = static_cast<int>(rec.bandwidth_hz);
            setSignalMode(engine::SignalMode::Iq40k);
            status_message_ = std::string(tr("Continuous IQ (48 kHz) auto-linked: ", "连续 IQ（48 kHz）自动联动：")) +
                              dsp::iqDemodModeName(rec.mode) + " " +
                              std::to_string(iq_sdr_bw_hz_) + " Hz";
        }
    } else if (radio_.connected && radio_.auth_role != engine::AuthRole::Guest) {
        auto route = engine::applyDecoderPreset(engine_.radio(), mode);
        if (!route.message.empty()) {
            status_message_ = route.message;
        }
    }
}

void DesktopApp::applyQuickPreset(const engine::DecoderQuickPreset& preset)
{
    const bool writable = radio_.connected && radio_.auth_role != engine::AuthRole::Guest;
    engine::SignalMode updated_mode = signal_mode_;
    if (engine::applyDecoderQuickPreset(&engine_.radio(), &engine_.iqDemodulator(),
                                        &engine_.decoders(), &updated_mode, preset, writable)) {
        if (updated_mode != signal_mode_) {
            setSignalMode(updated_mode);
        } else if (signal_mode_ == engine::SignalMode::Iq40k) {
            const auto iq_cfg = engine_.iqDemodulator().config();
            iq_sdr_mode_index_ = static_cast<int>(iq_cfg.mode);
            iq_sdr_bw_hz_ = static_cast<int>(iq_cfg.bandwidth_hz);
        }
        freq_khz_ = static_cast<int>(preset.freq_khz);
        dismissed_hint_key_.clear();
        status_message_ = std::string(tr("Preset applied: ", "已应用频点预设：")) +
                          (ui_chinese_ ? preset.label_zh : preset.label_en);
    }
}

void DesktopApp::drawToolbar()
{
    const ThemePalette pal = makePalette(ui_light_);
    const float bar_h = ImGui::GetFrameHeight() + 14.0f;
    ImGui::BeginChild("toolbar", ImVec2(0, bar_h), ImGuiChildFlags_Border,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    const bool busy_or_connected =
        radio_.conn_phase != engine::ConnectionPhase::Disconnected &&
        radio_.conn_phase != engine::ConnectionPhase::AuthFailed;
    const bool compact = ImGui::GetIO().DisplaySize.x < 1220.0f;

    // Left slot [Control Plane]: USB/Serial | XDR TCP | Audio-Only.
    if (segmentButton(compact ? "USB" : tr("USB", "USB"), conn_mode_ == 0, pal)) {
        if (conn_mode_ != 0) {
            conn_mode_ = 0;
            saveUiPrefs();
        }
    }
    ImGui::SameLine(0, 3);
    if (segmentButton(compact ? "TCP" : "XDR TCP", conn_mode_ == 1, pal)) {
        if (conn_mode_ != 1) {
            conn_mode_ = 1;
            saveUiPrefs();
        }
    }
    ImGui::SameLine(0, 3);
    if (segmentButton(tr("Audio-Only", "纯音频"), conn_mode_ == 2, pal)) {
        if (conn_mode_ != 2) {
            conn_mode_ = 2;
            saveUiPrefs();
        }
    }
    ImGui::SameLine(0, 8);

    const float avail_w = ImGui::GetContentRegionAvail().x;

    if (conn_mode_ == 0) {
        const float port_w = compact ? 130.0f : 185.0f;
        ImGui::SetNextItemWidth(port_w);
        if (ports_.empty() || custom_port_mode_) {
#ifdef _WIN32
            ImGui::InputTextWithHint("##port", "COM3", port_input_, sizeof(port_input_));
#else
            ImGui::InputTextWithHint("##port", "/dev/cu.usbmodem...", port_input_, sizeof(port_input_));
#endif
        } else {
            const char* preview =
                (port_index_ >= 0 && port_index_ < static_cast<int>(ports_.size()))
                    ? ports_[static_cast<size_t>(port_index_)].c_str()
                    : port_input_;
            if (ImGui::BeginCombo("##port", preview)) {
                for (int i = 0; i < static_cast<int>(ports_.size()); ++i) {
                    const bool is_sel = (i == port_index_);
                    if (ImGui::Selectable(ports_[static_cast<size_t>(i)].c_str(), is_sel)) {
                        port_index_ = i;
                        custom_port_mode_ = false;
                        std::snprintf(port_input_, sizeof(port_input_), "%s",
                                      ports_[static_cast<size_t>(i)].c_str());
                    }
                }
                ImGui::Separator();
                if (ImGui::Selectable(tr("Custom path...", "自定义端口路径..."), false)) {
                    custom_port_mode_ = true;
                }
                ImGui::EndCombo();
            }
        }
        ImGui::SameLine(0, 4);
        if (!compact) {
            ImGui::SetNextItemWidth(68.0f);
            ImGui::InputInt("##baud", &baud_, 0, 0);
            ImGui::SameLine(0, 4);
        }
        if (ImGui::Button(tr("Refresh", "刷新"))) {
            custom_port_mode_ = false;
            requestSerialPortsRefresh();
        }
        ImGui::SameLine(0, 4);
        if (!busy_or_connected) {
            if (primaryButton(tr("Connect", "连接"), pal)) {
                const std::string port_copy(port_input_);
                const int baud_copy = baud_;
                status_message_.clear();
                scan_hover_freq_khz_ = -1.0;
                scan_viewport_.reset();
                enqueueConnTask([this, port_copy, baud_copy]() {
                    engine_.radio().setTransport(nullptr);
                    (void)engine_.radio().connect(port_copy, baud_copy);
                });
            }
        } else {
            if (ImGui::Button(tr("Disconnect", "断开"))) {
                scan_hover_freq_khz_ = -1.0;
                scan_viewport_.reset();
                enqueueConnTask([this]() { engine_.radio().disconnect(); });
            }
        }
    } else if (conn_mode_ == 1) {
        const auto& profiles = server_profiles_.profiles();
        const int quick_idx = static_cast<int>(profiles.size());
        selected_server_index_ = std::clamp(selected_server_index_, 0, quick_idx);

        const float sel_w = compact ? 130.0f : 175.0f;
        ImGui::SetNextItemWidth(sel_w);
        std::string preview;
        if (selected_server_index_ < quick_idx) {
            const auto& p = profiles[static_cast<size_t>(selected_server_index_)];
            preview = p.name + " (" + p.host + ":" + std::to_string(p.port) + ")";
        } else {
            preview = tr("Quick host:port...", "快速直连 host:port...");
        }
        if (ImGui::BeginCombo("##server_sel", preview.c_str())) {
            for (int i = 0; i < quick_idx; ++i) {
                const auto& p = profiles[static_cast<size_t>(i)];
                ImGui::PushID(p.id.c_str());
                std::string label = p.name + "  [" + p.host + ":" + std::to_string(p.port) + "]";
                if (p.guest_only) {
                    label += " GUEST";
                }
                if (ImGui::Selectable(label.c_str(), selected_server_index_ == i)) {
                    selected_server_index_ = i;
                }
                ImGui::PopID();
            }
            if (quick_idx > 0) {
                ImGui::Separator();
            }
            if (ImGui::Selectable(tr("Quick connect (host:port)", "快速直连 (host:port)"),
                                  selected_server_index_ == quick_idx)) {
                selected_server_index_ = quick_idx;
            }
            ImGui::EndCombo();
        }
        if (selected_server_index_ == quick_idx) {
            ImGui::SameLine(0, 4);
            ImGui::SetNextItemWidth(compact ? 102.0f : 132.0f);
            if (ImGui::InputTextWithHint("##quick_ep", "192.168.1.50:7373",
                                         quick_tcp_endpoint_, sizeof(quick_tcp_endpoint_),
                                         ImGuiInputTextFlags_EnterReturnsTrue)) {
                connectSelectedServer();
            }
            ImGui::SameLine(0, 4);
            ImGui::SetNextItemWidth(compact ? 66.0f : 86.0f);
            if (ImGui::InputTextWithHint("##quick_pw", tr("Password", "密码"),
                                         quick_tcp_password_, sizeof(quick_tcp_password_),
                                         ImGuiInputTextFlags_Password |
                                             ImGuiInputTextFlags_EnterReturnsTrue)) {
                connectSelectedServer();
            }
            if (!compact) {
                ImGui::SameLine(0, 4);
                ImGui::Checkbox(tr("Guest", "访客"), &quick_tcp_guest_);
            }
        }
        ImGui::SameLine(0, 4);
        if (ImGui::Button(tr("Servers", "服务器"))) {
            server_modal_open_requested_ = true;
        }
        ImGui::SameLine(0, 4);
        if (!busy_or_connected) {
            if (primaryButton(tr("Connect", "连接"), pal)) {
                connectSelectedServer();
            }
        } else if (radio_.conn_phase == engine::ConnectionPhase::Connecting ||
                   radio_.conn_phase == engine::ConnectionPhase::Authenticating ||
                   radio_.conn_phase == engine::ConnectionPhase::Reconnecting) {
            if (ImGui::Button(tr("Cancel", "取消"))) {
                enqueueConnTask([this]() { engine_.radio().cancelReconnect(); });
            }
        } else {
            if (ImGui::Button(tr("Disconnect", "断开"))) {
                enqueueConnTask([this]() { engine_.radio().disconnect(); });
            }
        }
    } else {
        // Audio-Only control plane: zero serial/TCP clutter.
        if (busy_or_connected) {
            if (ImGui::Button(tr("Disconnect Tuner", "断开控制面"))) {
                enqueueConnTask([this]() { engine_.radio().disconnect(); });
            }
            ImGui::SameLine(0, 6);
        }
        ImGui::TextColored(pal.text_secondary, "%s",
                           tr("External / Standalone Radio", "免串口 · 外置电台音频控台"));
    }

    // Control plane health pill.
    ImGui::SameLine(0, 8);
    ImU32 dot_col = pal.u32_axis;
    std::string health_text;
    switch (radio_.conn_phase) {
    case engine::ConnectionPhase::Ready:
        dot_col = radio_.auth_role == engine::AuthRole::Guest ? pal.u32_warn : pal.u32_good;
        if (radio_.transport_kind == engine::TransportKind::XdrTcp) {
            health_text = "TCP";
            if (radio_.rtt_ms >= 0) {
                health_text += " " + std::to_string(radio_.rtt_ms) + "ms";
            }
            const int total_u = radio_.online_auth + radio_.online_guest;
            if (total_u > 0) {
                health_text += " · " + std::to_string(total_u) + tr(" online", " 在线");
            }
            if (radio_.auth_role == engine::AuthRole::Guest) {
                health_text += tr(" · Guest", " · 访客");
            }
        } else {
            if (radio_.protocol_mode == protocol::ProtocolMode::Extended) {
                const std::string chip =
                    radio_.chip_model.empty() ? "TEF6686" : radio_.chip_model;
                health_text = std::string(tr("Ready · ", "已就绪 · ")) + chip + " (Ext)";
            } else if (radio_.protocol_mode == protocol::ProtocolMode::StandardXdr) {
                health_text = tr("Ready · Standard XDR", "已就绪 · 标准 XDR");
            } else {
                health_text = tr("Ready · Negotiating...", "已就绪 · 协商中...");
            }
        }
        break;
    case engine::ConnectionPhase::Connecting:
        dot_col = pal.u32_accent;
        health_text = tr("Connecting...", "连接中...");
        break;
    case engine::ConnectionPhase::Authenticating:
        dot_col = pal.u32_accent;
        health_text = tr("Authenticating...", "SHA-1 认证中...");
        break;
    case engine::ConnectionPhase::Handshaking:
        dot_col = pal.u32_warn;
        health_text = tr("Handshaking...", "握手中...");
        break;
    case engine::ConnectionPhase::Reconnecting:
        dot_col = pal.u32_warn;
        health_text = tr("Reconnecting", "重连中");
        break;
    case engine::ConnectionPhase::AuthFailed:
        dot_col = pal.u32_danger;
        health_text = tr("Auth failed", "认证失败");
        break;
    case engine::ConnectionPhase::Disconnected:
    default:
        dot_col = conn_mode_ == 2 ? pal.u32_accent : pal.u32_axis;
        health_text = conn_mode_ == 2 ? tr("Audio-Only", "纯音频") : tr("Standby", "待机未连");
        break;
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 pill_pos = ImGui::GetCursorScreenPos();
    const float pill_h = ImGui::GetFrameHeight();
    const ImVec2 ts = ImGui::CalcTextSize(health_text.c_str());
    const float pill_w = ts.x + 24.0f;
    dl->AddRectFilled(pill_pos, ImVec2(pill_pos.x + pill_w, pill_pos.y + pill_h),
                      pal.u32_inset, pill_h * 0.5f);
    dl->AddRect(pill_pos, ImVec2(pill_pos.x + pill_w, pill_pos.y + pill_h),
                pal.u32_border, pill_h * 0.5f);
    dl->AddCircleFilled(ImVec2(pill_pos.x + 10.0f, pill_pos.y + pill_h * 0.5f), 3.8f, dot_col);
    dl->AddText(ImVec2(pill_pos.x + 19.0f, pill_pos.y + (pill_h - ts.y) * 0.5f),
                pal.u32_text_primary, health_text.c_str());
    ImGui::Dummy(ImVec2(pill_w, pill_h));
    if (ImGui::IsItemHovered() && !radio_.endpoint_label.empty()) {
        ImGui::SetTooltip("%s\n%s: %s\n%s: %s\nRTT: %d ms  RX age: %d ms\n%s: %s",
                          radio_.endpoint_label.c_str(),
                          tr("Phase", "状态"),
                          engine::connectionPhaseName(radio_.conn_phase),
                          tr("Protocol", "协议模式"),
                          protocol::protocolModeName(radio_.protocol_mode),
                          radio_.rtt_ms, radio_.last_rx_age_ms,
                          tr("Digital input", "数字输入"),
                          protocol::triStateName(radio_.cap_has_i2s));
    }

    // Right slot [Data Plane]: shows "Transport · Signal Mode" and opens Data Plane & Scenes modal.
    ImGui::SameLine(0, 6);
    const auto rctx = buildRoutingContext();
    const bool dsp_memory_iq =
        engine::isDspMemoryIqFormat(radio_.sig_format, radio_.iq_mode, radio_.sig_tap);
    const std::string effective_sig_tap = engine::resolveEffectiveSigTap(
        radio_.raw_mode, radio_.sig_format, radio_.iq_mode, radio_.sig_tap);
    std::string data_slot_text;
    ImU32 data_dot_col = pal.u32_axis;
    if (!rctx.data_running) {
        data_slot_text = tr("No Audio (Control only)", "未接入音频 (仅控台)");
        data_dot_col = !audio_error_.empty() ? pal.u32_danger : pal.u32_axis;
    } else {
        data_slot_text = engine::formatDataPlaneSlotLabel(
            rctx.data_plane, signal_mode_, dsp_memory_iq, ui_chinese_);
        data_dot_col = signal_mode_ == engine::SignalMode::Iq40k
                           ? pal.u32_accent
                           : (signal_mode_ == engine::SignalMode::DiscIf ? pal.u32_warn : pal.u32_good);
    }
    const std::string data_btn_label = data_slot_text + "  v";
    ImVec2 dp_pos = ImGui::GetCursorScreenPos();
    const ImVec2 dp_ts = ImGui::CalcTextSize(data_btn_label.c_str());
    const float dp_w = dp_ts.x + 26.0f;
    ImGui::InvisibleButton("##data_plane_slot", ImVec2(dp_w, pill_h));
    const bool dp_hovered = ImGui::IsItemHovered();
    if (ImGui::IsItemClicked()) {
        data_plane_modal_open_requested_ = true;
    }
    dl->AddRectFilled(dp_pos, ImVec2(dp_pos.x + dp_w, dp_pos.y + pill_h),
                      dp_hovered ? pal.u32_border : pal.u32_inset, pill_h * 0.5f);
    dl->AddRect(dp_pos, ImVec2(dp_pos.x + dp_w, dp_pos.y + pill_h),
                rctx.data_running ? data_dot_col : pal.u32_border, pill_h * 0.5f);
    dl->AddCircleFilled(ImVec2(dp_pos.x + 11.0f, dp_pos.y + pill_h * 0.5f), 3.8f, data_dot_col);
    dl->AddText(ImVec2(dp_pos.x + 20.0f, dp_pos.y + (pill_h - dp_ts.y) * 0.5f),
                pal.u32_text_primary, data_btn_label.c_str());
    (void)effective_sig_tap;
    if (dp_hovered) {
        if (dsp_memory_iq) {
            ImGui::SetTooltip(
                "%s",
                tr("USB IQ (48 kHz)\n48 kHz stereo L=I / R=Q (+/-24 kHz).\nOpen Spectrum Details for diagnostics.",
                   "USB 连续 IQ（48 kHz）\n48 kHz 立体声 L=I / R=Q（±24 kHz）。\n点击「频谱详情」查看诊断信息。"));
        } else {
            ImGui::SetTooltip("%s", tr("Data Plane & Scene Templates\nSelect audio transport and signal mode (Audio / Continuous IQ (48 kHz) / Disc-IF).",
                                       "数据面与场景中心\n选择音频传输通路与信号形态（标准音频 / 连续 IQ（48 kHz）/ Disc-IF）"));
        }
    }

    // Right-aligned utility controls.
    const float right_group_w = compact ? 160.0f : 228.0f;
    const float right_x = ImGui::GetWindowContentRegionMax().x - right_group_w;
    if (right_x > ImGui::GetCursorPosX() + 8.0f) {
        ImGui::SameLine(right_x);
    } else {
        ImGui::SameLine(0, 8);
    }

    if (ImGui::Button(ui_chinese_ ? "EN" : "中文")) {
        ui_chinese_ = !ui_chinese_;
        saveUiPrefs();
    }
    ImGui::SameLine(0, 4);
    if (ImGui::Button(ui_light_ ? tr("Dark", "深色") : tr("Light", "浅色"))) {
        ui_light_ = !ui_light_;
        applyUiStyle();
        saveUiPrefs();
    }
    if (!compact) {
        static const float kScales[] = {0.85f, 1.0f, 1.15f, 1.3f, 1.5f};
        static const char* const kScaleNames[] = {"85%", "100%", "115%", "130%", "150%"};
        int scale_index = 1;
        for (int i = 0; i < 5; ++i) {
            if (std::fabs(kScales[i] - ui_scale_) < std::fabs(kScales[scale_index] - ui_scale_)) {
                scale_index = i;
            }
        }
        ImGui::SameLine(0, 4);
        ImGui::SetNextItemWidth(66.0f);
        if (ImGui::Combo("##uiscale", &scale_index, kScaleNames, 5)) {
            ui_scale_ = kScales[scale_index];
            applyUiStyle();
            saveUiPrefs();
        }
    }
    ImGui::SameLine(0, 4);
    if (ImGui::Button("?")) {
        about_open_requested_ = true;
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s (F1)", tr("About & shortcuts", "关于与快捷键"));
    }

    (void)avail_w;
    ImGui::EndChild();
}

void DesktopApp::drawConnectionBanner()
{
    const ThemePalette pal = makePalette(ui_light_);
    const bool is_auth_fail = radio_.conn_phase == engine::ConnectionPhase::AuthFailed;
    const bool is_guest =
        radio_.session_ready && radio_.auth_role == engine::AuthRole::Guest;
    const bool is_reconnecting = radio_.conn_phase == engine::ConnectionPhase::Reconnecting;
    const bool is_stalled = radio_.stream_stalled;
    const bool has_status = !status_message_.empty();

    if (!is_auth_fail && !is_guest && !is_reconnecting && !is_stalled && !has_status) {
        return;
    }

    ImVec4 bg = pal.accent_soft;
    ImVec4 border = pal.accent;
    if (is_auth_fail) {
        bg = ImVec4(pal.danger.x, pal.danger.y, pal.danger.z, 0.16f);
        border = pal.danger;
    } else if (is_guest || is_reconnecting || is_stalled) {
        bg = ImVec4(pal.warn.x, pal.warn.y, pal.warn.z, 0.16f);
        border = pal.warn;
    }

    ImGui::PushStyleColor(ImGuiCol_ChildBg, bg);
    ImGui::PushStyleColor(ImGuiCol_Border, border);
    ImGui::BeginChild("conn_banner", ImVec2(0, ImGui::GetFrameHeight() + 10.0f),
                      ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar);
    ImGui::AlignTextToFramePadding();

    if (is_auth_fail) {
        ImGui::TextColored(pal.danger, "%s: %s",
                           tr("Authentication failed", "密码认证失败"),
                           tr("Server rejected SHA-1 password (a0). Auto-reconnect halted.",
                              "服务器拒绝认证（a0），已停止自动重试。"));
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Edit Server / Password", "修改服务器密码"))) {
            server_modal_open_requested_ = true;
        }
    } else if (is_reconnecting) {
        ImGui::TextColored(pal.warn, "%s · %.1fs (%s #%d)  %s",
                           tr("Connection lost, reconnecting in", "连接中断，自动重连倒计时"),
                           static_cast<double>(std::max(0, radio_.reconnect_in_ms)) / 1000.0,
                           tr("attempt", "第"), radio_.reconnect_attempt,
                           radio_.last_error.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Retry Now", "立即重连"))) {
            engine_.radio().reconnectNow();
        }
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Stop", "停止"))) {
            enqueueConnTask([this]() { engine_.radio().cancelReconnect(); });
        }
    } else if (is_guest) {
        ImGui::TextColored(pal.warn, "%s",
                           tr("Guest read-only mode (a1) - frequency & receiver controls are locked.",
                              "访客只读模式（a1）— 当前仅可监测频率/信号/RDS，写控制已锁定。"));
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Switch Account", "切换密码认证"))) {
            server_modal_open_requested_ = true;
        }
    } else if (is_stalled) {
        ImGui::TextColored(pal.warn, "%s",
                           tr("TCP data stream stalled - checking peer health...",
                              "TCP 数据流停滞 — 正在检测对端健康度..."));
    } else if (has_status) {
        ImGui::TextUnformatted(status_message_.c_str());
        ImGui::SameLine();
        if (ImGui::SmallButton(tr("Dismiss", "关闭"))) {
            status_message_.clear();
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}

void DesktopApp::drawSMeter(float level_dbf, bool has_level, float peak_dbf, float width)
{
    const ThemePalette pal = makePalette(ui_light_);
    const float h = 34.0f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();

    constexpr int kSegs = 24;
    const float bar_h = 14.0f;
    const float gap = 2.0f;
    const float seg_w = std::max(2.0f, (width - gap * (kSegs - 1)) / static_cast<float>(kSegs));
    const float norm = has_level ? levelToNorm(level_dbf, -10.0f, 80.0f) : 0.0f;
    const float peak_norm = has_level ? levelToNorm(peak_dbf, -10.0f, 80.0f) : -1.0f;
    const int lit = static_cast<int>(std::round(norm * kSegs));
    const int peak_seg = peak_norm > 0.01f ? std::clamp(static_cast<int>(std::round(peak_norm * kSegs)) - 1, 0, kSegs - 1) : -1;

    for (int i = 0; i < kSegs; ++i) {
        const float x0 = p0.x + static_cast<float>(i) * (seg_w + gap);
        const float x1 = x0 + seg_w;
        ImU32 col = pal.u32_muted_seg;
        if (i < lit) {
            if (i >= 20) col = pal.u32_warn;
            else if (i >= 12) col = pal.u32_good;
            else col = pal.u32_accent;
        } else if (i == peak_seg) {
            col = pal.u32_warn;
        }
        dl->AddRectFilled(ImVec2(x0, p0.y), ImVec2(x1, p0.y + bar_h), col, 2.0f);
    }

    // Scale labels converted to the active signal unit (dBf / dBuV 75-ohm / dBm).
    if (font_label_ != nullptr) {
        ImGui::PushFont(font_label_);
    }
    static const int kTicks[] = {0, 20, 40, 60, 80};
    for (int tick : kTicks) {
        const float t = levelToNorm(static_cast<float>(tick), -10.0f, 80.0f);
        const float tx = p0.x + t * width;
        const double shown = protocol::convertSignalFromDbf(static_cast<double>(tick), signal_unit_);
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.0f", shown);
        const ImVec2 ts = ImGui::CalcTextSize(buf);
        const float lx = std::clamp(tx - ts.x * 0.5f, p0.x, p0.x + width - ts.x);
        dl->AddText(ImVec2(lx, p0.y + bar_h + 3.0f), pal.u32_axis, buf);
    }
    if (font_label_ != nullptr) {
        ImGui::PopFont();
    }
}

void DesktopApp::drawMiniBar(const char* label, float value_0_100, float width)
{
    const ThemePalette pal = makePalette(ui_light_);
    const float h = 16.0f;
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();

    const float lbl_w = 34.0f;
    const float val_w = 32.0f;
    const float bar_x0 = p0.x + lbl_w;
    const float bar_x1 = std::max(bar_x0 + 20.0f, p0.x + width - val_w);
    const float bar_y0 = p0.y + 4.0f;
    const float bar_y1 = p0.y + 12.0f;

    if (font_label_ != nullptr) {
        ImGui::PushFont(font_label_);
    }
    dl->AddText(ImVec2(p0.x, p0.y + 1.0f), pal.u32_text_secondary, label);
    dl->AddRectFilled(ImVec2(bar_x0, bar_y0), ImVec2(bar_x1, bar_y1), pal.u32_muted_seg, 3.0f);
    const float norm = std::clamp(value_0_100 / 100.0f, 0.0f, 1.0f);
    if (norm > 0.0f) {
        ImU32 fill = value_0_100 > 40.0f ? pal.u32_danger
                   : (value_0_100 > 15.0f ? pal.u32_warn : pal.u32_good);
        dl->AddRectFilled(ImVec2(bar_x0, bar_y0),
                          ImVec2(bar_x0 + (bar_x1 - bar_x0) * norm, bar_y1), fill, 3.0f);
    }
    char vbuf[16];
    std::snprintf(vbuf, sizeof(vbuf), "%2.0f%%", std::clamp(value_0_100, 0.0f, 100.0f));
    dl->AddText(ImVec2(bar_x1 + 5.0f, p0.y + 1.0f), pal.u32_text_primary, vbuf);
    if (font_label_ != nullptr) {
        ImGui::PopFont();
    }
}

void DesktopApp::drawHeroDeck()
{
    const ThemePalette pal = makePalette(ui_light_);
    const bool read_only = radio_.auth_role == engine::AuthRole::Guest;
    const bool compact = ImGui::GetIO().DisplaySize.x < 1120.0f;
    const float hero_h = compact ? 142.0f : 132.0f;

    ImGui::BeginChild("hero_deck", ImVec2(0, hero_h), ImGuiChildFlags_Border,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

    if (ImGui::BeginTable("hero_cols", 3, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("mode", ImGuiTableColumnFlags_WidthFixed, compact ? 245.0f : 310.0f);
        ImGui::TableSetupColumn("freq", ImGuiTableColumnFlags_WidthStretch, 1.15f);
        ImGui::TableSetupColumn("meter", ImGuiTableColumnFlags_WidthStretch, 1.0f);
        ImGui::TableNextRow();

        // Column 1: Band & Signal Path tactile keys.
        ImGui::TableSetColumnIndex(0);
        ImGui::BeginDisabled(read_only);
        if (font_label_ != nullptr) ImGui::PushFont(font_label_);
        ImGui::TextColored(pal.text_secondary, "%s", tr("BAND & SIGNAL PATH", "波段与信号通路"));
        if (font_label_ != nullptr) ImGui::PopFont();

        static const protocol::Band kBands[] = {
            protocol::Band::FM, protocol::Band::LW, protocol::Band::MW,
            protocol::Band::SW, protocol::Band::OIRT, protocol::Band::AIR,
        };
        static const char* const kBandNames[] = {"FM", "LW", "MW", "SW", "OIRT", "AIR"};
        const bool is_ext_mode =
            radio_.protocol_mode == protocol::ProtocolMode::Extended;
        const bool is_std_xdr =
            radio_.protocol_mode == protocol::ProtocolMode::StandardXdr;
        const float bw_btn = compact ? 37.0f : 47.0f;
        for (int i = 0; i < 6; ++i) {
            if (i > 0) ImGui::SameLine(0, 3);
            const protocol::Band nb = kBands[i];
            const bool band_ext_only =
                (nb == protocol::Band::OIRT || nb == protocol::Band::AIR);
            const bool band_disabled =
                (is_std_xdr && band_ext_only) ||
                (is_ext_mode && nb == protocol::Band::AIR && !radio_.cap_air &&
                 !radio_.cap_bands.empty()) ||
                (is_ext_mode && nb == protocol::Band::OIRT && !radio_.cap_oirt &&
                 !radio_.cap_bands.empty());
            ImGui::BeginDisabled(band_disabled);
            if (segmentButton(kBandNames[i], band_index_ == i, pal, ImVec2(bw_btn, 25.0f))) {
                const protocol::Band prev_band = radio_.band;
                band_index_ = i;
                engine_.radio().setBandSmart(nb);
                const engine::ScanContext ctx =
                    engine::scanContextFor(radio_.demod, nb, radio_.raw_mode);
                if (!radio_.scan_active) {
                    scan_from_khz_ = static_cast<int>(ctx.from_khz);
                    scan_to_khz_ = static_cast<int>(ctx.to_khz);
                    scan_step_khz_ = static_cast<int>(ctx.step_khz);
                    scan_viewport_.setFullRange(static_cast<double>(scan_from_khz_),
                                                static_cast<double>(scan_to_khz_),
                                                static_cast<double>(scan_step_khz_));
                }
                if (nb == protocol::Band::AIR) {
                    ext_step_hz_ = static_cast<int>(engine::airBandStepHz());
                    if (is_ext_mode && engine::isSupportedExtStepHz(engine::airBandStepHz())) {
                        engine_.radio().setExtStep(engine::airBandStepHz());
                    }
                } else {
                    const bool had_air_step =
                        prev_band == protocol::Band::AIR ||
                        radio_.step_hz > 0 ||
                        ext_step_hz_ == static_cast<int>(engine::airBandStepHz());
                    if (is_ext_mode && had_air_step) {
                        // Reset hardware fine step so standard band stepping never locks at 8.33k.
                        engine_.radio().setExtStep(0U);
                    }
                    ext_step_hz_ = static_cast<int>(engine::defaultStepHzForBand(nb));
                }
            }
            ImGui::EndDisabled();
            if (band_disabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s",
                                  tr("Requires Extended @CAP firmware support",
                                     "需要支持 @CAP 扩展协议的固件"));
            }
        }

        ImGui::Spacing();
        const auto& signal_presets = engine::signalPresets();
        const float dw_btn = compact ? 45.0f : 56.0f;
        for (int i = 0; i < static_cast<int>(signal_presets.size()); ++i) {
            if (i > 0 && i % 5 != 0) ImGui::SameLine(0, 4);
            const auto& preset = signal_presets[static_cast<size_t>(i)];
            bool mode_disabled = false;
            if (is_std_xdr) {
                mode_disabled =
                    !(preset.raw_mode == protocol::RawMode::Off &&
                      (preset.demod == protocol::Demod::WFM ||
                       preset.demod == protocol::Demod::AM));
            } else if (is_ext_mode) {
                if (preset.raw_mode == protocol::RawMode::DISC) {
                    mode_disabled = !radio_.cap_disc_supported;
                } else if (preset.raw_mode == protocol::RawMode::IQ) {
                    mode_disabled = !radio_.cap_iq_supported;
                } else if (!radio_.cap_demods.empty()) {
                    if (preset.demod == protocol::Demod::NFM) mode_disabled = !radio_.cap_nfm;
                    else if (preset.demod == protocol::Demod::SAM) mode_disabled = !radio_.cap_sam;
                    else if (preset.demod == protocol::Demod::CW) mode_disabled = !radio_.cap_cw;
                    else if (preset.demod == protocol::Demod::USB ||
                             preset.demod == protocol::Demod::LSB) {
                        mode_disabled = !radio_.cap_ssb;
                    }
                }
            }
            ImGui::BeginDisabled(mode_disabled);
            if (segmentButton(preset.label, demod_index_ == i, pal, ImVec2(dw_btn, 26.0f))) {
                if (preset.raw_mode == protocol::RawMode::DISC) {
                    if (!radio_.session_ready) {
                        status_message_ =
                            tr("Connect a device first to enable DISC mode.",
                               "请先连接设备后再启用 DISC 模式。");
                    } else {
                        auto disc_prof = protocol::DiscProfile::Fm28;
                        bool has_fm28 = false;
                        std::optional<protocol::DiscProfile> first_valid;
                        for (const std::string& tok : radio_.cap_disc_profiles) {
                            protocol::DiscProfile parsed = protocol::DiscProfile::Off;
                            if (protocol::parseDiscProfile(tok, &parsed) &&
                                parsed != protocol::DiscProfile::Off &&
                                parsed != protocol::DiscProfile::Auto) {
                                if (!first_valid.has_value()) first_valid = parsed;
                                if (parsed == protocol::DiscProfile::Fm28) {
                                    has_fm28 = true;
                                    break;
                                }
                            }
                        }
                        if (!has_fm28 && first_valid.has_value()) disc_prof = *first_valid;
                        if (!engine_.radio().enterSigDisc(disc_prof)) {
                            status_message_ =
                                tr("Failed to send @SIG,disc command (requires Extended @CAP firmware).",
                                   "发送 @SIG,disc 失败（需要支持 @CAP 扩展协议的固件）。");
                        }
                    }
                } else if (preset.raw_mode == protocol::RawMode::IQ) {
                    if (!radio_.session_ready) {
                        status_message_ =
                            tr("Connect a device first to enable IQ / IF mode.",
                               "请先连接设备后再启用 IQ / IF 模式。");
                    } else {
                        std::optional<int> bw_opt;
                        if (!radio_.cap_sig_bw_options.empty()) {
                            bw_opt = *std::max_element(radio_.cap_sig_bw_options.begin(),
                                                       radio_.cap_sig_bw_options.end());
                        }
                        const bool sent =
                            (radio_.cap_iq_complex_supported && !radio_.cap_iq_modes_list.empty())
                                ? engine_.radio().enterSigIq(radio_.cap_iq_modes_list.front(),
                                                             bw_opt)
                                : engine_.radio().enterSigIf(bw_opt);
                        if (!sent) {
                            status_message_ =
                                tr("Failed to send @SIG command (IQ/IF requires Extended @CAP firmware).",
                                   "发送 @SIG 指令失败（IQ/IF 需要支持 @CAP 扩展协议的固件）。");
                        } else if (radio_.demod == protocol::Demod::WFM) {
                            status_message_ =
                                tr("Requested IF/IQ mode in WFM; if the receiver ignores it, switch to AM or SW first.",
                                   "已在 WFM 下请求 IF/IQ 模式；若设备未响应，请先切换到 AM 或 SW 波段。");
                        } else {
                            status_message_.clear();
                        }
                    }
                } else {
                    demod_index_ = i;
                    engine_.radio().setDemodSmart(preset.demod);
                    const engine::ScanContext ctx =
                        engine::scanContextFor(preset.demod, radio_.band, radio_.raw_mode);
                    if (!radio_.scan_active) {
                        scan_from_khz_ = static_cast<int>(ctx.from_khz);
                        scan_to_khz_ = static_cast<int>(ctx.to_khz);
                        scan_step_khz_ = static_cast<int>(ctx.step_khz);
                        scan_viewport_.setFullRange(static_cast<double>(scan_from_khz_),
                                                    static_cast<double>(scan_to_khz_),
                                                    static_cast<double>(scan_step_khz_));
                    }
                }
            }
            ImGui::EndDisabled();
            if (mode_disabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s",
                                  is_std_xdr
                                      ? tr("Unavailable in Standard XDR mode",
                                           "标准 XDR 模式下不可用")
                                      : tr("Not advertised in @CAP", "固件 @CAP 未声明此能力"));
            }
        }
        ImGui::EndDisabled();

        // Column 2: Hero 44px Monospace Frequency Readout + Wheel Tune + Controls.
        ImGui::TableSetColumnIndex(1);
        const bool is_khz_band =
            radio_.band == protocol::Band::LW || radio_.band == protocol::Band::MW;
        char freq_main[32];
        const char* unit_str = "MHz";
        if (is_khz_band) {
            std::snprintf(freq_main, sizeof(freq_main), "%d", freq_khz_);
            unit_str = "kHz";
        } else if (radio_.band == protocol::Band::AIR || radio_.band == protocol::Band::SW) {
            std::snprintf(freq_main, sizeof(freq_main), "%.3f",
                          static_cast<double>(freq_khz_) / 1000.0);
        } else {
            std::snprintf(freq_main, sizeof(freq_main), "%.2f",
                          static_cast<double>(freq_khz_) / 1000.0);
        }

        if (freq_editing_) {
            if (font_mono_ != nullptr) ImGui::PushFont(font_mono_);
            ImGui::SetNextItemWidth(220.0f);
            if (freq_focus_pending_) {
                ImGui::SetKeyboardFocusHere();
                freq_focus_pending_ = false;
            }
            const bool enter = ImGui::InputText("##freq_edit", freq_edit_buf_,
                                                sizeof(freq_edit_buf_),
                                                ImGuiInputTextFlags_EnterReturnsTrue |
                                                    ImGuiInputTextFlags_AutoSelectAll);
            ImGui::SameLine();
            if (enter || primaryButton(tr("Tune", "调谐"), pal)) {
                applyFrequencyInputText(freq_edit_buf_);
                freq_editing_ = false;
            }
            ImGui::SameLine();
            if (ImGui::Button(tr("Cancel", "取消")) || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
                freq_editing_ = false;
            }
            if (font_mono_ != nullptr) ImGui::PopFont();
            ImGui::TextColored(pal.text_secondary, "%s",
                               tr("Enter MHz (e.g. 98.5) or kHz (e.g. 87500)",
                                  "直接输入 MHz（如 98.5）或 kHz（如 87500）"));
        } else {
            const ImVec2 fpos = ImGui::GetCursorScreenPos();
            if (font_freq_hero_ != nullptr) ImGui::PushFont(font_freq_hero_);
            const ImVec4 freq_col =
                radio_.session_ready ? pal.text_primary
                                     : ImVec4(pal.text_primary.x, pal.text_primary.y,
                                              pal.text_primary.z, 0.72f);
            ImGui::TextColored(freq_col, "%s", freq_main);
            const ImVec2 hero_sz = ImGui::GetItemRectSize();
            if (font_freq_hero_ != nullptr) ImGui::PopFont();

            ImGui::SameLine(0, 6);
            ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, hero_sz.y - 24.0f));
            ImGui::TextColored(pal.text_secondary, "%s", unit_str);

            // Subtle non-blocking EXT pill badge + sub-band label outside rated broadcast bands.
            const uint32_t cur_hz = radio_.freq_hz > 0
                                        ? radio_.freq_hz
                                        : static_cast<uint32_t>(std::max(0, freq_khz_)) * 1000U;
            const protocol::FreqClassification fcls =
                protocol::classifyFrequencyHz(cur_hz, radio_.band);
            if (fcls.is_ext) {
                ImGui::SameLine(0, 8);
                ImGui::SetCursorPosY(ImGui::GetCursorPosY() + std::max(0.0f, hero_sz.y - 26.0f));
                const std::string ext_badge =
                    std::string("EXT · ") + fcls.sub_band_label;
                ImDrawList* fdl = ImGui::GetWindowDrawList();
                const ImVec2 bpos = ImGui::GetCursorScreenPos();
                const ImVec2 bts = ImGui::CalcTextSize(ext_badge.c_str());
                const float bh = bts.y + 4.0f;
                const float bw = bts.x + 12.0f;
                fdl->AddRectFilled(bpos, ImVec2(bpos.x + bw, bpos.y + bh),
                                   ImGui::ColorConvertFloat4ToU32(
                                       ImVec4(pal.warn.x, pal.warn.y, pal.warn.z, 0.18f)),
                                   bh * 0.5f);
                fdl->AddRect(bpos, ImVec2(bpos.x + bw, bpos.y + bh),
                             ImGui::ColorConvertFloat4ToU32(
                                 ImVec4(pal.warn.x, pal.warn.y, pal.warn.z, 0.55f)),
                             bh * 0.5f);
                fdl->AddText(ImVec2(bpos.x + 6.0f, bpos.y + 2.0f), pal.u32_warn,
                             ext_badge.c_str());
                ImGui::Dummy(ImVec2(bw, bh));
            }

            // Click to edit + mouse wheel to step-tune right over the frequency readout.
            ImGui::SetCursorScreenPos(fpos);
            ImGui::InvisibleButton("##freq_hit", ImVec2(hero_sz.x + 48.0f, hero_sz.y));
            if (ImGui::IsItemHovered()) {
                ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                ImGui::SetTooltip("%s",
                                  tr("Click to enter frequency · Scroll wheel to step tune",
                                     "单击直接输入频率 · 鼠标滚轮按步进调频"));
                if (!read_only && ImGui::GetIO().MouseWheel != 0.0f) {
                    stepTune(ImGui::GetIO().MouseWheel > 0.0f ? 1 : -1);
                }
            }
            if (!read_only && ImGui::IsItemClicked()) {
                std::snprintf(freq_edit_buf_, sizeof(freq_edit_buf_), "%s", freq_main);
                freq_editing_ = true;
                freq_focus_pending_ = true;
            }
        }

        // Tuning transport bar: <<  -  [Step]  +  >>  ★ Save
        ImGui::BeginDisabled(read_only);
        if (ImGui::Button("<<", ImVec2(34, 26))) engine_.radio().seek(1);
        ImGui::SameLine(0, 4);
        if (ImGui::Button("-", ImVec2(30, 26))) stepTune(-1);
        ImGui::SameLine(0, 4);

        static const int kStepHz[] = {1000, 5000, 8330, 9000, 10000, 50000, 100000, 200000};
        static const char* const kStepLabels[] = {
            "1 kHz", "5 kHz", "8.33k", "9 kHz", "10 kHz", "50 kHz", "100 kHz", "200 kHz"};
        int step_idx = 6;
        for (int i = 0; i < IM_ARRAYSIZE(kStepHz); ++i) {
            if (std::abs(kStepHz[i] - ext_step_hz_) < std::abs(kStepHz[step_idx] - ext_step_hz_)) {
                step_idx = i;
            }
        }
        ImGui::SetNextItemWidth(86.0f);
        ImGui::BeginDisabled(is_std_xdr);
        if (ImGui::Combo("##step_sel", &step_idx, kStepLabels, IM_ARRAYSIZE(kStepLabels))) {
            ext_step_hz_ = kStepHz[step_idx];
            if (is_ext_mode) {
                if (engine::isSupportedExtStepHz(static_cast<uint32_t>(ext_step_hz_))) {
                    engine_.radio().setExtStep(static_cast<uint32_t>(ext_step_hz_));
                } else if (radio_.step_hz > 0) {
                    // Reset hardware fine step back to default when picking a standard step.
                    engine_.radio().setExtStep(0U);
                }
            }
        }
        ImGui::EndDisabled();
        if (is_std_xdr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
            ImGui::SetTooltip("%s",
                              tr("Custom @OPT,step requires Extended @CAP firmware",
                                 "自定义步进 @OPT,step 需要支持 @CAP 扩展协议的固件"));
        }
        ImGui::SameLine(0, 4);
        if (ImGui::Button("+", ImVec2(30, 26))) stepTune(1);
        ImGui::SameLine(0, 4);
        if (ImGui::Button(">>", ImVec2(34, 26))) engine_.radio().seek(2);
        ImGui::SameLine(0, 6);
        if (ImGui::Button(tr("★ Save", "★ 收藏"))) {
            engine::FavoriteItem item;
            item.category = radio_.band == protocol::Band::FM ? "broadcast" : "ham";
            item.name = radio_.rds.ps.empty() ? "" : radio_.rds.ps;
            item.freq_khz = static_cast<uint32_t>(std::max(1, freq_khz_));
            item.demod = radio_.demod;
            item.bandwidth = radio_.bandwidth;
            item.narrow_pitch_hz = narrow_pitch_;
            if (favorites_.addItem(item)) {
                saveFavorites();
                status_message_ = tr("Saved to favorites", "已保存到收藏夹");
            }
        }
        ImGui::EndDisabled();

        // Quick tune pills for current band.
        const auto qpresets = engine::quickTunePresets(radio_.band);
        if (!qpresets.empty()) {
            ImGui::BeginDisabled(read_only);
            if (font_label_ != nullptr) ImGui::PushFont(font_label_);
            for (int i = 0; i < static_cast<int>(qpresets.size()) && i < 4; ++i) {
                if (i > 0) ImGui::SameLine(0, 4);
                ImGui::PushID(i);
                if (ImGui::SmallButton(qpresets[static_cast<size_t>(i)].label)) {
                    freq_khz_ = static_cast<int>(qpresets[static_cast<size_t>(i)].freq_khz);
                    last_snapshot_freq_ = freq_khz_;
                    engine_.radio().tuneSmartKhz(qpresets[static_cast<size_t>(i)].freq_khz);
                }
                ImGui::PopID();
            }
            if (font_label_ != nullptr) ImGui::PopFont();
            ImGui::EndDisabled();
        }

        // Column 3: Precision S-Meter + WAM/USN + Stereo/BW + RDS PS/RT.
        ImGui::TableSetColumnIndex(2);
        const float meter_w = std::max(160.0f, ImGui::GetContentRegionAvail().x - 4.0f);
        const bool is_stereo = radio_.stereo == protocol::StereoState::Stereo ||
                               radio_.stereo == protocol::StereoState::StereoForcedMono;
        const char* unit_lbl = protocol::signalUnitDisplayName(signal_unit_);
        if (radio_.has_level) {
            const double sig_val = protocol::convertSignalFromDbf(radio_.level_dbf, signal_unit_);
            ImGui::TextColored(pal.text_primary, "%.1f %s", sig_val, unit_lbl);
        } else {
            ImGui::TextColored(pal.text_secondary, "--.- %s", unit_lbl);
        }
        ImGui::SameLine(0, 6);
        if (ImGui::SmallButton(unit_lbl)) {
            signal_unit_ = static_cast<protocol::SignalUnit>(
                (static_cast<int>(signal_unit_) + 1) % 3);
            saveUiPrefs();
        }
        if (ImGui::IsItemHovered()) {
            ImGui::SetTooltip("%s", tr("Click to switch unit: dBf / dBuV (75 ohm) / dBm",
                                       "点击切换单位：dBf / dBµV (75Ω) / dBm"));
        }
        ImGui::SameLine(0, 8);
        ImGui::TextColored(is_stereo ? pal.good : pal.text_secondary, "%s",
                           is_stereo ? tr("STEREO", "立体声") : tr("MONO", "单声道"));
        const int header_bw_hz =
            radio_.bandwidth_hz > 0
                ? radio_.bandwidth_hz
                : (radio_.bandwidth > 0 ? radio_.bandwidth : radio_.bw_khz * 1000);
        if (header_bw_hz > 0) {
            ImGui::SameLine(0, 10);
            ImGui::TextColored(pal.text_secondary, "BW %s",
                               protocol::formatBandwidthLabel(header_bw_hz).c_str());
        }
        if (radio_.raw_mode != protocol::RawMode::Off) {
            ImGui::SameLine(0, 8);
            const std::string raw_lbl = engine::formatRawSignalLabel(
                radio_.raw_mode, radio_.sig_format, radio_.sig_bw_hz,
                radio_.iq_bw_khz, radio_.iq_mode);
            ImGui::TextColored(pal.warn, "RAW:%s", raw_lbl.c_str());
        }

        drawSMeter(static_cast<float>(radio_.level_dbf), radio_.has_level, smeter_peak_dbf_,
                   meter_w);

        const float half_w = std::max(72.0f, (meter_w - 8.0f) * 0.5f);
        drawMiniBar("WAM", radio_.has_level ? static_cast<float>(radio_.wam) : 0.0f, half_w);
        ImGui::SameLine(0, 8);
        drawMiniBar("USN", radio_.has_level ? static_cast<float>(radio_.usn) : 0.0f, half_w);

        // RDS summary line right in the Hero Deck.
        if (font_mono_ != nullptr) ImGui::PushFont(font_mono_);
        const std::string ps_show = radio_.rds.ps.empty() ? "--------" : radio_.rds.ps;
        ImGui::TextColored(radio_.rds.ps.empty() ? pal.text_muted : pal.accent, "PS %s",
                           ps_show.c_str());
        ImGui::SameLine(0, 10);
        if (radio_.rds.pi >= 0) {
            ImGui::TextColored(pal.text_secondary, "PI %04X", radio_.rds.pi);
        } else {
            ImGui::TextColored(pal.text_muted, "PI ----");
        }
        if (font_mono_ != nullptr) ImGui::PopFont();
        if (!radio_.rds.rt.empty()) {
            ImGui::TextColored(pal.text_secondary, "%s", radio_.rds.rt.c_str());
        }

        ImGui::EndTable();
    }

    ImGui::EndChild();
}

void DesktopApp::applyFavorite(const engine::FavoriteItem& item)
{
    if (radio_.auth_role == engine::AuthRole::Guest) {
        return;
    }
    auto& radio = engine_.radio();
    protocol::Band band = protocol::Band::FM;
    if (item.freq_khz >= 150 && item.freq_khz <= 300) {
        band = protocol::Band::LW;
    } else if (item.freq_khz >= 520 && item.freq_khz <= 1710) {
        band = protocol::Band::MW;
    } else if (item.freq_khz > 1710 && item.freq_khz <= 30000) {
        band = protocol::Band::SW;
    } else if (item.freq_khz >= 65000 && item.freq_khz <= 74000) {
        band = protocol::Band::OIRT;
    } else if (item.freq_khz >= 108000 && item.freq_khz <= 137000 &&
               (item.demod == protocol::Demod::AM || item.demod == protocol::Demod::NFM)) {
        band = protocol::Band::AIR;
    }
    radio.setBandSmart(band);
    radio.setDemodSmart(item.demod);
    if (item.freq_khz > 0) {
        radio.tuneSmartKhz(item.freq_khz);
    }
    if (item.bandwidth > 0) {
        radio.setBandwidthSmart(item.bandwidth);
    }
    freq_khz_ = static_cast<int>(item.freq_khz);
    last_snapshot_freq_ = freq_khz_;
    has_last_snapshot_freq_ = true;
    band_index_ = static_cast<int>(band);
    demod_index_ = engine::signalPresetIndex(protocol::RawMode::Off, item.demod);
    fine_10hz_ = item.fine_10hz;
    narrow_pitch_ = item.narrow_pitch_hz;
}

void DesktopApp::drawFavoritesPanel()
{
    const ThemePalette pal = makePalette(ui_light_);
    const bool read_only = radio_.auth_role == engine::AuthRole::Guest;

    ImGui::TextColored(pal.text_secondary, "%s", tr("FAVORITES", "收藏夹"));
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - 36.0f);
    if (ImGui::SmallButton(fav_add_expanded_ ? "−" : "+")) {
        fav_add_expanded_ = !fav_add_expanded_;
    }

    std::vector<engine::FavoriteCategory> all_categories;
    all_categories.push_back({"broadcast", tr("Broadcast", "广播")});
    all_categories.push_back({"ham", "HAM"});
    for (const auto& category : favorites_.categories()) {
        all_categories.push_back(category);
    }
    fav_category_index_ =
        std::clamp(fav_category_index_, 0, static_cast<int>(all_categories.size()) - 1);
    fav_filter_index_ =
        std::clamp(fav_filter_index_, 0, static_cast<int>(all_categories.size()));

    if (fav_add_expanded_) {
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##fav_name", tr("Station name (optional)", "电台名称（可选）"),
                                 fav_name_, sizeof(fav_name_));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 74.0f);
        ImGui::Combo("##fav_cat", &fav_category_index_, [](void* data, int idx) {
            auto* list = static_cast<std::vector<engine::FavoriteCategory>*>(data);
            return idx >= 0 && idx < static_cast<int>(list->size())
                       ? (*list)[static_cast<size_t>(idx)].name.c_str()
                       : "";
        }, &all_categories, static_cast<int>(all_categories.size()));
        ImGui::SameLine(0, 4);
        if (primaryButton(tr("Add", "添加"), pal, ImVec2(-FLT_MIN, 0))) {
            engine::FavoriteItem item;
            item.category = all_categories[static_cast<size_t>(fav_category_index_)].id;
            item.name = fav_name_;
            item.freq_khz = radio_.freq_khz > 0 ? radio_.freq_khz
                                                : static_cast<uint32_t>(std::max(1, freq_khz_));
            item.demod = radio_.demod;
            item.bandwidth = radio_.bandwidth;
            item.fine_10hz = fine_10hz_;
            item.narrow_pitch_hz = narrow_pitch_;
            if (favorites_.addItem(item)) {
                saveFavorites();
                fav_name_[0] = '\0';
                fav_add_expanded_ = false;
            }
        }
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 74.0f);
        ImGui::InputTextWithHint("##new_cat", tr("New category", "新建分类"),
                                 fav_new_category_, sizeof(fav_new_category_));
        ImGui::SameLine(0, 4);
        if (ImGui::Button(tr("Create", "创建"), ImVec2(-FLT_MIN, 0)) &&
            fav_new_category_[0] != '\0') {
            if (favorites_.addCategory(fav_new_category_)) {
                saveFavorites();
                fav_new_category_[0] = '\0';
            }
        }
        ImGui::Spacing();
    }

    // Filter row — cleanly avoids dangling SameLine() bug.
    const bool can_delete_filter =
        fav_filter_index_ > 0 && fav_filter_index_ <= static_cast<int>(all_categories.size()) &&
        all_categories[static_cast<size_t>(fav_filter_index_ - 1)].id != "broadcast" &&
        all_categories[static_cast<size_t>(fav_filter_index_ - 1)].id != "ham";
    std::pair<std::vector<engine::FavoriteCategory>*, const char*> filter_ctx{
        &all_categories, tr("All Categories", "全部分类")};
    ImGui::SetNextItemWidth(can_delete_filter ? (ImGui::GetContentRegionAvail().x - 62.0f)
                                              : -FLT_MIN);
    ImGui::Combo("##fav_filter", &fav_filter_index_, [](void* data, int idx) {
        auto* pair = static_cast<std::pair<std::vector<engine::FavoriteCategory>*, const char*>*>(data);
        if (idx == 0) return pair->second;
        if (idx > 0 && idx <= static_cast<int>(pair->first->size())) {
            return (*pair->first)[static_cast<size_t>(idx - 1)].name.c_str();
        }
        return "";
    }, &filter_ctx, static_cast<int>(all_categories.size()) + 1);
    if (can_delete_filter) {
        ImGui::SameLine(0, 4);
        const std::string filter_id =
            all_categories[static_cast<size_t>(fav_filter_index_ - 1)].id;
        if (ImGui::Button(tr("Del", "删类"), ImVec2(-FLT_MIN, 0))) {
            if (favorites_.deleteCategory(filter_id)) {
                saveFavorites();
                fav_filter_index_ = 0;
            }
        }
    }

    ImGui::BeginChild("fav_list", ImVec2(0, 140.0f), ImGuiChildFlags_Border);
    const auto& items = favorites_.items();
    const std::string filter_id =
        fav_filter_index_ > 0
            ? all_categories[static_cast<size_t>(fav_filter_index_ - 1)].id
            : std::string();
    int shown = 0;
    std::string remove_id;
    for (const engine::FavoriteItem& item : items) {
        if (!filter_id.empty() && item.category != filter_id) {
            continue;
        }
        ++shown;
        ImGui::PushID(item.id.c_str());
        char label[128];
        if (item.freq_khz >= 1000) {
            std::snprintf(label, sizeof(label), "%.2f MHz  %s",
                          static_cast<double>(item.freq_khz) / 1000.0, item.name.c_str());
        } else {
            std::snprintf(label, sizeof(label), "%u kHz  %s", item.freq_khz, item.name.c_str());
        }
        const float del_w = 24.0f;
        ImGui::BeginDisabled(read_only);
        if (ImGui::Selectable(label, false, 0,
                              ImVec2(ImGui::GetContentRegionAvail().x - del_w - 6.0f, 0))) {
            applyFavorite(item);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::SmallButton("x")) {
            remove_id = item.id;
        }
        ImGui::PopID();
    }
    if (shown == 0) {
        ImGui::TextColored(pal.text_muted, "%s",
                           tr("No favorites yet. Click ★ Save above.",
                              "暂无收藏，点击上方 ★ 收藏 即可保存。"));
    }
    if (!remove_id.empty()) {
        favorites_.removeItem(remove_id);
        saveFavorites();
    }
    ImGui::EndChild();
}

void DesktopApp::drawReceiverControlsPanel()
{
    const ThemePalette pal = makePalette(ui_light_);
    const bool read_only = radio_.auth_role == engine::AuthRole::Guest;
    auto& radio = engine_.radio();

    ImGui::TextColored(pal.text_secondary, "%s", tr("RECEIVER CONTROLS", "接收机控制"));
    ImGui::BeginDisabled(read_only);

    // Bandwidth selector (demod-aware, always reflects authoritative active BW).
    if (radio_.raw_mode == protocol::RawMode::Off) {
        const auto bw_options = protocol::bandwidthOptionsForDemod(radio_.demod);
        if (!bw_options.empty()) {
            const int effective_bw_hz =
                radio_.bandwidth_hz > 0
                    ? radio_.bandwidth_hz
                    : (radio_.bandwidth > 0 ? radio_.bandwidth : radio_.bw_khz * 1000);
            const int matched_idx =
                protocol::findBandwidthOptionIndex(bw_options, effective_bw_hz);
            std::string bw_preview;
            if (matched_idx >= 0) {
                bw_preview = bw_options[static_cast<size_t>(matched_idx)].label;
            } else if (effective_bw_hz > 0) {
                bw_preview = protocol::formatBandwidthLabel(effective_bw_hz);
            } else {
                bw_preview = bw_options.front().label;
            }
            if (font_label_ != nullptr) ImGui::PushFont(font_label_);
            ImGui::TextColored(pal.text_secondary, "%s", tr("Bandwidth", "中频带宽"));
            if (font_label_ != nullptr) ImGui::PopFont();
            ImGui::SetNextItemWidth(-FLT_MIN);
            if (ImGui::BeginCombo("##bw", bw_preview.c_str())) {
                for (int i = 0; i < static_cast<int>(bw_options.size()); ++i) {
                    const bool selected = (i == matched_idx);
                    if (ImGui::Selectable(bw_options[static_cast<size_t>(i)].label, selected)) {
                        radio.setBandwidthSmart(bw_options[static_cast<size_t>(i)].value);
                    }
                    if (selected) {
                        ImGui::SetItemDefaultFocus();
                    }
                }
                ImGui::EndCombo();
            }
            if (effective_bw_hz == 500) {
                const int suggested = engine::narrowPitchForDemod(
                    radio_.demod, cw_tone_hz_, rtty_mark_hz_, rtty_space_hz_, psk_tone_hz_);
                ImGui::TextColored(pal.text_secondary, "Pitch %d Hz", suggested);
            }
        }
    }

    // Properly labeled Volume & Squelch sliders (never clipped!).
    auto drawLabeledSlider = [&](const char* label, const char* id, int* val, int lo, int hi,
                                 const char* fmt) -> bool {
        if (font_label_ != nullptr) ImGui::PushFont(font_label_);
        ImGui::TextColored(pal.text_secondary, "%s", label);
        if (font_label_ != nullptr) ImGui::PopFont();
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::SliderInt(id, val, lo, hi, fmt);
        return ImGui::IsItemDeactivatedAfterEdit();
    };

    if (drawLabeledSlider(tr("Volume", "调谐器音量"), "##vol", &volume_, 0, 100, "%d%%")) {
        radio.setVolume(volume_);
    }
    if (drawLabeledSlider(tr("Squelch", "静噪门限"), "##sql", &squelch_, -1, 120, "%d dBf")) {
        radio.setSquelch(squelch_);
    }

    auto drawLabeledCombo = [&](const char* label, const char* id, int* idx,
                                const char* const* items, int count) -> bool {
        if (font_label_ != nullptr) ImGui::PushFont(font_label_);
        ImGui::TextColored(pal.text_secondary, "%s", label);
        if (font_label_ != nullptr) ImGui::PopFont();
        ImGui::SetNextItemWidth(-FLT_MIN);
        return ImGui::Combo(id, idx, items, count);
    };

    const char* deemphasis_items[] = {"50 us", "75 us", tr("Off", "关闭")};
    if (drawLabeledCombo(tr("De-emphasis", "去加重"), "##deemph", &deemphasis_,
                         deemphasis_items, 3)) {
        radio.setDeemphasis(deemphasis_);
    }
    const char* agc_items[] = {"AGC 0", "AGC 1", "AGC 2", "AGC 3"};
    if (drawLabeledCombo(tr("RF AGC", "射频 AGC"), "##agc", &agc_, agc_items, 4)) {
        radio.setAgc(agc_);
    }
    const char* output_items[] = {tr("Auto / Stereo", "自动立体声"), tr("Mono", "单声道"), "MPX"};
    if (drawLabeledCombo(tr("Audio Output", "音频输出模式"), "##outmode", &output_mode_,
                         output_items, 3)) {
        radio.setOutputMode(output_mode_);
    }
    const char* antenna_items[] = {"ANT 0", "ANT 1", "ANT 2", "ANT 3"};
    if (drawLabeledCombo(tr("Antenna", "天线输入"), "##ant", &antenna_, antenna_items, 4)) {
        radio.setAntenna(antenna_);
    }

    ImGui::Spacing();
    if (font_label_ != nullptr) ImGui::PushFont(font_label_);
    ImGui::TextColored(pal.text_secondary, "%s", tr("DSP Processing", "音频处理"));
    if (font_label_ != nullptr) ImGui::PopFont();
    const float chip_w = std::max(72.0f, (ImGui::GetContentRegionAvail().x - 4.0f) / 2.0f);
    if (segmentButton("EQ", eq_, pal, ImVec2(chip_w, 26))) {
        eq_ = !eq_;
        radio.setEqIms(eq_, ims_);
    }
    ImGui::SameLine(0, 4);
    if (segmentButton("IMS", ims_, pal, ImVec2(chip_w, 26))) {
        ims_ = !ims_;
        radio.setEqIms(eq_, ims_);
    }

    ImGui::EndDisabled();
}

void DesktopApp::drawLevelLine(const std::deque<float>& values, float min_v, float max_v,
                               const char* id, float height, unsigned int color)
{
    const ThemePalette pal = makePalette(ui_light_);
    ImVec2 size(ImGui::GetContentRegionAvail().x, height);
    if (size.x < 10.0f) {
        return;
    }
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::Dummy(size);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p0, ImVec2(p0.x + size.x, p0.y + size.y), pal.u32_inset, 6.0f);
    dl->AddRect(p0, ImVec2(p0.x + size.x, p0.y + size.y), pal.u32_border, 6.0f);
    for (int i = 1; i < 4; ++i) {
        float y = p0.y + size.y * static_cast<float>(i) / 4.0f;
        dl->AddLine(ImVec2(p0.x + 1, y), ImVec2(p0.x + size.x - 1, y), pal.u32_grid);
    }
    if (values.size() < 2) {
        const ImVec2 ts = ImGui::CalcTextSize(id);
        dl->AddText(ImVec2(p0.x + (size.x - ts.x) * 0.5f, p0.y + (size.y - ts.y) * 0.5f),
                    pal.u32_axis, id);
        return;
    }
    const size_t count = values.size();
    for (size_t i = 1; i < count; ++i) {
        float x0 = p0.x + size.x * static_cast<float>(i - 1) / static_cast<float>(count - 1);
        float x1 = p0.x + size.x * static_cast<float>(i) / static_cast<float>(count - 1);
        float y0 = p0.y + size.y * (1.0f - levelToNorm(values[i - 1], min_v, max_v));
        float y1 = p0.y + size.y * (1.0f - levelToNorm(values[i], min_v, max_v));
        dl->AddLine(ImVec2(x0, y0), ImVec2(x1, y1), color, 1.8f);
    }
}

void DesktopApp::drawSpectrumTab()
{
    const ThemePalette pal = makePalette(ui_light_);
    const bool dsp_memory_iq =
        engine::isDspMemoryIqFormat(radio_.sig_format, radio_.iq_mode, radio_.sig_tap);
    auto snap = engine_.audio().snapshot();

    // Compact Audio Capture / Monitor / Recorder toolbar strip.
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

    if (!snap.running) {
        if (primaryButton(tr("Start Audio", "开始采集"), pal)) {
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
    ImGui::SameLine(0, 6);
    if (segmentButton(monitor_enabled_ ? tr("Monitor: ON", "监听: 开")
                                       : tr("Monitor: MUTED", "监听: 静音"),
                      monitor_enabled_, pal)) {
        monitor_enabled_ = !monitor_enabled_;
        engine_.audio().setMonitorEnabled(monitor_enabled_);
        engine_.audio().setMonitorVolume(monitor_volume_);
        audio_prefs_.monitor_enabled = monitor_enabled_;
        persistAudioPrefs();
    }
    ImGui::SameLine(0, 6);
    ImGui::SetNextItemWidth(92.0f);
    if (ImGui::SliderFloat("##mon_vol", &monitor_volume_, 0.0f, 1.5f, "%.2fx")) {
        engine_.audio().setMonitorVolume(monitor_volume_);
        audio_prefs_.monitor_volume = monitor_volume_;
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        persistAudioPrefs();
    }
    ImGui::SameLine(0, 8);
    if (engine_.isRecording()) {
        const std::string t = formatRecTime(engine_.recorder().elapsedSeconds());
        std::string lbl = std::string(tr("● Stop ", "● 停止 ")) +
                          audio::recordingFormatName(engine_.recorder().format()) + " " + t;
        if (dangerButton(lbl.c_str(), pal)) {
            engine_.stopRecording();
        }
    } else {
        static const char* const kRecFormats[] = {"WAV", "MP3 128k", "MP3 192k"};
        rec_format_index_ = std::clamp(rec_format_index_, 0, 2);
        ImGui::SetNextItemWidth(92.0f);
        ImGui::Combo("##rec_fmt", &rec_format_index_, kRecFormats, 3);
        ImGui::SameLine(0, 4);
        if (ImGui::Button(tr("● Record", "● 录制"))) {
            audio_error_.clear();
            const auto fmt = static_cast<audio::RecordingFormat>(rec_format_index_);
            const std::string out_path =
                fmt == audio::RecordingFormat::Wav ? "tefdeck-recording.wav"
                                                   : "tefdeck-recording.mp3";
            std::snprintf(record_path_, sizeof(record_path_), "%s", out_path.c_str());
            engine_.recorder().configureGate(rec_gate_enabled_,
                                             static_cast<double>(rec_gate_threshold_db_),
                                             static_cast<double>(rec_gate_hold_sec_) * 1000.0);
            if (!engine_.startRecording(record_path_, fmt)) {
                audio_error_ = engine_.recorder().lastError();
            }
        }
    }
    ImGui::SameLine(0, 8);
    if (ImGui::Button(tr("Refresh", "刷新设备"))) {
        requestAudioDevicesRefresh();
    }
    ImGui::SameLine(0, 10);
    ImGui::TextColored(snap.running ? pal.good : pal.text_secondary, "%.1f dBFS",
                       static_cast<double>(engine_.audioLevelDbfs()));

    // Device & recording gate second row (compact, never truncated).
    const float dev_w = std::max(120.0f, (ImGui::GetContentRegionAvail().x - 210.0f) * 0.5f);
    if (!inputs_.empty()) {
        ImGui::SetNextItemWidth(dev_w);
        if (ImGui::Combo("##in_dev", &input_index_, [](void* data, int idx) {
                auto* list = static_cast<std::vector<audio::AudioDeviceInfo>*>(data);
                return idx >= 0 && idx < static_cast<int>(list->size())
                           ? (*list)[static_cast<size_t>(idx)].name.c_str()
                           : "";
            }, &inputs_, static_cast<int>(inputs_.size()))) {
            audio_prefs_.input_id = inputs_[static_cast<size_t>(input_index_)].id;
            persistAudioPrefs();
            applyDeviceSelection();
        }
        ImGui::SameLine(0, 6);
    }
    if (!outputs_.empty()) {
        ImGui::SetNextItemWidth(dev_w);
        if (ImGui::Combo("##out_dev", &output_index_, [](void* data, int idx) {
                auto* list = static_cast<std::vector<audio::AudioDeviceInfo>*>(data);
                return idx >= 0 && idx < static_cast<int>(list->size())
                           ? (*list)[static_cast<size_t>(idx)].name.c_str()
                           : "";
            }, &outputs_, static_cast<int>(outputs_.size()))) {
            audio_prefs_.output_id = outputs_[static_cast<size_t>(output_index_)].id;
            persistAudioPrefs();
            applyDeviceSelection();
        }
        ImGui::SameLine(0, 6);
    }
    bool gate_changed = ImGui::Checkbox(tr("Gate", "静音门限"), &rec_gate_enabled_);
    if (rec_gate_enabled_) {
        ImGui::SameLine(0, 4);
        ImGui::SetNextItemWidth(58.0f);
        if (ImGui::InputInt("##gate_db", &rec_gate_threshold_db_, 0, 0)) {
            rec_gate_threshold_db_ = std::clamp(rec_gate_threshold_db_, -80, 0);
            gate_changed = true;
        }
        ImGui::SameLine(0, 2);
        ImGui::TextColored(pal.text_secondary, "dBFS");
    }
    if (gate_changed) {
        engine_.recorder().configureGate(rec_gate_enabled_,
                                         static_cast<double>(rec_gate_threshold_db_),
                                         static_cast<double>(rec_gate_hold_sec_) * 1000.0);
    }

    if (!audio_error_.empty()) {
        ImGui::TextColored(pal.danger, "%s: %s", tr("Audio error", "音频错误"),
                           audio_error_.c_str());
    }

    // Companion XDR TCP Network Audio bar (HTTP Pull / RTP Push).
    {
        const auto na_stat = engine_.netAudio().status();
        static const char* const kNetAudioLabels[] = {"Local Audio", "HTTP Pull", "RTP Push",
                                                      "WebSocket Pull"};
        ImGui::SetNextItemWidth(104.0f);
        const bool mode_changed = ImGui::Combo("##net_audio_mode", &net_audio_mode_idx_, kNetAudioLabels, 4);
        if (net_audio_mode_idx_ == 1 || net_audio_mode_idx_ == 3) {
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(220.0f);
            ImGui::InputTextWithHint("##net_audio_url",
                                     net_audio_mode_idx_ == 3 ? "ws://host/ws/audio"
                                                              : "http://host/audio",
                                     net_audio_url_buf_, sizeof(net_audio_url_buf_));
        } else if (net_audio_mode_idx_ == 2) {
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(76.0f);
            ImGui::InputInt("##net_rtp_port", &net_audio_rtp_port_, 0, 0);
            net_audio_rtp_port_ = std::clamp(net_audio_rtp_port_, 1, 65535);
        }
        if (net_audio_mode_idx_ > 0) {
            ImGui::SameLine(0, 6);
            if (!na_stat.running) {
                if (primaryButton(tr("Start Net Audio", "启动网络音频"), pal)) {
                    audio::NetAudioConfig cfg;
                    cfg.mode = static_cast<audio::NetAudioMode>(net_audio_mode_idx_);
                    cfg.http_url = net_audio_url_buf_;
                    // 连续 IQ（48 kHz）软解需无损 PCM：WS 源自动补 ?fmt=pcm，避免 ADPCM 有损压缩。
                    if (cfg.mode == audio::NetAudioMode::WsPull &&
                        signal_mode_ == engine::SignalMode::Iq40k &&
                        cfg.http_url.find("fmt=pcm") == std::string::npos &&
                        !cfg.http_url.empty()) {
                        cfg.http_url += (cfg.http_url.find('?') == std::string::npos) ? "?fmt=pcm"
                                                                                     : "&fmt=pcm";
                    }
                    cfg.password = active_tcp_password_;
                    cfg.rtp_port = static_cast<uint16_t>(net_audio_rtp_port_);
                    const std::string out_id =
                        outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
                    audio_error_.clear();
                    engine_.requestStopNetAudio();
                    enqueueConnTask([this, cfg, out_id]() {
                        (void)engine_.startNetAudio(cfg, out_id);
                    });
                }
            } else {
                if (ImGui::Button(tr("Stop Net Audio", "停止网络音频"))) {
                    engine_.requestStopNetAudio();
                    enqueueConnTask([this]() {
                        engine_.stopNetAudio();
                    });
                }
            }
        } else if (mode_changed && na_stat.running) {
            engine_.requestStopNetAudio();
            enqueueConnTask([this]() {
                engine_.stopNetAudio();
            });
        }
        if (na_stat.running || !na_stat.last_error.empty()) {
            ImGui::SameLine(0, 8);
            if (!na_stat.last_error.empty()) {
                ImGui::TextColored(pal.danger, "NetAudio: %s", na_stat.last_error.c_str());
            } else {
                ImGui::TextColored(na_stat.connected ? pal.good : pal.warn,
                                   "%s %s | pkts:%llu lost:%llu buf:%zu",
                                   audio::netAudioModeName(na_stat.mode),
                                   na_stat.connected ? "RX" : "WAIT",
                                   static_cast<unsigned long long>(na_stat.packets_received),
                                   static_cast<unsigned long long>(na_stat.packets_lost),
                                   na_stat.buffered_frames);
            }
        }
    }

    ImGui::Separator();

    // 顶层频谱来源：共享 core 单一真源自动路由（默认 Auto）+ 手动锁定 + 不可用诚实回退。
    auto syncIqConfig = [&]() {
        dsp::IqDemodConfig cfg;
        cfg.enabled = (signal_mode_ == engine::SignalMode::Iq40k);
        cfg.mode = static_cast<dsp::IqDemodMode>(std::clamp(iq_sdr_mode_index_, 0, 4));
        cfg.offset_hz = static_cast<double>(std::clamp(iq_sdr_offset_hz_, -20000.0f, 20000.0f));
        cfg.bandwidth_hz = static_cast<double>(std::clamp(iq_sdr_bw_hz_, 200, 12000));
        cfg.swap_iq = iq_sdr_swap_;
        cfg.dc_remove = iq_sdr_dc_remove_;
        engine_.iqDemodulator().configure(cfg);
    };

    spectrum_tab_visible_frame_ = true;
    spectrum_stop_sent_hidden_ = false;
    applySpectrumRouting();
    const engine::SpectrumRoutingDecision route = current_spectrum_route_;
    auto chooseSpectrumSource = [&](engine::SpectrumSource src) {
        spectrum_source_ = src;
        spectrum_disc_override_ = false;
        has_last_routed_spectrum_source_ = false;
        last_routed_spectrum_source_ = engine::SpectrumSource::Auto;
        applySpectrumRouting();
    };

    ImGui::TextColored(pal.text_secondary, "%s", tr("Spectrum source:", "频谱来源："));
    ImGui::SameLine(0, 6);
    if (segmentButton(tr("Auto", "自动"),
                      spectrum_source_ == engine::SpectrumSource::Auto, pal)) {
        chooseSpectrumSource(engine::SpectrumSource::Auto);
    }
    ImGui::SameLine(0, 4);
    if (segmentButton(tr("Direct IF (40 kHz)", "机内直采（40 kHz）"),
                      spectrum_source_ == engine::SpectrumSource::DirectIf40k, pal)) {
        chooseSpectrumSource(engine::SpectrumSource::DirectIf40k);
    }
    ImGui::SameLine(0, 4);
    if (segmentButton(tr("USB IQ (48 kHz)", "USB 连续 IQ（48 kHz）"),
                      spectrum_source_ == engine::SpectrumSource::UsbIq48k, pal)) {
        chooseSpectrumSource(engine::SpectrumSource::UsbIq48k);
    }
    ImGui::SameLine(0, 4);
    if (segmentButton(tr("Audio FFT (AF)", "音频频谱 (AF)"),
                      spectrum_source_ == engine::SpectrumSource::AudioFft, pal)) {
        chooseSpectrumSource(engine::SpectrumSource::AudioFft);
    }
    ImGui::SameLine(0, 10);
    if (segmentButton("Disc / IF",
                      spectrum_disc_override_ &&
                          signal_mode_ == engine::SignalMode::DiscIf, pal)) {
        spectrum_disc_override_ = true;
        setSignalMode(engine::SignalMode::DiscIf);
    }

    // 诚实角标：自动/手动 + 实际生效来源。
    {
        const char* badge = "Auto · Audio Spectrum (0–16 kHz)";
        const char* badge_zh = "自动 · 音频频谱 (0–16 kHz)";
        if (spectrum_source_ == engine::SpectrumSource::Auto) {
            if ((route.effective_source == engine::SpectrumSource::DirectIf40k)) {
                badge = "Auto · Direct IF (±20 kHz)";
                badge_zh = "自动 · 机内直采 (±20 kHz)";
            } else if ((route.effective_source == engine::SpectrumSource::UsbIq48k)) {
                badge = "Auto · USB IQ (48 kHz)";
                badge_zh = "自动 · USB 连续 IQ (48 kHz)";
            }
        } else if ((route.effective_source == engine::SpectrumSource::DirectIf40k)) {
            badge = "Manual · Direct IF (±20 kHz)";
            badge_zh = "手动 · 机内直采 (±20 kHz)";
        } else if ((route.effective_source == engine::SpectrumSource::UsbIq48k)) {
            badge = "Manual · USB IQ (48 kHz)";
            badge_zh = "手动 · USB 连续 IQ (48 kHz)";
        } else {
            badge = "Manual · Audio Spectrum";
            badge_zh = "手动 · 音频频谱";
        }
        ImGui::TextColored(route.is_auto ? pal.accent : pal.warn, "%s", tr(badge, badge_zh));
        if (route.fallback_reason != engine::SpectrumFallbackReason::None) {
            ImGui::SameLine(0, 8);
            const char* fb = "";
            const char* fb_zh = "";
            switch (route.fallback_reason) {
            case engine::SpectrumFallbackReason::DirectIfUnsupported:
                fb = "Direct IF unsupported by this host; using an available source";
                fb_zh = "当前主机不支持机内直采，已回退到可用来源";
                break;
            case engine::SpectrumFallbackReason::UsbIqUnsupported:
                fb = "USB IQ unsupported by this host; using an available source";
                fb_zh = "当前主机不支持 USB 连续 IQ，已回退到可用来源";
                break;
            case engine::SpectrumFallbackReason::AudioFftUnsupported:
                fb = "Audio FFT unsupported on this platform; using an available source";
                fb_zh = "当前平台不支持音频频谱，已回退到可用来源";
                break;
            case engine::SpectrumFallbackReason::AudioIqUnsupported:
                fb = "Audio IQ unsupported on this platform; using an available source";
                fb_zh = "当前平台不支持音频口 IQ，已回退到可用来源";
                break;
            default:
                break;
            }
            if (fb[0] != '\0') {
                ImGui::TextColored(pal.warn, "%s", tr(fb, fb_zh));
            }
        }
        if ((route.effective_source == engine::SpectrumSource::UsbIq48k)) {
            ImGui::TextColored(
                pal.warn, "%s",
                tr("USB audio path is now carrying IQ data; demodulated audio cannot be monitored directly",
                   "已接管 USB 音频通路输出 IQ 数据流，暂不可直接监听解调声音"));
        }
        if ((route.effective_source == engine::SpectrumSource::AudioFft) && route.needs_audio_playback) {
            ImGui::TextColored(
                pal.warn, "%s",
                tr("Play audio to view the audio spectrum (or start audio capture above)",
                   "播放音频以查看音频频谱（可在上方开始采集 / 播放网络音频）"));
        }
    }

    const engine::IqSourceKind active_iq_source =
        engine::resolveActiveIqSource(signal_mode_, dsp_ring_iq_view_);
    const bool iq_active = (active_iq_source != engine::IqSourceKind::None);

    if (!iq_active && signal_mode_ == engine::SignalMode::DiscIf) {
        const std::string raw_lbl = engine::formatRawSignalLabel(
            radio_.raw_mode, radio_.sig_format, radio_.sig_bw_hz,
            radio_.iq_bw_khz, radio_.iq_mode);
        if (ui_chinese_) {
            ImGui::TextColored(pal.warn,
                               "无语音滤波宽带直通（%s 观察 + 原始 WAV 录制，可供外部 Dream 解 DRM）",
                               raw_lbl.c_str());
        } else {
            ImGui::TextColored(pal.warn,
                               "Unfiltered %s passthrough (wideband spectrum & raw WAV for Dream DRM)",
                               raw_lbl.c_str());
        }
    }

    if (iq_active) {
        if (active_iq_source == engine::IqSourceKind::UsbUacMem) {
            bool iq_changed = false;
            static const char* const kIqModes[] = {"USB", "LSB", "CW", "AM", "SAM"};
            ImGui::SetNextItemWidth(72.0f);
            if (ImGui::Combo("##iq_sdr_mode", &iq_sdr_mode_index_, kIqModes, 5)) {
                if (iq_sdr_mode_index_ == 2) iq_sdr_bw_hz_ = 500;
                else if (iq_sdr_mode_index_ >= 3) iq_sdr_bw_hz_ = 6000;
                else iq_sdr_bw_hz_ = 2800;
                iq_changed = true;
            }
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(115.0f);
            if (ImGui::SliderInt("##iq_sdr_bw", &iq_sdr_bw_hz_, 200, 12000, "BW %d Hz")) {
                iq_changed = true;
            }
            ImGui::SameLine(0, 6);
            if (ImGui::Checkbox(tr("Swap I/Q", "交换 I/Q"), &iq_sdr_swap_)) {
                iq_changed = true;
            }
            ImGui::SameLine(0, 6);
            if (ImGui::Checkbox("DC", &iq_sdr_dc_remove_)) {
                iq_changed = true;
            }
            if (ImGui::IsItemHovered()) {
                ImGui::SetTooltip(
                    "%s",
                    tr("Remove 0 Hz DC component (default OFF so near-DC carriers stay visible).",
                       "移除 0 Hz 直流分量（默认关闭，避免把近直流载波误当 DC 尖峰移除）。"));
            }
            ImGui::SameLine(0, 8);
            ImGui::TextColored(pal.accent, "%+.0f Hz", static_cast<double>(iq_sdr_offset_hz_));
            if (std::fabs(iq_sdr_offset_hz_) > 1.0f) {
                ImGui::SameLine(0, 6);
                if (ImGui::SmallButton("0 Hz")) {
                    iq_sdr_offset_hz_ = 0.0f;
                    iq_changed = true;
                }
            }
            if (iq_changed) {
                syncIqConfig();
            }
            // 主界面仅保留产品化状态；tap/draft/设备与路由指令收进「频谱详情」
            ImGui::SameLine(0, 10);
            ImGui::TextColored(pal.good, "%s", tr("USB IQ · 48 kHz", "USB 连续 IQ · 48 kHz"));
        } else {
            // 机内直采（40 kHz）：频谱随视图自动运行，主界面不放实时/抓拍/暂停按钮。
            const dsp::DspRingIqStatus iq_status = engine_.radio().dspRingIqStatus();
            const bool iq_writable =
                radio_.connected && radio_.session_ready &&
                radio_.auth_role != engine::AuthRole::Guest;
            if (!iq_writable) {
                ImGui::TextColored(pal.warn, "%s", tr("Not connected / read-only", "未连接或只读"));
            } else if (!iq_status.last_error_code.empty()) {
                ImGui::TextColored(pal.danger, "%s",
                                   tr("Read failed (see Spectrum Details)",
                                      "读取失败（详见频谱详情）"));
            } else {
                ImGui::TextColored(pal.good, "%s", tr("Running · 40 kHz", "运行中 · 40 kHz"));
            }
        }
    }
    ImGui::Separator();

    // Spectrum, Oscilloscope & Waterfall Controls.
    const dsp::DspRingIqSpectrumSnapshot dsp_iq_snapshot =
        dsp_ring_iq_view_ ? engine_.dspRingIqSpectrum().snapshot()
                          : dsp::DspRingIqSpectrumSnapshot {};
    const dsp::SpectrumSnapshot spec =
        dsp_ring_iq_view_ ? dsp_iq_snapshot.spectrum : engine_.spectrum().snapshot();
    const bool complex_iq_view =
        (iq_sdr_enabled_ && spec.iq_mode) || (dsp_ring_iq_view_ && spec.iq_mode);
    static const int kRangeValues[] = {2000, 4000, 6000, 12000, 24000};
    static const char* const kRangeNames[] = {"0-2 kHz", "0-4 kHz", "0-6 kHz", "0-12 kHz",
                                              "0-24 kHz"};
    wf_range_index_ = std::clamp(wf_range_index_, 0, 4);

    if (segmentButton(tr("Spectrum", "频谱"), !scope_view_enabled_, pal)) {
        scope_view_enabled_ = false;
    }
    ImGui::SameLine(0, 3);
    if (segmentButton(tr("Scope", "示波器"), scope_view_enabled_, pal)) {
        scope_view_enabled_ = true;
    }
    ImGui::SameLine(0, 8);
    if (ImGui::Button(tr("Spectrum Details", "频谱详情"))) {
        spectrum_details_open_requested_ = true;
    }
    ImGui::SameLine(0, 8);
    if (!iq_sdr_enabled_ && !dsp_ring_iq_view_) {
        ImGui::SetNextItemWidth(92.0f);
        ImGui::Combo("##wf_range", &wf_range_index_, kRangeNames, 5);
        ImGui::SameLine(0, 6);
    }
    if (segmentButton(tr("Auto Scale", "自适应色阶"), wf_auto_scale_, pal)) {
        wf_auto_scale_ = !wf_auto_scale_;
        saveUiPrefs();
    }
    ImGui::SameLine(0, 6);
    if (!wf_auto_scale_) {
        ImGui::SetNextItemWidth(104.0f);
        ImGui::SliderInt("##wf_gain", &wf_gain_db_, -20, 40, "Gain %+d dB");
        ImGui::SameLine(0, 6);
    }
    ImGui::Checkbox("FT8", &wf_mark_ft8_);
    ImGui::SameLine(0, 6);
    ImGui::Checkbox("WSPR", &wf_mark_wspr_);
    if (!iq_sdr_enabled_ && !dsp_ring_iq_view_ && wf_marker_hz_ > 0) {
        ImGui::SameLine(0, 6);
        if (ImGui::SmallButton(tr("Clear marker", "清除标尺"))) {
            wf_marker_hz_ = 0;
        }
    }
    ImGui::SameLine(0, 8);
    if (font_label_ != nullptr) ImGui::PushFont(font_label_);
    if (wf_auto_scale_) {
        ImGui::TextColored(pal.text_secondary, "Auto %.0f..%.0f dB | Peak %.1f dB @ %+.0f Hz",
                           spec.auto_min_db, spec.auto_max_db, spec.peak_db, spec.peak_freq_hz);
    } else {
        ImGui::TextColored(pal.text_secondary, "Peak %.1f dB @ %+.0f Hz", spec.peak_db,
                           spec.peak_freq_hz);
    }
    if (font_label_ != nullptr) ImGui::PopFont();

    // Responsive heights so Top Plot (Spectrum or Scope) + Waterfall fill the pane cleanly.
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float spec_h = std::clamp(avail.y * 0.42f, 130.0f, 240.0f);
    const float wf_h = std::max(140.0f, avail.y - spec_h - 10.0f);
    if (avail.x < 40.0f) {
        return;
    }

    const float max_freq = static_cast<float>(kRangeValues[wf_range_index_]);
    const bool dsp_norm_view = spec.dsp_ring_iq && spec.profile_points == 501 &&
                               spec.profile.size() == 501 &&
                               spec.waterfall_rows > 0 &&
                               spec.waterfall_norm.size() >=
                                   static_cast<size_t>(spec.waterfall_rows) * 501U;
    int visible_cols = spec.waterfall_cols;
    float min_view_freq = 0.0f;
    float max_view_freq = max_freq;
    if (complex_iq_view) {
        if (spec.dsp_ring_iq && spec.profile_points == 501) {
            min_view_freq = spec.profile_min_freq_hz;
            max_view_freq = spec.profile_max_freq_hz;
        } else {
            min_view_freq = spec.min_freq_hz;
            max_view_freq = spec.max_freq_hz;
        }
        visible_cols = dsp_norm_view ? spec.profile_points : spec.waterfall_cols;
    } else if (spec.frequencies_hz.size() == static_cast<size_t>(spec.waterfall_cols) &&
               spec.waterfall_cols > 0) {
        visible_cols = 0;
        for (float f : spec.frequencies_hz) {
            if (f <= max_freq) ++visible_cols;
        }
        visible_cols = std::max(2, std::min(visible_cols, spec.waterfall_cols));
        max_view_freq =
            visible_cols > 1 && spec.frequencies_hz.size() >= static_cast<size_t>(visible_cols)
                ? spec.frequencies_hz[static_cast<size_t>(visible_cols - 1)]
                : max_freq;
    }
    const float freq_span = std::max(1.0f, max_view_freq - min_view_freq);
    auto freqToNormX = [&](float hz) {
        return std::clamp((hz - min_view_freq) / freq_span, 0.0f, 1.0f);
    };

    const float eff_wf_lo =
        wf_auto_scale_ ? spec.auto_min_db : (-100.0f - static_cast<float>(wf_gain_db_));
    const float eff_wf_hi =
        wf_auto_scale_ ? std::max(eff_wf_lo + 12.0f, spec.auto_max_db)
                       : (-static_cast<float>(wf_gain_db_));

    // Top Plot: Real-Time Audio Oscilloscope OR FFT Spectrum.
    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImVec2 spec_size(avail.x, spec_h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    bool spec_hovered = false;
    bool spec_active = false;

    if (scope_view_enabled_) {
        const dsp::OscilloscopeSnapshot scope =
            engine_.spectrum().oscilloscopeSnapshot(scope_window_ms_, scope_gain_, 512);
        // Compact oscilloscope timebase & amplitude controls overlaid cleanly above canvas.
        const float bar_h = 24.0f;
        const float canvas_h = std::max(96.0f, spec_h - bar_h - 4.0f);
        static const float kScopeMsPresets[] = {5.0f, 10.0f, 20.0f, 40.0f};
        static const char* const kScopeMsLabels[] = {"5ms", "10ms", "20ms", "40ms"};
        for (int i = 0; i < 4; ++i) {
            if (i > 0) ImGui::SameLine(0, 3);
            const bool sel = std::fabs(scope_window_ms_ - kScopeMsPresets[i]) < 0.5f;
            if (segmentButton(kScopeMsLabels[i], sel, pal)) {
                scope_window_ms_ = kScopeMsPresets[i];
            }
        }
        ImGui::SameLine(0, 8);
        ImGui::SetNextItemWidth(92.0f);
        ImGui::SliderFloat("##scope_ms", &scope_window_ms_, 2.0f, 100.0f, "%.0f ms");
        ImGui::SameLine(0, 8);
        if (ImGui::SmallButton("Gain-")) {
            scope_gain_ = std::max(0.5f, scope_gain_ * 0.5f);
        }
        ImGui::SameLine(0, 3);
        ImGui::SetNextItemWidth(80.0f);
        ImGui::SliderFloat("##scope_gain", &scope_gain_, 0.5f, 16.0f, "%.1fx");
        ImGui::SameLine(0, 3);
        if (ImGui::SmallButton("Gain+")) {
            scope_gain_ = std::min(16.0f, scope_gain_ * 2.0f);
        }
        ImGui::SameLine(0, 10);
        if (font_label_ != nullptr) ImGui::PushFont(font_label_);
        ImGui::TextColored(scope.triggered ? pal.good : pal.warn, "%s",
                           scope.triggered ? "TRIG ^0" : "FREE");
        ImGui::SameLine(0, 8);
        ImGui::TextColored(pal.text_secondary, "Peak %.2f  RMS %.2f  (Wheel: ms, Shift+Wheel: gain)",
                           scope.peak_amplitude, scope.rms_amplitude);
        if (font_label_ != nullptr) ImGui::PopFont();

        ImVec2 s0 = ImGui::GetCursorScreenPos();
        ImVec2 s_size(avail.x, canvas_h);
        ImGui::InvisibleButton("scope_interact", s_size);
        if (ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.0f) {
            const float wheel = ImGui::GetIO().MouseWheel;
            if (ImGui::GetIO().KeyShift) {
                scope_gain_ = std::clamp(scope_gain_ * (wheel > 0.0f ? 1.25f : 0.8f), 0.5f, 16.0f);
            } else {
                scope_window_ms_ =
                    std::clamp(scope_window_ms_ * (wheel > 0.0f ? 0.8f : 1.25f), 2.0f, 100.0f);
            }
        }
        dl = ImGui::GetWindowDrawList();
        const ImVec2 s1(s0.x + s_size.x, s0.y + s_size.y);
        dl->AddRectFilled(s0, s1, pal.u32_inset, 6.0f);
        dl->AddRect(s0, s1, pal.u32_border, 6.0f);

        const float pad_y = 14.0f;
        const float mid_y = s0.y + s_size.y * 0.5f;
        const float half_h = std::max(8.0f, s_size.y * 0.5f - pad_y);
        for (int i = 1; i <= 3; ++i) {
            const float gx = s0.x + s_size.x * static_cast<float>(i) / 4.0f;
            dl->AddLine(ImVec2(gx, s0.y + 1), ImVec2(gx, s1.y - 1), pal.u32_grid);
        }
        // Horizontal +/-0.5 and 0-level reference lines.
        dl->AddLine(ImVec2(s0.x + 1, mid_y - half_h * 0.5f),
                    ImVec2(s1.x - 1, mid_y - half_h * 0.5f), pal.u32_grid);
        dl->AddLine(ImVec2(s0.x + 1, mid_y + half_h * 0.5f),
                    ImVec2(s1.x - 1, mid_y + half_h * 0.5f), pal.u32_grid);
        dl->AddLine(ImVec2(s0.x + 1, mid_y), ImVec2(s1.x - 1, mid_y), pal.u32_border, 1.2f);

        if (scope.samples.size() >= 2) {
            const size_t n = scope.samples.size();
            ImVec2 prev(s0.x + 2.0f, mid_y - std::clamp(scope.samples[0], -1.0f, 1.0f) * half_h);
            for (size_t i = 1; i < n; ++i) {
                const float x = s0.x + 2.0f +
                                (s_size.x - 4.0f) * static_cast<float>(i) /
                                    static_cast<float>(n - 1);
                const float y = mid_y - std::clamp(scope.samples[i], -1.0f, 1.0f) * half_h;
                const ImVec2 cur(x, y);
                dl->AddLine(prev, cur, pal.u32_good, 1.8f);
                prev = cur;
            }
        } else {
            const char* hint = tr("Start audio capture to view real-time audio oscilloscope",
                                  "点击「开始采集」查看实时音频示波器波形");
            const ImVec2 ts = ImGui::CalcTextSize(hint);
            dl->AddText(ImVec2(s0.x + (s_size.x - ts.x) * 0.5f,
                               s0.y + (s_size.y - ts.y) * 0.5f),
                        pal.u32_axis, hint);
        }
        if (font_label_ != nullptr) ImGui::PushFont(font_label_);
        dl->AddText(ImVec2(s0.x + 5.0f, s0.y + 3.0f), pal.u32_axis, "+1.0");
        dl->AddText(ImVec2(s0.x + 5.0f, mid_y - 7.0f), pal.u32_axis, " 0.0");
        dl->AddText(ImVec2(s0.x + 5.0f, s1.y - 14.0f), pal.u32_axis, "-1.0");
        char tb_lbl[32];
        std::snprintf(tb_lbl, sizeof(tb_lbl), "%.0f ms/win", static_cast<double>(scope.window_ms));
        const ImVec2 tb_sz = ImGui::CalcTextSize(tb_lbl);
        dl->AddText(ImVec2(s1.x - tb_sz.x - 6.0f, s1.y - tb_sz.y - 2.0f), pal.u32_axis, tb_lbl);
        if (font_label_ != nullptr) ImGui::PopFont();
    } else {
        ImGui::InvisibleButton("spectrum_interact", spec_size);
        spec_hovered = ImGui::IsItemHovered();
        spec_active = ImGui::IsItemActive();
        dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(p0, ImVec2(p0.x + spec_size.x, p0.y + spec_size.y), pal.u32_inset, 6.0f);
        dl->AddRect(p0, ImVec2(p0.x + spec_size.x, p0.y + spec_size.y), pal.u32_border, 6.0f);

        for (int i = 1; i <= 3; ++i) {
            const float gx = p0.x + spec_size.x * static_cast<float>(i) / 4.0f;
            const float gy = p0.y + spec_size.y * static_cast<float>(i) / 4.0f;
            dl->AddLine(ImVec2(gx, p0.y + 1), ImVec2(gx, p0.y + spec_size.y - 1), pal.u32_grid);
            dl->AddLine(ImVec2(p0.x + 1, gy), ImVec2(p0.x + spec_size.x - 1, gy), pal.u32_grid);
        }

        const float min_db =
            wf_auto_scale_ ? eff_wf_lo : (-110.0f + static_cast<float>(wf_gain_db_) * 0.5f);
        const float max_db =
            wf_auto_scale_ ? eff_wf_hi : (0.0f + static_cast<float>(wf_gain_db_) * 0.5f);
        if (dsp_norm_view) {
            bool first = true;
            ImVec2 prev;
            for (int i = 0; i < spec.profile_points; ++i) {
                const float x = p0.x + spec_size.x *
                                            static_cast<float>(i) /
                                            static_cast<float>(spec.profile_points - 1);
                const float y = p0.y + spec_size.y - 16.0f -
                                (spec_size.y - 24.0f) *
                                    (static_cast<float>(spec.profile[static_cast<size_t>(i)]) /
                                     255.0f);
                const ImVec2 cur(x, y);
                if (!first) {
                    dl->AddLine(prev, cur, pal.u32_good, 1.6f);
                }
                first = false;
                prev = cur;
            }
        } else if (spec.bins_db.size() >= 2 && !spec.frequencies_hz.empty()) {
            const size_t bins = std::min(spec.bins_db.size(), spec.frequencies_hz.size());
            bool first = true;
            ImVec2 prev;
            for (size_t i = (complex_iq_view ? 0 : 1); i < bins; ++i) {
                const float f = spec.frequencies_hz[i];
                if (!complex_iq_view && f > max_view_freq) break;
                const float x = p0.x + spec_size.x * freqToNormX(f);
                const float y = p0.y + spec_size.y - 16.0f -
                                (spec_size.y - 24.0f) * levelToNorm(spec.bins_db[i], min_db, max_db);
                ImVec2 cur(x, y);
                if (!first) {
                    dl->AddLine(prev, cur, pal.u32_good, 1.6f);
                }
                first = false;
                prev = cur;
            }
        } else {
            const char* hint =
                dsp_ring_iq_view_
                    ? tr("Waiting for direct IF spectrum...",
                         "正在等待机内直采频谱…")
                    : ((route.effective_source == engine::SpectrumSource::AudioFft) && route.needs_audio_playback
                           ? tr("Turn on audio to view the audio spectrum",
                                "打开音频后显示音频频谱")
                           : tr("Start audio capture to view real-time spectrum",
                                "点击「开始采集」查看实时频谱"));
            const ImVec2 ts = ImGui::CalcTextSize(hint);
            dl->AddText(ImVec2(p0.x + (spec_size.x - ts.x) * 0.5f,
                               p0.y + (spec_size.y - ts.y) * 0.5f),
                        pal.u32_axis, hint);
        }
        if (font_label_ != nullptr) ImGui::PushFont(font_label_);
        char db_top[24], db_bot[24];
        if (dsp_norm_view) {
            std::snprintf(db_top, sizeof(db_top), "100%%");
            std::snprintf(db_bot, sizeof(db_bot), "0%%");
        } else {
            std::snprintf(db_top, sizeof(db_top), "%.0f dB", static_cast<double>(max_db));
            std::snprintf(db_bot, sizeof(db_bot), "%.0f dB", static_cast<double>(min_db));
        }
        dl->AddText(ImVec2(p0.x + 5.0f, p0.y + 3.0f), pal.u32_axis, db_top);
        dl->AddText(ImVec2(p0.x + 5.0f, p0.y + spec_size.y - 28.0f), pal.u32_axis, db_bot);
        for (int i = 0; i <= 4; ++i) {
            char flbl[24];
            const float f_hz = min_view_freq + freq_span * static_cast<float>(i) / 4.0f;
            if (complex_iq_view || iq_sdr_enabled_) {
                const float fk = f_hz / 1000.0f;
                if (std::fabs(fk) < 0.05f) {
                    std::snprintf(flbl, sizeof(flbl), "0 Hz");
                } else {
                    std::snprintf(flbl, sizeof(flbl), "%+.0f kHz", static_cast<double>(fk));
                }
            } else {
                const float fk = f_hz / 1000.0f;
                std::snprintf(flbl, sizeof(flbl), i == 0 ? "0 Hz" : "%.1f kHz", static_cast<double>(fk));
            }
            const ImVec2 ts = ImGui::CalcTextSize(flbl);
            const float lx = std::clamp(p0.x + spec_size.x * static_cast<float>(i) / 4.0f - ts.x * 0.5f,
                                        p0.x + 5.0f, p0.x + spec_size.x - ts.x - 5.0f);
            dl->AddText(ImVec2(lx, p0.y + spec_size.y - ts.y - 2.0f), pal.u32_axis, flbl);
        }
        if (font_label_ != nullptr) ImGui::PopFont();
    }

    // GL Waterfall Plot.
    ImVec2 wf_size(avail.x, wf_h);
    ImVec2 w0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("waterfall_interact", wf_size);
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(w0, ImVec2(w0.x + wf_size.x, w0.y + wf_size.y), pal.u32_inset, 6.0f);
    dl->AddRect(w0, ImVec2(w0.x + wf_size.x, w0.y + wf_size.y), pal.u32_border, 6.0f);

    const bool have_wf =
        spec.waterfall_rows > 0 &&
        (dsp_norm_view
             ? visible_cols >= 2 &&
                   spec.waterfall_norm.size() >=
                       static_cast<size_t>(spec.waterfall_rows) *
                           static_cast<size_t>(spec.profile_points)
             : spec.waterfall_cols > 1 && visible_cols >= 2 &&
                   spec.waterfall_db.size() >=
                       static_cast<size_t>(spec.waterfall_rows) *
                           static_cast<size_t>(spec.waterfall_cols));
    if (have_wf) {
        const int raw_rows = spec.waterfall_rows;
        const int cols = dsp_norm_view ? spec.profile_points : visible_cols;
        const int src_stride = dsp_norm_view ? spec.profile_points : spec.waterfall_cols;
        const bool has_gap_flags =
            spec.waterfall_gap_flags.size() == static_cast<size_t>(raw_rows);
        std::vector<int> display_rows;
        display_rows.reserve(static_cast<size_t>(raw_rows));
        for (int r = 0; r < raw_rows; ++r) {
            const bool is_gap =
                has_gap_flags && spec.waterfall_gap_flags[static_cast<size_t>(r)] != 0;
            if (is_gap && !iq_show_gap_rows_) {
                continue;
            }
            display_rows.push_back(r);
        }
        const int rows = static_cast<int>(display_rows.size());
        const bool dims_changed = wf_tex_cols_ != cols || wf_tex_rows_ != rows;
        const bool scale_changed = std::fabs(eff_wf_lo - wf_tex_lo_db_) > 0.5f ||
                                   std::fabs(eff_wf_hi - wf_tex_hi_db_) > 0.5f;
        const uint64_t now = nowMs();
        const bool frame_changed = wf_tex_frame_ != spec.frames_analyzed;
        if (rows > 0 &&
            (dims_changed || scale_changed || (frame_changed && now - wf_tex_last_upload_ms_ >= 30U))) {
            wf_rgba_scratch_.resize(static_cast<size_t>(rows) * static_cast<size_t>(cols) * 4U);
            const float lo = eff_wf_lo;
            const float hi = eff_wf_hi;
            for (int r = 0; r < rows; ++r) {
                const int src_idx = display_rows[static_cast<size_t>(r)];
                const size_t src_row = static_cast<size_t>(src_idx) *
                                       static_cast<size_t>(src_stride);
                const bool is_gap_row =
                    has_gap_flags &&
                    spec.waterfall_gap_flags[static_cast<size_t>(src_idx)] != 0;
                for (int c = 0; c < cols; ++c) {
                    const ImU32 color =
                        is_gap_row
                            ? (ui_light_ ? IM_COL32(214, 219, 226, 255)
                                         : IM_COL32(15, 17, 23, 255))
                            : (dsp_norm_view
                                   ? cobaltColor(
                                         static_cast<float>(
                                             spec.waterfall_norm[src_row + static_cast<size_t>(c)]) /
                                             255.0f,
                                         ui_light_)
                                   : heatColor(spec.waterfall_db[src_row + static_cast<size_t>(c)],
                                               lo, hi));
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
            if (waterfall_texture_ == 0) glGenTextures(1, &waterfall_texture_);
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
            wf_tex_lo_db_ = eff_wf_lo;
            wf_tex_hi_db_ = eff_wf_hi;
        }
        if (waterfall_texture_ != 0 && rows > 0) {
            dl->AddImage(reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(waterfall_texture_)),
                         ImVec2(w0.x + 1, w0.y + 1),
                         ImVec2(w0.x + wf_size.x - 1, w0.y + wf_size.y - 1),
                         ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
        }

        const bool have_times =
            spec.waterfall_times_ms.size() == static_cast<size_t>(rows) && rows >= 2 &&
            spec.waterfall_times_ms.back() > spec.waterfall_times_ms.front() + 1000U;
        if (have_times && (wf_mark_ft8_ || wf_mark_wspr_) && !dsp_ring_iq_view_) {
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
                        if (y >= w0.y + 2 && y <= w0.y + wf_size.y - 2) {
                            drawDashedLine(dl, ImVec2(w0.x + 1, y),
                                           ImVec2(w0.x + wf_size.x - 1, y), color, 5.0f, 3.0f);
                            const std::string text =
                                std::string(label) + " " + utcHmsText(t) + " UTC";
                            dl->AddText(ImVec2(w0.x + wf_size.x - 132, y - 14), color, text.c_str());
                        }
                    }
                    if (t < period) break;
                    t -= period;
                }
            };
            if (wf_mark_ft8_) drawSlots(15000U, 0U, "FT8", pal.u32_good, 12);
            if (wf_mark_wspr_) drawSlots(120000U, 1000U, "WSPR", pal.u32_accent, 6);
        }
    } else {
        const char* hint =
            dsp_ring_iq_view_
                ? tr("Waiting for direct IF waterfall...",
                     "正在等待机内直采瀑布…")
                : ((route.effective_source == engine::SpectrumSource::AudioFft) && route.needs_audio_playback
                       ? tr("Turn on audio to view the audio waterfall",
                            "打开音频后显示音频瀑布")
                       : tr("Waterfall standby (click spectrum to set decoder tone marker)",
                            "瀑布图待机（采集后点击可锁定解码音调标尺）"));
        const ImVec2 ts = ImGui::CalcTextSize(hint);
        dl->AddText(ImVec2(w0.x + (wf_size.x - ts.x) * 0.5f,
                           w0.y + (wf_size.y - ts.y) * 0.5f),
                    pal.u32_axis, hint);
    }

    wf_hover_hz_ = -1e9f;
    bool has_hover_db = false;
    float hover_db = 0.0f;
    const bool wf_active = ImGui::IsItemActive();
    const bool any_hovered = hovered || spec_hovered;
    const bool any_drag = (wf_active || spec_active) && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    if (any_hovered && wf_size.x > 0.0f) {
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        const float frac = std::clamp((mouse.x - w0.x) / wf_size.x, 0.0f, 1.0f);
        const float hz = min_view_freq + frac * freq_span;
        wf_hover_hz_ = hz;
        if (visible_cols > 1) {
            const int col = std::clamp(
                static_cast<int>(std::lround(frac * static_cast<float>(visible_cols - 1))), 0,
                visible_cols - 1);
            if (!dsp_norm_view && hovered && have_wf) {
                const float y_frac =
                    std::clamp((mouse.y - w0.y) / std::max(1.0f, wf_size.y), 0.0f, 1.0f);
                const int row = std::clamp(
                    static_cast<int>(
                        std::lround((1.0f - y_frac) * static_cast<float>(spec.waterfall_rows - 1))),
                    0, spec.waterfall_rows - 1);
                hover_db = spec.waterfall_db[static_cast<size_t>(row) *
                                                 static_cast<size_t>(spec.waterfall_cols) +
                                             static_cast<size_t>(col)];
                has_hover_db = true;
            } else if (!dsp_norm_view && spec_hovered &&
                       static_cast<size_t>(col) < spec.bins_db.size()) {
                hover_db = spec.bins_db[static_cast<size_t>(col)];
                has_hover_db = true;
            }
        }
        if (dsp_ring_iq_view_) {
            // 机内直采视图为只读；悬停读数显示绝对射频频率。
        } else if (iq_sdr_enabled_) {
            if (clicked || any_drag) {
                iq_sdr_offset_hz_ = std::clamp(std::round(hz / 10.0f) * 10.0f, -20000.0f, 20000.0f);
                engine_.iqDemodulator().setOffsetHz(static_cast<double>(iq_sdr_offset_hz_));
            }
        } else if (clicked) {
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
                engine_.decoders().configureRtty(static_cast<double>(rtty_mark_hz_),
                                                 static_cast<double>(rtty_space_hz_),
                                                 kBauds[std::clamp(rtty_baud_index_, 0, 3)],
                                                 rtty_reverse_);
            } else if (mode == decode::DecoderMode::NAVTEX) {
                const int shift = std::max(10, std::abs(navtex_space_hz_ - navtex_mark_hz_));
                navtex_mark_hz_ = std::clamp(marker - shift / 2, 200, 5000);
                navtex_space_hz_ = std::clamp(marker + shift / 2, 200, 5000);
                engine_.decoders().configureNavtex(navtex_mark_hz_, navtex_space_hz_,
                                                   navtex_auto_tone_, navtex_invert_);
            }
        }
    }
    const ImVec2 total_min(scope_view_enabled_ ? w0.x : p0.x, scope_view_enabled_ ? w0.y : p0.y);
    const ImVec2 total_max(w0.x + wf_size.x, w0.y + wf_size.y);
    if (iq_sdr_enabled_ && !dsp_ring_iq_view_) {
        const float bw = static_cast<float>(iq_sdr_bw_hz_);
        float lo_hz = iq_sdr_offset_hz_ - bw * 0.5f;
        float hi_hz = iq_sdr_offset_hz_ + bw * 0.5f;
        if (iq_sdr_mode_index_ == 0) { // USB
            lo_hz = iq_sdr_offset_hz_ + 150.0f;
            hi_hz = iq_sdr_offset_hz_ + 150.0f + bw;
        } else if (iq_sdr_mode_index_ == 1) { // LSB
            lo_hz = iq_sdr_offset_hz_ - 150.0f - bw;
            hi_hz = iq_sdr_offset_hz_ - 150.0f;
        }
        const float x_lo = w0.x + wf_size.x * freqToNormX(lo_hz);
        const float x_hi = w0.x + wf_size.x * freqToNormX(hi_hz);
        const float x_car = w0.x + wf_size.x * freqToNormX(iq_sdr_offset_hz_);
        dl->AddRectFilled(ImVec2(std::min(x_lo, x_hi), total_min.y + 1),
                          ImVec2(std::max(x_lo, x_hi), total_max.y - 1),
                          IM_COL32(56, 189, 248, 42));
        dl->AddLine(ImVec2(x_car, total_min.y + 1), ImVec2(x_car, total_max.y - 1),
                    pal.u32_warn, 2.0f);
    } else if (wf_marker_hz_ > 0 && static_cast<float>(wf_marker_hz_) <= max_view_freq) {
        const float x = w0.x + wf_size.x * freqToNormX(static_cast<float>(wf_marker_hz_));
        drawDashedLine(dl, ImVec2(x, total_min.y + 1), ImVec2(x, total_max.y - 1),
                       pal.u32_warn, 4.0f, 3.0f);
    }
    if (wf_hover_hz_ > -1e8f) {
        const float x = w0.x + wf_size.x * freqToNormX(wf_hover_hz_);
        drawDashedLine(dl, ImVec2(x, total_min.y + 1), ImVec2(x, total_max.y - 1),
                       pal.u32_accent, 3.0f, 3.0f);
        char freq_txt[64];
        if (dsp_ring_iq_view_ && spec.dsp_ring_iq) {
            const double rf_mhz =
                (spec.center_hz + static_cast<double>(wf_hover_hz_)) / 1e6;
            std::snprintf(freq_txt, sizeof(freq_txt), "%.6f MHz (%+.0f Hz)", rf_mhz,
                          static_cast<double>(wf_hover_hz_));
        } else if (iq_sdr_enabled_) {
            const double rf_mhz =
                static_cast<double>(freq_khz_) / 1000.0 + static_cast<double>(wf_hover_hz_) / 1e6;
            std::snprintf(freq_txt, sizeof(freq_txt), "%.4f MHz (%+.0f Hz)", rf_mhz,
                          static_cast<double>(wf_hover_hz_));
        } else if (wf_hover_hz_ >= 1000.0f) {
            std::snprintf(freq_txt, sizeof(freq_txt), "%.2f kHz",
                          static_cast<double>(wf_hover_hz_) / 1000.0);
        } else {
            std::snprintf(freq_txt, sizeof(freq_txt), "%.0f Hz",
                          static_cast<double>(wf_hover_hz_));
        }
        char label[80];
        if (has_hover_db) {
            std::snprintf(label, sizeof(label), "%s  |  %.1f dB", freq_txt,
                          static_cast<double>(hover_db));
        } else {
            std::snprintf(label, sizeof(label), "%s", freq_txt);
        }
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const float pad_x = 6.0f;
        const float bx = std::clamp(x + 6.0f, total_min.x + 4.0f,
                                    total_max.x - ts.x - pad_x * 2.0f - 4.0f);
        const float by = total_max.y - ts.y - 10.0f;
        dl->AddRectFilled(ImVec2(bx, by - 2.0f),
                          ImVec2(bx + ts.x + pad_x * 2.0f, by + ts.y + 4.0f),
                          IM_COL32(15, 23, 42, 220), 4.0f);
        dl->AddRect(ImVec2(bx, by - 2.0f),
                    ImVec2(bx + ts.x + pad_x * 2.0f, by + ts.y + 4.0f),
                    pal.u32_accent, 4.0f);
        dl->AddText(ImVec2(bx + pad_x, by + 1.0f), IM_COL32(248, 250, 252, 255), label);
    }
}

void DesktopApp::drawScanTab()
{
    const ThemePalette pal = makePalette(ui_light_);
    const bool read_only = radio_.auth_role == engine::AuthRole::Guest;

    // Row 1: Parameters + Quick Steps (including Asia/EU MW 9 kHz).
    ImGui::SetNextItemWidth(82.0f);
    ImGui::InputInt(tr("From kHz", "起始 kHz"), &scan_from_khz_, 0, 0);
    ImGui::SameLine(0, 8);
    ImGui::SetNextItemWidth(82.0f);
    ImGui::InputInt(tr("To kHz", "结束 kHz"), &scan_to_khz_, 0, 0);
    ImGui::SameLine(0, 8);
    ImGui::SetNextItemWidth(58.0f);
    ImGui::InputInt(tr("Step", "步进"), &scan_step_khz_, 0, 0);
    ImGui::SameLine(0, 4);
    static const int kQuickScanSteps[] = {9, 10, 25, 100};
    static const char* const kQuickScanLabels[] = {"9k", "10k", "25k", "100k"};
    for (int i = 0; i < 4; ++i) {
        if (i > 0) ImGui::SameLine(0, 2);
        if (segmentButton(kQuickScanLabels[i], scan_step_khz_ == kQuickScanSteps[i], pal)) {
            scan_step_khz_ = kQuickScanSteps[i];
        }
    }
    ImGui::SameLine(0, 8);
    ImGui::SetNextItemWidth(52.0f);
    ImGui::InputInt("BW kHz", &scan_bw_khz_, 0, 0);
    ImGui::SameLine(0, 8);
    ImGui::Checkbox(tr("Repeat", "循环"), &scan_repeat_);
    ImGui::SameLine(0, 8);
    if (ImGui::Checkbox(tr("Max hold", "最大保持"), &scan_max_hold_)) {
        engine_.radio().setScanMaxHold(scan_max_hold_);
    }

    scan_from_khz_ = std::clamp(scan_from_khz_, 1, 327100);
    scan_to_khz_ = std::clamp(scan_to_khz_, 1, 327100);
    scan_step_khz_ = std::max(1, scan_step_khz_);
    const double full_from = static_cast<double>(scan_from_khz_);
    const double full_to = static_cast<double>(std::max(scan_from_khz_ + 1, scan_to_khz_));
    scan_viewport_.setFullRange(full_from, full_to, static_cast<double>(scan_step_khz_));

    // Row 2: Actions, Zoom/Pan controls & status.
    ImGui::BeginDisabled(read_only);
    if (radio_.scan_active) {
        if (dangerButton(tr("Stop Scan", "停止扫描"), pal)) {
            engine_.radio().stopScan();
        }
    } else {
        if (primaryButton(tr("Start Scan", "开始扫描"), pal)) {
            engine_.radio().setScanMaxHold(scan_max_hold_);
            engine_.radio().startScan(static_cast<uint32_t>(scan_from_khz_),
                                      static_cast<uint32_t>(scan_to_khz_),
                                      static_cast<uint32_t>(scan_step_khz_),
                                      std::max(0, scan_bw_khz_) * 1000, scan_repeat_);
        }
    }
    ImGui::SameLine(0, 6);
    if (ImGui::Button(tr("Tune Peak", "调谐峰值"))) {
        engine_.radio().tuneToScanPeak();
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 6);
    if (ImGui::Button(tr("Clear", "清除"))) {
        engine_.radio().clearScanData();
    }
    ImGui::SameLine(0, 10);
    if (ImGui::Button(tr("Zoom +", "放大"))) scan_viewport_.zoomBy(1.0 / 1.35, 0.5);
    ImGui::SameLine(0, 4);
    if (ImGui::Button(tr("Zoom -", "缩小"))) scan_viewport_.zoomBy(1.35, 0.5);
    ImGui::SameLine(0, 4);
    if (ImGui::Button(tr("Reset", "重置"))) scan_viewport_.reset();
    ImGui::SameLine(0, 4);
    if (ImGui::Button(tr("Band Defaults", "波段默认"))) {
        const engine::ScanContext ctx =
            engine::scanContextFor(radio_.demod, radio_.band, radio_.raw_mode);
        scan_from_khz_ = static_cast<int>(ctx.from_khz);
        scan_to_khz_ = static_cast<int>(ctx.to_khz);
        scan_step_khz_ = static_cast<int>(ctx.step_khz);
        scan_viewport_.setFullRange(static_cast<double>(scan_from_khz_),
                                    static_cast<double>(scan_to_khz_),
                                    static_cast<double>(scan_step_khz_));
    }

    ImGui::SameLine(0, 8);
    if (font_label_ != nullptr) ImGui::PushFont(font_label_);
    ImGui::TextColored(pal.text_secondary, "%.1fx", scan_viewport_.zoomRatio());
    if (font_label_ != nullptr) ImGui::PopFont();

    if (radio_.scan_active) {
        ImGui::SameLine(0, 10);
        ImGui::TextColored(pal.good, "%s %d pts", tr("Scanning...", "扫描中..."),
                           radio_.scan_round_points);
    } else if (radio_.has_scan_peak) {
        ImGui::SameLine(0, 10);
        if (radio_.scan_peak.freq_khz < 3000U) {
            ImGui::TextColored(pal.warn, "Peak %u kHz · %.1f %s",
                               static_cast<unsigned>(radio_.scan_peak.freq_khz),
                               protocol::convertSignalFromDbf(radio_.scan_peak.level, signal_unit_),
                               protocol::signalUnitDisplayName(signal_unit_));
        } else {
            ImGui::TextColored(pal.warn, "Peak %.2f MHz · %.1f %s",
                               static_cast<double>(radio_.scan_peak.freq_khz) / 1000.0,
                               protocol::convertSignalFromDbf(radio_.scan_peak.level, signal_unit_),
                               protocol::signalUnitDisplayName(signal_unit_));
        }
    }

    const ImVec2 avail = ImGui::GetContentRegionAvail();
    ImVec2 size(avail.x, std::max(220.0f, avail.y - 4.0f));
    if (size.x < 20.0f) return;

    ImVec2 p0 = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("scan_chart_interact", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    const bool activated = ImGui::IsItemActivated();
    const bool deactivated = ImGui::IsItemDeactivated();
    const ImGuiIO& io = ImGui::GetIO();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p1(p0.x + size.x, p0.y + size.y);
    dl->AddRectFilled(p0, p1, pal.u32_inset, 6.0f);
    dl->AddRect(p0, p1, pal.u32_border, 6.0f);

    if (hovered && io.MouseWheel != 0.0f && !ImGui::IsAnyItemActive()) {
        const double ratio =
            std::clamp(static_cast<double>((io.MousePos.x - p0.x) / size.x), 0.0, 1.0);
        scan_viewport_.zoomBy(io.MouseWheel > 0 ? 1.0 / 1.25 : 1.25, ratio);
    }
    if (activated) {
        scan_drag_start_x_ = io.MousePos.x;
        scan_drag_view_from_ = scan_viewport_.view_from_khz;
        scan_drag_view_to_ = scan_viewport_.view_to_khz;
        scan_drag_moved_ = false;
    }
    if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const double dx = io.MousePos.x - scan_drag_start_x_;
        if (std::fabs(dx) > 4.0) scan_drag_moved_ = true;
        if (scan_drag_moved_) {
            scan_viewport_.view_from_khz = scan_drag_view_from_;
            scan_viewport_.view_to_khz = scan_drag_view_to_;
            scan_viewport_.panByNormalizedDelta(-dx / std::max(1.0, static_cast<double>(size.x)));
            scan_hover_freq_khz_ = -1.0;
        }
    }
    scan_viewport_.clamp();

    const double x_min = scan_viewport_.view_from_khz;
    const double x_max = scan_viewport_.view_to_khz;
    const double x_span = std::max(1e-6, x_max - x_min);
    const uint32_t tune_step =
        scan_step_khz_ > 0 ? static_cast<uint32_t>(scan_step_khz_)
                           : (ext_step_hz_ >= 1000 ? static_cast<uint32_t>(ext_step_hz_ / 1000)
                                                   : (radio_.step_khz > 0 ? radio_.step_khz : 1));
    if (hovered && !scan_drag_moved_) {
        const double ratio =
            std::clamp(static_cast<double>((io.MousePos.x - p0.x) / size.x), 0.0, 1.0);
        scan_hover_freq_khz_ = static_cast<double>(
            engine::snapScanFrequencyKhz(x_min + ratio * x_span, tune_step,
                                         static_cast<uint32_t>(full_from),
                                         static_cast<uint32_t>(full_to)));
    } else if (!hovered) {
        scan_hover_freq_khz_ = -1.0;
    }
    if (!read_only && deactivated && !scan_drag_moved_ && hovered &&
        scan_hover_freq_khz_ >= 0.0) {
        uint32_t target_khz = static_cast<uint32_t>(std::llround(scan_hover_freq_khz_));
        if (!radio_.scan_points.empty()) {
            protocol::ScanPoint nearest;
            if (engine::nearestScanPoint(radio_.scan_points, scan_hover_freq_khz_, &nearest) &&
                std::fabs(static_cast<double>(nearest.freq_khz) - scan_hover_freq_khz_) <=
                    static_cast<double>(tune_step)) {
                target_khz = nearest.freq_khz;
            }
        }
        engine_.radio().tuneToScanFrequency(target_khz);
    }

    const ImVec2 plot_min(p0.x + 8, p0.y + 8);
    const ImVec2 plot_max(p1.x - 8, p1.y - 20);
    const float plot_w = std::max(1.0f, plot_max.x - plot_min.x);
    const float plot_h = std::max(1.0f, plot_max.y - plot_min.y);
    const auto& pts = radio_.scan_points;
    double y_min = 0.0, y_max = 90.0;
    if (!pts.empty()) {
        double lo = pts.front().level, hi = pts.front().level;
        for (const auto& pt : pts) {
            lo = std::min(lo, pt.level);
            hi = std::max(hi, pt.level);
        }
        y_min = std::floor((lo - 5.0) / 5.0) * 5.0;
        y_max = std::ceil((hi + 5.0) / 5.0) * 5.0;
        if (y_max - y_min < 20.0) y_max = y_min + 20.0;
    }
    const double y_span = std::max(1e-6, y_max - y_min);
    auto xOf = [&](double khz) {
        return plot_min.x + plot_w * static_cast<float>(std::clamp((khz - x_min) / x_span, 0.0, 1.0));
    };
    auto yOf = [&](double level) {
        return plot_max.y - plot_h * static_cast<float>(std::clamp((level - y_min) / y_span, 0.0, 1.0));
    };

    if (font_label_ != nullptr) ImGui::PushFont(font_label_);
    for (int i = 0; i <= 4; ++i) {
        const float gx = plot_min.x + plot_w * static_cast<float>(i) / 4.0f;
        const float gy = plot_min.y + plot_h * static_cast<float>(i) / 4.0f;
        dl->AddLine(ImVec2(gx, plot_min.y), ImVec2(gx, plot_max.y), pal.u32_grid);
        dl->AddLine(ImVec2(plot_min.x, gy), ImVec2(plot_max.x, gy), pal.u32_grid);
        const double f = x_min + x_span * static_cast<double>(i) / 4.0;
        char label[32];
        if (x_max >= 3000.0) std::snprintf(label, sizeof(label), "%.2f MHz", f / 1000.0);
        else std::snprintf(label, sizeof(label), "%.0f kHz", f);
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const float lx = std::clamp(gx - ts.x * 0.5f, p0.x + 4.0f, p1.x - ts.x - 4.0f);
        dl->AddText(ImVec2(lx, p1.y - ts.y - 3.0f), pal.u32_axis, label);
    }
    char ybuf[32];
    const char* unit_lbl = protocol::signalUnitDisplayName(signal_unit_);
    std::snprintf(ybuf, sizeof(ybuf), "%.0f %s",
                  protocol::convertSignalFromDbf(y_max, signal_unit_), unit_lbl);
    dl->AddText(ImVec2(plot_min.x + 4, plot_min.y + 2), pal.u32_axis, ybuf);
    std::snprintf(ybuf, sizeof(ybuf), "%.0f %s",
                  protocol::convertSignalFromDbf(y_min, signal_unit_), unit_lbl);
    dl->AddText(ImVec2(plot_min.x + 4, plot_max.y - 16), pal.u32_axis, ybuf);
    if (font_label_ != nullptr) ImGui::PopFont();

    if (!pts.empty()) {
        std::vector<const protocol::ScanPoint*> visible;
        for (const auto& pt : pts) {
            if (static_cast<double>(pt.freq_khz) >= x_min &&
                static_cast<double>(pt.freq_khz) <= x_max) {
                visible.push_back(&pt);
            }
        }
        for (size_t i = 1; i < visible.size(); ++i) {
            const ImVec2 a(xOf(visible[i - 1]->freq_khz), yOf(visible[i - 1]->level));
            const ImVec2 b(xOf(visible[i]->freq_khz), yOf(visible[i]->level));
            dl->AddQuadFilled(ImVec2(a.x, plot_max.y), a, b, ImVec2(b.x, plot_max.y),
                              pal.u32_accent_fill);
            dl->AddLine(a, b, pal.u32_accent, 1.8f);
        }
        if (radio_.has_scan_peak &&
            static_cast<double>(radio_.scan_peak.freq_khz) >= x_min &&
            static_cast<double>(radio_.scan_peak.freq_khz) <= x_max) {
            const ImVec2 pp(xOf(radio_.scan_peak.freq_khz), yOf(radio_.scan_peak.level));
            dl->AddCircle(pp, 5.5f, pal.u32_warn, 0, 1.8f);
        }
    } else {
        const char* empty_hint = tr("No scan data yet — click Start Scan (scroll zoom, drag pan, click to tune)",
                                    "暂无扫描数据 — 点击「开始扫描」（支持滚轮缩放、拖拽平移、点击调谐）");
        const ImVec2 ts = ImGui::CalcTextSize(empty_hint);
        dl->AddText(ImVec2(plot_min.x + (plot_w - ts.x) * 0.5f,
                           plot_min.y + (plot_h - ts.y) * 0.5f),
                    pal.u32_axis, empty_hint);
    }

    if (scan_hover_freq_khz_ >= x_min && scan_hover_freq_khz_ <= x_max) {
        const float hx = xOf(scan_hover_freq_khz_);
        dl->AddLine(ImVec2(hx, plot_min.y), ImVec2(hx, plot_max.y), pal.u32_danger, 1.0f);
        protocol::ScanPoint nearest;
        const bool has_pt =
            !pts.empty() && engine::nearestScanPoint(pts, scan_hover_freq_khz_, &nearest) &&
            std::fabs(static_cast<double>(nearest.freq_khz) - scan_hover_freq_khz_) <=
                std::max(1.0, static_cast<double>(tune_step) * 2.0);
        char label[72];
        if (scan_hover_freq_khz_ >= 3000.0) {
            if (has_pt) {
                std::snprintf(label, sizeof(label), "%.3f MHz  |  %.1f %s",
                              scan_hover_freq_khz_ / 1000.0,
                              protocol::convertSignalFromDbf(nearest.level, signal_unit_),
                              unit_lbl);
            } else {
                std::snprintf(label, sizeof(label), "%.3f MHz", scan_hover_freq_khz_ / 1000.0);
            }
        } else {
            if (has_pt) {
                std::snprintf(label, sizeof(label), "%.0f kHz  |  %.1f %s",
                              scan_hover_freq_khz_,
                              protocol::convertSignalFromDbf(nearest.level, signal_unit_),
                              unit_lbl);
            } else {
                std::snprintf(label, sizeof(label), "%.0f kHz", scan_hover_freq_khz_);
            }
        }
        const ImVec2 ts = ImGui::CalcTextSize(label);
        const float pad_x = 6.0f;
        const float lx = std::clamp(hx - (ts.x + pad_x * 2.0f) * 0.5f, plot_min.x + 2.0f,
                                    plot_max.x - ts.x - pad_x * 2.0f - 2.0f);
        const float ly = plot_min.y + 4.0f;
        dl->AddRectFilled(ImVec2(lx, ly), ImVec2(lx + ts.x + pad_x * 2.0f, ly + ts.y + 4.0f),
                          IM_COL32(15, 23, 42, 220), 4.0f);
        dl->AddRect(ImVec2(lx, ly), ImVec2(lx + ts.x + pad_x * 2.0f, ly + ts.y + 4.0f),
                    pal.u32_warn, 4.0f);
        dl->AddText(ImVec2(lx + pad_x, ly + 2.0f), IM_COL32(254, 240, 138, 255), label);
    }
}

void DesktopApp::exportDecoderText(int format)
{
    const engine::DecodeExportFormat fmt =
        format == 0 ? engine::DecodeExportFormat::Txt
                    : (format == 1 ? engine::DecodeExportFormat::Csv
                                   : engine::DecodeExportFormat::Json);
    const std::string path = format == 0 ? "tefdeck-decode.txt"
                           : format == 1 ? "tefdeck-decode.csv"
                                         : "tefdeck-decode.json";
    // Non-blocking background export via DecodeLogStore (RFC 4180 + formula-safe CSV).
    engine_.decodeLogs().enqueueExport(path, fmt);
    status_message_ = std::string(tr("Queued export: ", "已加入后台导出: ")) + path;
}

void DesktopApp::drawDecoderParameters(decode::DecoderMode mode)
{
    if (mode == decode::DecoderMode::CW) {
        ImGui::SetNextItemWidth(130);
        bool changed = ImGui::SliderInt(tr("Tone Hz", "音调 Hz"), &cw_tone_hz_, 300, 1500);
        ImGui::SameLine(0, 10);
        ImGui::SetNextItemWidth(120);
        changed |= ImGui::SliderInt("WPM", &cw_wpm_, 5, 60);
        if (changed) engine_.decoders().configureCw(cw_tone_hz_, cw_wpm_);
    } else if (mode == decode::DecoderMode::RTTY) {
        ImGui::SetNextItemWidth(100);
        bool changed = ImGui::InputInt("Mark Hz", &rtty_mark_hz_, 5, 50);
        ImGui::SameLine(0, 8);
        ImGui::SetNextItemWidth(100);
        changed |= ImGui::InputInt("Space Hz", &rtty_space_hz_, 5, 50);
        rtty_mark_hz_ = std::clamp(rtty_mark_hz_, 200, 4000);
        rtty_space_hz_ = std::clamp(rtty_space_hz_, 200, 4000);
        static const char* const kBaudNames[] = {"45.45", "50", "75", "110"};
        static const double kBaudValues[] = {45.45, 50.0, 75.0, 110.0};
        rtty_baud_index_ = std::clamp(rtty_baud_index_, 0, 3);
        ImGui::SameLine(0, 8);
        ImGui::SetNextItemWidth(80);
        changed |= ImGui::Combo(tr("Baud", "波特率"), &rtty_baud_index_, kBaudNames, 4);
        ImGui::SameLine(0, 8);
        changed |= ImGui::Checkbox(tr("Reverse", "反转"), &rtty_reverse_);
        if (changed) {
            engine_.decoders().configureRtty(static_cast<double>(rtty_mark_hz_),
                                             static_cast<double>(rtty_space_hz_),
                                             kBaudValues[rtty_baud_index_], rtty_reverse_);
        }
    } else if (mode == decode::DecoderMode::PSK31) {
        ImGui::SetNextItemWidth(130);
        bool changed = ImGui::SliderInt(tr("Tone Hz", "音调 Hz"), &psk_tone_hz_, 200, 4000);
        ImGui::SameLine(0, 8);
        changed |= ImGui::Checkbox(tr("Auto tone", "自动音调"), &psk_auto_tone_);
        ImGui::SameLine(0, 8);
        changed |= ImGui::Checkbox("AFC", &psk_afc_);
        ImGui::SameLine(0, 8);
        changed |= ImGui::Checkbox(tr("Invert", "反相"), &psk_invert_);
        if (changed) {
            engine_.decoders().configurePsk31(psk_tone_hz_, psk_auto_tone_, psk_afc_, psk_invert_);
        }
    } else if (mode == decode::DecoderMode::NAVTEX) {
        ImGui::SetNextItemWidth(100);
        bool changed = ImGui::InputInt("Mark Hz", &navtex_mark_hz_, 5, 50);
        ImGui::SameLine(0, 8);
        ImGui::SetNextItemWidth(100);
        changed |= ImGui::InputInt("Space Hz", &navtex_space_hz_, 5, 50);
        navtex_mark_hz_ = std::clamp(navtex_mark_hz_, 200, 5000);
        navtex_space_hz_ = std::clamp(navtex_space_hz_, 200, 5000);
        ImGui::SameLine(0, 8);
        changed |= ImGui::Checkbox(tr("Auto tone", "自动音调"), &navtex_auto_tone_);
        ImGui::SameLine(0, 8);
        changed |= ImGui::Checkbox(tr("Invert", "反相"), &navtex_invert_);
        if (changed) {
            engine_.decoders().configureNavtex(navtex_mark_hz_, navtex_space_hz_,
                                               navtex_auto_tone_, navtex_invert_);
        }
    } else if (mode == decode::DecoderMode::WEFAX) {
        static const char* const kLpmNames[] = {"60 LPM", "120 LPM", "240 LPM"};
        static const int kLpmValues[] = {60, 120, 240};
        wefax_lpm_index_ = std::clamp(wefax_lpm_index_, 0, 2);
        ImGui::SetNextItemWidth(105);
        if (ImGui::Combo("LPM", &wefax_lpm_index_, kLpmNames, 3)) {
            engine_.decoders().configureWefaxLpm(kLpmValues[wefax_lpm_index_]);
        }
        ImGui::SameLine(0, 10);
        bool slant_changed = ImGui::Checkbox(tr("Auto slant", "自动倾斜校正"), &wefax_auto_slant_);
        ImGui::SameLine(0, 10);
        ImGui::SetNextItemWidth(130);
        slant_changed |= ImGui::SliderInt(tr("Slant ppm", "手动微调 ppm"),
                                          &wefax_manual_slant_ppm_, -2000, 2000);
        if (slant_changed) {
            engine_.decoders().configureWefaxSlant(wefax_auto_slant_,
                                                   static_cast<double>(wefax_manual_slant_ppm_));
        }
        ImGui::SameLine(0, 10);
        ImGui::TextDisabled("Est: %+.0f ppm", engine_.decoders().wefax().estimatedSlantPpm());

        if (ImGui::CollapsingHeader(tr("WEFAX UTC Schedule", "WEFAX UTC 定时接收计划"))) {
            ImGui::SetNextItemWidth(110);
            ImGui::InputText("##wf_name", wefax_sched_name_, sizeof(wefax_sched_name_));
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(48);
            ImGui::InputInt("H##wf_h", &wefax_sched_hour_, 0, 0);
            wefax_sched_hour_ = std::clamp(wefax_sched_hour_, 0, 23);
            ImGui::SameLine(0, 4);
            ImGui::SetNextItemWidth(48);
            ImGui::InputInt("M##wf_m", &wefax_sched_min_, 0, 0);
            wefax_sched_min_ = std::clamp(wefax_sched_min_, 0, 59);
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(54);
            ImGui::InputInt("Min##wf_d", &wefax_sched_dur_, 0, 0);
            wefax_sched_dur_ = std::clamp(wefax_sched_dur_, 1, 180);
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(78);
            ImGui::InputInt("kHz##wf_f", &wefax_sched_freq_khz_, 0, 0);
            wefax_sched_freq_khz_ = std::clamp(wefax_sched_freq_khz_, 100, 30000);
            ImGui::SameLine(0, 6);
            if (ImGui::Button(tr("+ Add UTC", "+ 添加计划"))) {
                engine::WefaxScheduleEntry e;
                e.name = wefax_sched_name_[0] ? wefax_sched_name_ : "WEFAX";
                e.start_hour_utc = wefax_sched_hour_;
                e.start_minute_utc = wefax_sched_min_;
                e.duration_min = wefax_sched_dur_;
                e.freq_hz = static_cast<uint64_t>(wefax_sched_freq_khz_) * 1000ULL;
                e.lpm = kLpmValues[wefax_lpm_index_];
                e.auto_save_image = true;
                engine_.wefaxScheduler().addOrUpdate(e);
            }
            const auto scheds = engine_.wefaxScheduler().entries();
            for (const auto& s : scheds) {
                ImGui::PushID(s.id.c_str());
                ImGui::Text("%02d:%02d UTC (%dm) · %.1f kHz · %d LPM · %s",
                            s.start_hour_utc, s.start_minute_utc, s.duration_min,
                            static_cast<double>(s.freq_hz) / 1000.0, s.lpm, s.name.c_str());
                ImGui::SameLine(0, 8);
                if (ImGui::SmallButton(tr("Remove", "删除"))) {
                    engine_.wefaxScheduler().remove(s.id);
                }
                ImGui::PopID();
            }
        }
    }
}

void DesktopApp::drawDecoderImages(decode::DecoderMode mode)
{
    if (mode != decode::DecoderMode::SSTV && mode != decode::DecoderMode::WEFAX) {
        return;
    }
    const uint8_t* rgba = nullptr;
    int w = 0, h = 0, kind = 0, key_rows = 0;
    uint32_t image_id = 0;
    const decode::SstvImage* sstv_shown = nullptr;
    const decode::WefaxImage* wefax_shown = nullptr;

    if (mode == decode::DecoderMode::SSTV) {
        const decode::SstvImage* img =
            sstv_gallery_index_ == 0 || sstv_gallery_.empty()
                ? &engine_.decoders().sstvImage()
                : &sstv_gallery_[static_cast<size_t>(
                      std::clamp(sstv_gallery_index_ - 1, 0,
                                 static_cast<int>(sstv_gallery_.size()) - 1))];
        if (img->width > 0 && img->height > 0 &&
            img->rgb.size() >= static_cast<size_t>(img->width) * static_cast<size_t>(img->height) * 3U) {
            const size_t pixels = static_cast<size_t>(img->width) * static_cast<size_t>(img->height);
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
        const decode::WefaxImage* img =
            wefax_gallery_index_ == 0 || wefax_gallery_.empty()
                ? &engine_.decoders().wefaxImage()
                : &wefax_gallery_[static_cast<size_t>(
                      std::clamp(wefax_gallery_index_ - 1, 0,
                                 static_cast<int>(wefax_gallery_.size()) - 1))];
        if (img->width > 0 && img->lines > 0 &&
            img->gray.size() >= static_cast<size_t>(img->width) * static_cast<size_t>(img->lines)) {
            const size_t pixels = static_cast<size_t>(img->width) * static_cast<size_t>(img->lines);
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
        ImGui::TextDisabled("%s", mode == decode::DecoderMode::SSTV
                                      ? tr("SSTV: waiting for VIS header...", "SSTV：等待 VIS 同步头...")
                                      : tr("WEFAX: waiting for start tone...", "WEFAX：等待启动音..."));
        return;
    }

    if (image_texture_ == 0) glGenTextures(1, &image_texture_);
    if (texture_key_mode_ != kind || texture_key_id_ != image_id ||
        texture_key_rows_ != key_rows) {
        glBindTexture(GL_TEXTURE_2D, image_texture_);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
        texture_key_mode_ = kind;
        texture_key_id_ = image_id;
        texture_key_rows_ = key_rows;
    }
    const float avail = std::max(120.0f, ImGui::GetContentRegionAvail().x);
    float scale = std::min(avail, 480.0f) / static_cast<float>(w);
    if (h * scale > 220.0f) scale = 220.0f / static_cast<float>(h);
    ImGui::Image(reinterpret_cast<ImTextureID>(static_cast<uintptr_t>(image_texture_)),
                 ImVec2(static_cast<float>(w) * scale, static_cast<float>(h) * scale),
                 ImVec2(0.0f, 1.0f), ImVec2(1.0f, 0.0f));
    if (sstv_shown != nullptr && ImGui::Button(tr("Save PPM", "保存 PPM"))) {
        writePpmFile("tefdeck-sstv.ppm", sstv_shown->width, sstv_shown->height,
                     sstv_shown->rgb.data());
    } else if (wefax_shown != nullptr) {
        if (ImGui::Button(tr("Save PNG", "保存 PNG"))) {
            std::string err;
            status_message_ = engine::saveWefaxImagePng(*wefax_shown, "tefdeck-wefax.png", &err)
                                  ? tr("Saved tefdeck-wefax.png", "已保存 tefdeck-wefax.png")
                                  : ("PNG error: " + err);
        }
        ImGui::SameLine(0, 6);
        if (ImGui::Button(tr("Save PGM", "保存 PGM"))) {
            writePgmFile("tefdeck-wefax.pgm", wefax_shown->width, wefax_shown->lines,
                         wefax_shown->gray.data());
        }
        if (std::fabs(wefax_shown->applied_slant_ppm) >= 0.5) {
            ImGui::SameLine(0, 8);
            ImGui::TextDisabled("Slant corrected: %+.0f ppm", wefax_shown->applied_slant_ppm);
        }
    }
}

void DesktopApp::drawDecoderTab()
{
    const ThemePalette pal = makePalette(ui_light_);
    decode::DecoderMode current = engine_.decoders().activeMode();
    const auto& presets = engine::decoderPresets();
    int current_index = engine::decoderPresetIndex(current);

    ImGui::SetNextItemWidth(160.0f);
    if (ImGui::Combo(tr("Decoder", "解码器"), &current_index, [](void* data, int idx) {
            const auto* list = static_cast<const std::vector<engine::DecoderPreset>*>(data);
            return (idx >= 0 && idx < static_cast<int>(list->size()))
                       ? (*list)[static_cast<size_t>(idx)].label
                       : "";
        }, const_cast<std::vector<engine::DecoderPreset>*>(&presets),
        static_cast<int>(presets.size()))) {
        const auto& preset = presets[static_cast<size_t>(current_index)];
        selectDecoderWithSmartRouting(preset.mode);
    }
    auto status = engine_.decoders().status();
    ImGui::SameLine(0, 10);
    ImGui::TextColored(pal.accent, "%s", status.status.c_str());
    if (status.wpm > 0.0) {
        ImGui::SameLine(0, 8);
        ImGui::Text("%.1f WPM", status.wpm);
    }
    if (status.snr_db > 0.0) {
        ImGui::SameLine(0, 8);
        ImGui::Text("%.1f dB", status.snr_db);
    }

    // 24px Signal Flow Chain pill + gentle dismissible fallback hint banner.
    const engine::RoutingContext rctx = buildRoutingContext();
    const engine::RoutingAdvice advice = engine::SignalRoutingAdvisor::evaluate(rctx);
    {
        const std::string& flow_txt = ui_chinese_ ? advice.flow_chain_zh : advice.flow_chain_en;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float pill_h = 24.0f;
        const ImVec2 p0 = ImGui::GetCursorScreenPos();
        const ImVec2 ts = ImGui::CalcTextSize(flow_txt.c_str());
        const float pill_w = ts.x + 28.0f;
        const ImU32 dot_c = !rctx.data_running
                                ? pal.u32_axis
                                : (signal_mode_ == engine::SignalMode::Iq40k
                                       ? pal.u32_accent
                                       : (signal_mode_ == engine::SignalMode::DiscIf ? pal.u32_warn
                                                                                      : pal.u32_good));
        dl->AddRectFilled(p0, ImVec2(p0.x + pill_w, p0.y + pill_h), pal.u32_inset, pill_h * 0.5f);
        dl->AddRect(p0, ImVec2(p0.x + pill_w, p0.y + pill_h), pal.u32_border, pill_h * 0.5f);
        dl->AddCircleFilled(ImVec2(p0.x + 11.0f, p0.y + pill_h * 0.5f), 3.5f, dot_c);
        dl->AddText(ImVec2(p0.x + 20.0f, p0.y + (pill_h - ts.y) * 0.5f),
                    pal.u32_text_primary, flow_txt.c_str());
        ImGui::Dummy(ImVec2(pill_w, pill_h));
        ImGui::SameLine(0, 8);
        if (ImGui::SmallButton(tr("Data Plane...", "配置数据面..."))) {
            data_plane_modal_open_requested_ = true;
        }
    }

    if (advice.severity != engine::HintSeverity::None &&
        !advice.hint_key.empty() &&
        advice.hint_key != dismissed_hint_key_) {
        const std::string& hint_txt = ui_chinese_ ? advice.hint_zh : advice.hint_en;
        const ImVec4 stripe_col =
            advice.severity == engine::HintSeverity::Warning ? pal.warn : pal.accent;
        ImGui::PushStyleColor(ImGuiCol_ChildBg,
                              ui_light_ ? ImVec4(0.99f, 0.96f, 0.88f, 1.0f)
                                        : ImVec4(0.20f, 0.16f, 0.08f, 1.0f));
        ImGui::PushStyleColor(ImGuiCol_Border, stripe_col);
        ImGui::BeginChild("##routing_hint_bar", ImVec2(0, ImGui::GetFrameHeight() + 12.0f),
                          ImGuiChildFlags_Border,
                          ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::AlignTextToFramePadding();
        ImGui::TextColored(stripe_col, "%s", hint_txt.c_str());
        if (advice.action != engine::HintAction::None) {
            const std::string& act_lbl =
                ui_chinese_ ? advice.action_label_zh : advice.action_label_en;
            ImGui::SameLine(0, 10);
            if (primaryButton(act_lbl.c_str(), pal)) {
                applyRoutingHintAction(advice.action);
            }
        }
        ImGui::SameLine(0, 6);
        if (ImGui::SmallButton("x##dismiss_hint")) {
            dismissed_hint_key_ = advice.hint_key;
        }
        ImGui::EndChild();
        ImGui::PopStyleColor(2);
    }

    // Quick frequency + mode presets strip for the active decoder (or curated list when Off).
    {
        const auto qpresets = engine::decoderQuickPresetsFor(current);
        if (!qpresets.empty()) {
            ImGui::TextColored(pal.text_secondary, "%s",
                               tr("Quick Presets:", "常用频点预设："));
            const float avail_x = ImGui::GetContentRegionAvail().x;
            float line_x = ImGui::GetCursorPosX();
            const float max_x = line_x + avail_x;
            for (size_t i = 0; i < qpresets.size(); ++i) {
                const auto& qp = qpresets[i];
                const char* lbl = ui_chinese_ ? qp.label_zh : qp.label_en;
                const float btn_w = ImGui::CalcTextSize(lbl).x + 18.0f;
                if (i > 0 && line_x + btn_w + 6.0f < max_x) {
                    ImGui::SameLine(0, 5);
                } else if (i > 0) {
                    line_x = ImGui::GetCursorPosX();
                }
                ImGui::PushID(qp.id);
                if (ImGui::SmallButton(lbl)) {
                    applyQuickPreset(qp);
                }
                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s", ui_chinese_ ? qp.note_zh : qp.note_en);
                }
                ImGui::PopID();
                line_x = ImGui::GetItemRectMax().x - ImGui::GetWindowPos().x;
            }
        }
    }

    const engine::DecoderPreset* active_preset = engine::findDecoderPreset(current);
    if (active_preset != nullptr) {
        const char* hint_text =
            (current == decode::DecoderMode::Off)
                ? tr("No host decoder active.", "当前未启用主机解码器。")
                : active_preset->hint;
        ImGui::TextColored(pal.text_secondary, "%s", hint_text);
    }

    if (ImGui::Button(tr("Clear", "清空"))) {
        engine_.decoders().clearText();
        engine_.decodeLogs().clear();
    }
    ImGui::SameLine(0, 8);
    ImGui::Checkbox(tr("Auto-scroll", "自动滚动"), &decoder_auto_scroll_);
    ImGui::SameLine(0, 8);
    ImGui::Checkbox(tr("Highlight", "呼号高亮"), &decoder_highlight_);
    ImGui::SameLine(0, 8);
    if (ImGui::Button("TXT")) exportDecoderText(0);
    ImGui::SameLine(0, 4);
    if (ImGui::Button("CSV")) exportDecoderText(1);
    ImGui::SameLine(0, 4);
    if (ImGui::Button("JSON")) exportDecoderText(2);
    ImGui::SameLine(0, 8);
    static const char* const kAutoSaveLabels[] = {"Auto: Off", "Auto: 1m", "Auto: 5m", "Auto: 15m"};
    static const int kAutoSaveSecs[] = {0, 60, 300, 900};
    decoder_autosave_idx_ = std::clamp(decoder_autosave_idx_, 0, 3);
    ImGui::SetNextItemWidth(104.0f);
    if (ImGui::Combo("##autosave_int", &decoder_autosave_idx_, kAutoSaveLabels, 4)) {
        engine::AutoSaveConfig acfg;
        acfg.enabled = (decoder_autosave_idx_ > 0);
        acfg.interval_sec = kAutoSaveSecs[decoder_autosave_idx_];
        acfg.path = "tefdeck-decode-autosave.json";
        acfg.format = engine::DecodeExportFormat::Json;
        engine_.decodeLogs().setAutoSaveConfig(acfg);
    }

    // Keyword & NAVTEX urgent alert bar.
    ImGui::SetNextItemWidth(220.0f);
    bool alert_cfg_changed = false;
    ImGui::InputTextWithHint("##alert_kw", tr("Alert keywords (e.g. MAYDAY,BA1AA)", "告警关键词（逗号分隔，如 MAYDAY,BA1AA）"),
                             alert_keywords_buf_, sizeof(alert_keywords_buf_));
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        alert_cfg_changed = true;
    }
    ImGui::SameLine(0, 8);
    if (ImGui::Checkbox(tr("NAVTEX Urgent (A/B/D/L)", "NAVTEX 紧急告警(A/B/D/L)"),
                        &navtex_urgent_alert_)) {
        alert_cfg_changed = true;
    }
    if (alert_cfg_changed) {
        engine::DecodeAlertConfig ac;
        ac.keywords_csv = alert_keywords_buf_;
        ac.navtex_urgent_alert = navtex_urgent_alert_;
        engine_.decodeLogs().setAlertConfig(ac);
    }
    const uint64_t alerts = engine_.decodeLogs().alertCount();
    if (alerts > 0) {
        ImGui::SameLine(0, 10);
        ImGui::TextColored(pal.danger, "%s (%llu): %s",
                           tr("ALERT", "告警"), static_cast<unsigned long long>(alerts),
                           engine_.decodeLogs().lastAlertSummary().c_str());
    }
    const std::string save_st = engine_.decodeLogs().lastSaveStatus();
    if (!save_st.empty()) {
        ImGui::TextColored(pal.text_secondary, "%s", save_st.c_str());
    }

    drawDecoderParameters(current);
    drawDecoderImages(current);

    const std::string& text = engine_.decoders().text();
    ImGui::BeginChild("decoder_text", ImVec2(0, -FLT_MIN), ImGuiChildFlags_Border);
    if (text.empty() && radio_.decoder_text.empty()) {
        ImGui::TextColored(pal.text_muted, "%s",
                           tr("Select a host decoder and start audio capture to decode live signals.",
                              "选择解码器并开启音频采集后，实时解码内容将显示在此处。"));
    } else {
        if (font_mono_ != nullptr) ImGui::PushFont(font_mono_);
        if (!text.empty()) drawDecodeText(text, decoder_highlight_, decoder_auto_scroll_, pal);
        if (!radio_.decoder_text.empty()) {
            ImGui::Separator();
            ImGui::TextColored(pal.text_secondary, "@OPT,decoder_text (%s):", radio_.decoder_mode.c_str());
            drawDecodeText(radio_.decoder_text, decoder_highlight_, decoder_auto_scroll_, pal);
        }
        if (font_mono_ != nullptr) ImGui::PopFont();
    }
    ImGui::EndChild();
}

void DesktopApp::drawMapTab()
{
    const ThemePalette pal = makePalette(ui_light_);
    const engine::RadioMapSnapshot snap = engine_.radioMap().snapshot();

    // Top control strip: Home QTH Maidenhead grid, zoom, Grayline & Grid toggles.
    ImGui::TextColored(pal.text_secondary, "%s", tr("QTH Grid:", "本台网格:"));
    ImGui::SameLine(0, 6);
    ImGui::SetNextItemWidth(82.0f);
    ImGui::InputText("##map_qth", map_qth_buf_, sizeof(map_qth_buf_),
                     ImGuiInputTextFlags_CharsUppercase);
    ImGui::SameLine(0, 4);
    if (ImGui::Button(tr("Set QTH", "设置"))) {
        if (engine_.radioMap().setHomeGrid(map_qth_buf_)) {
            const auto pt = engine_.radioMap().homePoint();
            map_center_lat_ = static_cast<float>(pt.lat);
            map_center_lon_ = static_cast<float>(pt.lon);
        }
    }
    ImGui::SameLine(0, 10);
    if (ImGui::Button("-##mz")) map_zoom_ = std::max(1.0f, map_zoom_ * 0.75f);
    ImGui::SameLine(0, 3);
    if (ImGui::Button("1x##mz")) {
        map_zoom_ = 1.0f;
        map_center_lon_ = 105.0f;
        map_center_lat_ = 25.0f;
    }
    ImGui::SameLine(0, 3);
    if (ImGui::Button("+##mz")) map_zoom_ = std::min(12.0f, map_zoom_ * 1.35f);
    ImGui::SameLine(0, 10);
    ImGui::Checkbox(tr("Grayline", "晨昏线"), &map_show_grayline_);
    ImGui::SameLine(0, 8);
    ImGui::Checkbox(tr("Maidenhead", "网格"), &map_show_grid_);
    ImGui::SameLine(0, 10);
    if (ImGui::Button(tr("Clear Map", "清空轨迹"))) {
        engine_.radioMap().clear();
    }
    ImGui::SameLine(0, 12);
    ImGui::TextDisabled("%s", tr("Offline natural coastlines · DXCC Entity/Region (no political borders)",
                                 "离线纯自然海岸线 · DXCC 实体/地区（不含政治国界）"));

    // Interactive Equirectangular offline map canvas.
    const float canvas_w = std::max(320.0f, ImGui::GetContentRegionAvail().x);
    const float canvas_h = std::clamp(ImGui::GetContentRegionAvail().y * 0.62f, 220.0f, 440.0f);
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 br(origin.x + canvas_w, origin.y + canvas_h);
    ImGui::InvisibleButton("radio_map_canvas", ImVec2(canvas_w, canvas_h));
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();

    if (hovered) {
        const float wheel = ImGui::GetIO().MouseWheel;
        if (wheel > 0.0f) map_zoom_ = std::min(12.0f, map_zoom_ * 1.2f);
        else if (wheel < 0.0f) map_zoom_ = std::max(1.0f, map_zoom_ / 1.2f);
    }
    if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Left)) {
        const ImVec2 delta = ImGui::GetIO().MouseDelta;
        const float span_lon = 360.0f / map_zoom_;
        const float span_lat = 180.0f / map_zoom_;
        map_center_lon_ -= delta.x / canvas_w * span_lon;
        map_center_lat_ += delta.y / canvas_h * span_lat;
        if (map_center_lon_ < -180.0f) map_center_lon_ += 360.0f;
        if (map_center_lon_ > 180.0f) map_center_lon_ -= 360.0f;
        map_center_lat_ = std::clamp(map_center_lat_, -75.0f, 75.0f);
    }

    const float span_lon = 360.0f / map_zoom_;
    const float span_lat = 180.0f / map_zoom_;
    auto project = [&](double lat, double lon) -> ImVec2 {
        double dl = lon - static_cast<double>(map_center_lon_);
        while (dl > 180.0) dl -= 360.0;
        while (dl < -180.0) dl += 360.0;
        const float x = origin.x + static_cast<float>((dl / span_lon + 0.5) * canvas_w);
        const float y = origin.y +
                        static_cast<float>((0.5 - (lat - map_center_lat_) / span_lat) * canvas_h);
        return ImVec2(x, y);
    };

    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(origin, br, true);
    const ImU32 ocean_col = ui_light_ ? IM_COL32(226, 236, 245, 255) : IM_COL32(12, 20, 30, 255);
    const ImU32 grid_col = ui_light_ ? IM_COL32(180, 196, 212, 110) : IM_COL32(42, 62, 82, 120);
    const ImU32 coast_col = ui_light_ ? IM_COL32(55, 86, 110, 235) : IM_COL32(105, 165, 198, 220);
    const ImU32 night_col = ui_light_ ? IM_COL32(22, 34, 54, 48) : IM_COL32(4, 8, 16, 115);
    const ImU32 term_col = IM_COL32(245, 185, 66, 200);
    dl->AddRectFilled(origin, br, ocean_col, 4.0f);

    // Lat/Lon & Maidenhead field graticule (every 20 deg lon / 10 deg lat for Maidenhead fields).
    if (map_show_grid_) {
        for (int lon = -180; lon <= 180; lon += 20) {
            const ImVec2 a = project(85.0, lon);
            const ImVec2 b = project(-85.0, lon);
            if (a.x >= origin.x && a.x <= br.x) {
                dl->AddLine(a, b, grid_col, 1.0f);
            }
        }
        for (int lat = -80; lat <= 80; lat += 10) {
            const ImVec2 a = project(lat, map_center_lon_ - span_lon * 0.49f);
            const ImVec2 b = project(lat, map_center_lon_ + span_lon * 0.49f);
            if (a.y >= origin.y && a.y <= br.y) {
                dl->AddLine(ImVec2(origin.x, a.y), ImVec2(br.x, a.y), grid_col, 1.0f);
            }
        }
    }

    // Real-time Solar Terminator (Grayline).
    if (map_show_grayline_) {
        const int64_t now_sec = std::chrono::duration_cast<std::chrono::seconds>(
                                    std::chrono::system_clock::now().time_since_epoch())
                                    .count();
        const auto term = engine::computeSolarTerminator(now_sec, 72);
        const bool north_night = term.subsolar_lat < 0.0;
        const float night_edge_y = north_night ? origin.y : br.y;
        for (size_t i = 1; i < term.curve.size(); ++i) {
            const ImVec2 p0 = project(term.curve[i - 1].lat, term.curve[i - 1].lon);
            const ImVec2 p1 = project(term.curve[i].lat, term.curve[i].lon);
            if (std::fabs(p1.x - p0.x) < canvas_w * 0.5f) {
                dl->AddQuadFilled(p0, p1, ImVec2(p1.x, night_edge_y), ImVec2(p0.x, night_edge_y),
                                  night_col);
                dl->AddLine(p0, p1, term_col, 1.6f);
            }
        }
    }

    // Pure natural geographic coastlines (continents + Taiwan Island + Hainan Island + major islands).
    for (const auto& feat : engine::naturalCoastlines()) {
        if (feat.count < 2) continue;
        for (size_t i = 1; i < feat.count; ++i) {
            const ImVec2 p0 = project(feat.points[i - 1].lat, feat.points[i - 1].lon);
            const ImVec2 p1 = project(feat.points[i].lat, feat.points[i].lon);
            if (std::fabs(p1.x - p0.x) < canvas_w * 0.45f) {
                dl->AddLine(p0, p1, coast_col, 1.25f);
            }
        }
        if (feat.closed) {
            const ImVec2 p0 = project(feat.points[feat.count - 1].lat, feat.points[feat.count - 1].lon);
            const ImVec2 p1 = project(feat.points[0].lat, feat.points[0].lon);
            if (std::fabs(p1.x - p0.x) < canvas_w * 0.45f) {
                dl->AddLine(p0, p1, coast_col, 1.25f);
            }
        }
    }

    // FT8 / WSPR great-circle arcs + markers.
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const engine::MapContact* hovered_contact = nullptr;
    float best_hover_dist = 14.0f;

    for (const auto& c : snap.contacts) {
        const ImU32 col = c.mode == "WSPR" ? IM_COL32(245, 166, 35, 220)
                        : c.mode == "APRS" ? IM_COL32(52, 211, 153, 230)
                                           : IM_COL32(56, 189, 248, 220);
        if (snap.has_home && (c.mode == "FT8" || c.mode == "WSPR")) {
            const auto chains =
                engine::sampleGreatCirclePath(snap.home.lat, snap.home.lon, c.lat, c.lon, 24);
            for (const auto& ch : chains) {
                for (size_t i = 1; i < ch.size(); ++i) {
                    const ImVec2 p0 = project(ch[i - 1].lat, ch[i - 1].lon);
                    const ImVec2 p1 = project(ch[i].lat, ch[i].lon);
                    if (std::fabs(p1.x - p0.x) < canvas_w * 0.45f) {
                        dl->AddLine(p0, p1, col, 1.3f);
                    }
                }
            }
        }
        const ImVec2 pt = project(c.lat, c.lon);
        dl->AddCircleFilled(pt, 4.0f, col);
        const float md = std::hypot(mouse.x - pt.x, mouse.y - pt.y);
        if (hovered && md < best_hover_dist) {
            best_hover_dist = md;
            hovered_contact = &c;
        }
    }

    // APRS tracks & station markers.
    for (const auto& st : snap.aprs_stations) {
        const ImU32 trk_col = IM_COL32(52, 211, 153, 200);
        for (size_t i = 1; i < st.track.size(); ++i) {
            const ImVec2 p0 = project(st.track[i - 1].lat, st.track[i - 1].lon);
            const ImVec2 p1 = project(st.track[i].lat, st.track[i].lon);
            if (std::fabs(p1.x - p0.x) < canvas_w * 0.45f) {
                dl->AddLine(p0, p1, trk_col, 2.0f);
            }
        }
        const ImVec2 pt = project(st.lat, st.lon);
        dl->AddCircleFilled(pt, 5.0f, trk_col);
        dl->AddText(ImVec2(pt.x + 7.0f, pt.y - 7.0f), trk_col, st.callsign.c_str());
    }

    // Home QTH marker.
    if (snap.has_home) {
        const ImVec2 hp = project(snap.home.lat, snap.home.lon);
        dl->AddCircle(hp, 7.0f, IM_COL32(251, 191, 36, 255), 0, 2.0f);
        dl->AddCircleFilled(hp, 3.0f, IM_COL32(251, 191, 36, 255));
        dl->AddText(ImVec2(hp.x + 9.0f, hp.y - 7.0f), IM_COL32(251, 191, 36, 255),
                    snap.home_grid.c_str());
    }
    dl->AddRect(origin, br, pal.u32_border, 4.0f);
    dl->PopClipRect();

    if (hovered_contact != nullptr) {
        ImGui::BeginTooltip();
        ImGui::Text("%s [%s] %s", hovered_contact->callsign.c_str(),
                    hovered_contact->mode.c_str(), hovered_contact->grid.c_str());
        if (!hovered_contact->dxcc_entity.empty()) {
            ImGui::Text("DXCC Entity / Region: %s", hovered_contact->dxcc_entity.c_str());
        }
        ImGui::Text("%.0f km · %.0f deg · SNR %.1f dB", hovered_contact->distance_km,
                    hovered_contact->bearing_deg, hovered_contact->snr_db);
        ImGui::EndTooltip();
    }

    // Bottom split: Contacts table + APRS Stations / Weather / Messages.
    if (ImGui::BeginTable("map_bottom_split", 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchSame)) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::TextColored(pal.text_secondary, "%s (%zu)",
                           tr("FT8 / WSPR / APRS Contacts", "通联与台站记录"), snap.contacts.size());
        ImGui::BeginChild("map_contacts_list", ImVec2(0, -FLT_MIN), ImGuiChildFlags_Border);
        for (auto it = snap.contacts.rbegin(); it != snap.contacts.rend(); ++it) {
            ImGui::Text("[%s] %-10s %-6s %5.0f km %3.0f°  %s",
                        it->mode.c_str(), it->callsign.c_str(), it->grid.c_str(),
                        it->distance_km, it->bearing_deg, it->dxcc_entity.c_str());
        }
        ImGui::EndChild();

        ImGui::TableSetColumnIndex(1);
        ImGui::TextColored(pal.text_secondary, "%s (%zu / %zu)",
                           tr("APRS Stations / Weather / Messages", "APRS 站点 / 气象 / 消息"),
                           snap.aprs_stations.size(), snap.aprs_messages.size());
        ImGui::BeginChild("map_aprs_list", ImVec2(0, -FLT_MIN), ImGuiChildFlags_Border);
        for (const auto& st : snap.aprs_stations) {
            ImGui::TextColored(pal.good, "%s (%s, %.0f km, %zu pts)",
                               st.callsign.c_str(), st.grid.c_str(), st.distance_km, st.track.size());
            if (st.weather.valid) {
                ImGui::SameLine(0, 8);
                ImGui::Text("WX %.1fC %d%% %.1fhPa",
                            st.weather.has_temp_c ? st.weather.temp_c : 0.0,
                            st.weather.has_humidity ? st.weather.humidity : 0,
                            st.weather.has_pressure_hpa ? st.weather.pressure_hpa : 0.0);
            }
        }
        if (!snap.aprs_messages.empty()) {
            ImGui::Separator();
            for (auto it = snap.aprs_messages.rbegin(); it != snap.aprs_messages.rend(); ++it) {
                ImGui::TextWrapped("%s -> %s: %s", it->from.c_str(), it->to.c_str(),
                                   it->text.c_str());
            }
        }
        ImGui::EndChild();
        ImGui::EndTable();
    }
}

void DesktopApp::drawRdsTab()
{
    const ThemePalette pal = makePalette(ui_light_);
    const bool read_only = radio_.auth_role == engine::AuthRole::Guest;

    ImGui::TextColored(pal.text_secondary, "%s", tr("SIGNAL LEVEL HISTORY", "信号电平趋势"));
    drawLevelLine(signal_history_, -10.0f, 80.0f,
                  tr("Waiting for tuner signal telemetry", "等待调谐器信号遥测"), 110.0f,
                  pal.u32_good);

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (font_mono_ != nullptr) ImGui::PushFont(font_mono_);
    if (radio_.rds.pi >= 0) {
        ImGui::Text("PI: %04X    PTY: %d (%s)", radio_.rds.pi, radio_.rds.pty,
                    radio_.rds.pty_label.c_str());
    } else {
        ImGui::TextColored(pal.text_secondary, "PI: ----    PTY: --");
    }
    if (radio_.rds.ecc > 0) {
        ImGui::SameLine(0, 16);
        ImGui::TextColored(pal.accent, "ECC: %02X (%s)", radio_.rds.ecc,
                           radio_.rds.ecc_entity.c_str());
    }
    ImGui::Text("PS: %s", radio_.rds.ps.empty() ? "--------" : radio_.rds.ps.c_str());
    ImGui::TextWrapped("RT: %s", radio_.rds.rt.empty() ? "--" : radio_.rds.rt.c_str());
    if (!radio_.rds.rtplus_title.empty() || !radio_.rds.rtplus_artist.empty() ||
        !radio_.rds.rtplus_station.empty() || !radio_.rds.rtplus_programme.empty()) {
        ImGui::TextColored(pal.good, "RT+  %s%s%s%s%s%s%s",
                           radio_.rds.rtplus_artist.empty() ? "" : "Artist: ",
                           radio_.rds.rtplus_artist.c_str(),
                           (!radio_.rds.rtplus_artist.empty() && !radio_.rds.rtplus_title.empty()) ? "  |  " : "",
                           radio_.rds.rtplus_title.empty() ? "" : "Title: ",
                           radio_.rds.rtplus_title.c_str(),
                           radio_.rds.rtplus_programme.empty() ? "" : "  |  Prog: ",
                           radio_.rds.rtplus_programme.c_str());
        if (!radio_.rds.rtplus_station.empty()) {
            ImGui::TextColored(pal.text_secondary, "RT+ Station: %s",
                               radio_.rds.rtplus_station.c_str());
        }
    }
    if (radio_.rds.ct_valid) {
        ImGui::TextColored(pal.accent, "CT: %s  (%s)", radio_.rds.ct_local.c_str(),
                           radio_.rds.ct_utc.c_str());
    }
    ImGui::TextColored(pal.text_secondary, "TP:%s  TA:%s  MS:%s",
                       radio_.rds.tp ? "ON" : "OFF", radio_.rds.ta ? "ON" : "OFF",
                       radio_.rds.ms ? "MUSIC" : "SPEECH");
    if (font_mono_ != nullptr) ImGui::PopFont();

    if (!radio_.rds.af.empty()) {
        ImGui::Spacing();
        ImGui::TextColored(pal.text_secondary, "%s",
                           tr("Alternative Frequencies (click to tune):",
                              "AF 备选频率（点击直接调谐）："));
        ImGui::BeginDisabled(read_only);
        for (size_t i = 0; i < radio_.rds.af.size(); ++i) {
            const uint8_t code = radio_.rds.af[i];
            const int khz = protocol::RdsDecoder::afToFreqKhz(code);
            char label[24];
            if (khz > 0) std::snprintf(label, sizeof(label), "%.1f MHz", static_cast<double>(khz) / 1000.0);
            else std::snprintf(label, sizeof(label), "AF%u", static_cast<unsigned>(code));
            if (i > 0 && i % 8 != 0) ImGui::SameLine(0, 4);
            ImGui::PushID(static_cast<int>(code));
            if (ImGui::SmallButton(label) && khz > 0) {
                if (radio_.band != protocol::Band::FM) engine_.radio().setBandSmart(protocol::Band::FM);
                engine_.radio().tuneSmartKhz(static_cast<uint32_t>(khz));
                freq_khz_ = khz;
                last_snapshot_freq_ = khz;
            }
            ImGui::PopID();
        }
        ImGui::EndDisabled();
    }

    ImGui::Spacing();
    ImGui::TextColored(pal.text_secondary, "%s", tr("RDS HISTORY", "RDS 变更历史"));
    ImGui::BeginChild("rds_hist", ImVec2(0, -FLT_MIN), ImGuiChildFlags_Border);
    if (radio_.rds.history.empty()) {
        ImGui::TextColored(pal.text_muted, "%s", tr("No RDS events yet.", "暂无 RDS 记录。"));
    } else {
        if (font_mono_ != nullptr) ImGui::PushFont(font_mono_);
        for (const auto& line : radio_.rds.history) {
            ImGui::TextUnformatted(line.c_str());
        }
        ImGui::SetScrollHereY(1.0f);
        if (font_mono_ != nullptr) ImGui::PopFont();
    }
    ImGui::EndChild();
}

void DesktopApp::drawAdvancedTab()
{
    const ThemePalette pal = makePalette(ui_light_);
    const bool read_only = radio_.auth_role == engine::AuthRole::Guest;
    const bool is_tcp = radio_.transport_kind == engine::TransportKind::XdrTcp;
    auto& radio = engine_.radio();

    const bool is_ext = (radio_.protocol_mode == protocol::ProtocolMode::Extended);
    const bool is_std_xdr = (radio_.protocol_mode == protocol::ProtocolMode::StandardXdr);

    if (is_tcp) {
        ImGui::TextColored(pal.warn, "%s",
                           tr("XDR TCP mode active: LOCAL_ADMIN commands (@DIAG / @SYS) are unavailable on TCP.",
                              "当前为 XDR TCP 模式：仅开放调谐器核心指令，LOCAL_ADMIN 指令（@DIAG / @SYS）自动禁用。"));
        ImGui::Separator();
    } else if (is_std_xdr) {
        ImGui::TextColored(pal.warn, "%s",
                           tr("Standard XDR mode active: Extended @ commands are disabled (using W/F and T fallback).",
                              "当前为标准 XDR 兼容模式：@ 扩展指令已禁用（回退至 W/F 与 T）。"));
        ImGui::Separator();
    }

    if (radio_.has_capabilities) {
        ImGui::TextWrapped("Firmware %s | Chip %d (%s) | Proto v%d | FMSI:%s | Paths:%s | sig_bw:%s",
                           radio_.firmware_version.c_str(), radio_.chip_version,
                           radio_.chip_model.c_str(), radio_.cap_proto_version,
                           radio_.cap_fmsi_unlocked ? "unlocked" : (radio_.cap_fmsi ? "locked" : "no"),
                           radio_.cap_sig_paths.empty() ? "af" : radio_.cap_sig_paths.c_str(),
                           radio_.cap_sig_bw.empty() ? "-" : radio_.cap_sig_bw.c_str());
        ImGui::Separator();
    }

    ImGui::BeginDisabled(read_only);
    if (ImGui::CollapsingHeader(tr("Layer B / @ Extension & Diagnostics", "Layer B / @ 扩展与诊断"),
                                ImGuiTreeNodeFlags_DefaultOpen)) {
        auto extDisabledTooltip = [&]() {
            if (is_std_xdr && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
                ImGui::SetTooltip("%s",
                                  tr("Requires Extended @CAP firmware (Standard XDR mode active)",
                                     "需要支持 @CAP 扩展协议的固件（当前为标准 XDR 模式）"));
            }
        };
        auto pickMaxSigBw = [&]() -> std::optional<int> {
            if (radio_.cap_sig_bw_options.empty()) {
                return std::nullopt;
            }
            return *std::max_element(radio_.cap_sig_bw_options.begin(),
                                     radio_.cap_sig_bw_options.end());
        };
        auto pickDiscProfile = [&]() -> protocol::DiscProfile {
            std::optional<protocol::DiscProfile> first_valid;
            for (const std::string& tok : radio_.cap_disc_profiles) {
                protocol::DiscProfile parsed = protocol::DiscProfile::Off;
                if (protocol::parseDiscProfile(tok, &parsed) &&
                    parsed != protocol::DiscProfile::Off &&
                    parsed != protocol::DiscProfile::Auto) {
                    if (!first_valid.has_value()) first_valid = parsed;
                    if (parsed == protocol::DiscProfile::Fm28) {
                        return protocol::DiscProfile::Fm28;
                    }
                }
            }
            return first_valid.value_or(protocol::DiscProfile::Fm28);
        };
        const protocol::DiscProfile default_disc_prof = pickDiscProfile();
        const std::string disc_btn_label =
            std::string("@SIG,disc,") + protocol::discProfileName(default_disc_prof);

        ImGui::BeginDisabled(!is_ext);
        ImGui::SetNextItemWidth(100);
        ImGui::InputInt("@BW Hz", &ext_bw_hz_, 100, 1000);
        extDisabledTooltip();
        ImGui::SameLine(0, 6);
        if (ImGui::Button("Set @BW") && ext_bw_hz_ >= 0) {
            radio.setExtBandwidth(static_cast<uint32_t>(ext_bw_hz_));
        }
        extDisabledTooltip();

        ImGui::SameLine(0, 16);
        if (ImGui::Button("@SIG,off")) {
            radio.enterSigOff();
        }
        extDisabledTooltip();
        ImGui::SameLine(0, 4);
        ImGui::BeginDisabled(!radio_.cap_disc_supported);
        if (ImGui::Button(disc_btn_label.c_str())) {
            radio.enterSigDisc(default_disc_prof);
        }
        extDisabledTooltip();
        ImGui::EndDisabled();
        ImGui::SameLine(0, 4);
        ImGui::BeginDisabled(!radio_.cap_iq_lowif12);
        if (ImGui::Button("@SIG,if")) {
            radio.enterSigIf(pickMaxSigBw());
        }
        extDisabledTooltip();
        ImGui::EndDisabled();
        ImGui::SameLine(0, 4);
        ImGui::BeginDisabled(!radio_.cap_iq_complex_supported || radio_.cap_iq_modes_list.empty());
        if (ImGui::Button("@SIG,iq")) {
            const std::string sub =
                radio_.cap_iq_modes_list.empty() ? "zero_if" : radio_.cap_iq_modes_list.front();
            radio.enterSigIq(sub, pickMaxSigBw());
        }
        extDisabledTooltip();
        ImGui::EndDisabled();

        if (ImGui::Checkbox(tr("No mute while tuning", "调谐时不静音"), &no_mute_tuning_)) {
            radio.setExtMuteTune(no_mute_tuning_);
        }
        extDisabledTooltip();
        ImGui::SameLine(0, 12);
        if (ImGui::Checkbox("SSB AGC fast", &ssb_agc_fast_)) {
            radio.setSsbAgcSmart(ssb_agc_fast_);
        }
        extDisabledTooltip();
        ImGui::SameLine(0, 12);
        ImGui::BeginDisabled(!radio_.cap_fmsi);
        if (ImGui::Checkbox("FMSI", &fmsi_enabled_)) {
            radio.setExtFmsi(fmsi_enabled_);
        }
        extDisabledTooltip();
        ImGui::EndDisabled();
        ImGui::EndDisabled();

        ImGui::SameLine(0, 12);
        if (ImGui::Checkbox(tr("Auto squelch", "自动静噪"), &auto_squelch_)) {
            radio.setAutoSquelch(auto_squelch_);
        }
        ImGui::SameLine(0, 12);
        if (ImGui::Checkbox("DX scan", &dx_scan_)) {
            radio.setDxScan(dx_scan_);
        }

        ImGui::BeginDisabled(!is_ext);
        const char* sam_side_items[] = {"SAM both", "SAM USB", "SAM LSB"};
        ImGui::SetNextItemWidth(120);
        if (ImGui::Combo("##sam_side", &sam_side_, sam_side_items, 3)) {
            radio.setExtSamSide(sam_side_);
        }
        extDisabledTooltip();
        ImGui::SameLine(0, 8);
        ImGui::BeginDisabled(!radio_.cap_polar);
        const char* polar_items[] = {"Polar off", "Polar stereo", "Polar mono"};
        ImGui::SetNextItemWidth(120);
        if (ImGui::Combo("##polar", &polar_mode_, polar_items, 3)) {
            radio.setExtPolar(polar_mode_);
        }
        extDisabledTooltip();
        ImGui::EndDisabled();
        ImGui::SameLine(0, 8);
        if (ImGui::Button("@INFO")) {
            radio.requestInfo();
        }
        extDisabledTooltip();
        ImGui::SameLine(0, 4);
        ImGui::BeginDisabled(is_tcp);
        if (ImGui::Button("@DIAG")) {
            radio.requestDiag();
        }
        extDisabledTooltip();
        ImGui::EndDisabled();
        ImGui::EndDisabled();
        if (!radio_.last_diag.empty()) {
            ImGui::TextWrapped("DIAG: %s", radio_.last_diag.c_str());
        }
    }
    ImGui::EndDisabled();

    ImGui::Spacing();
    // Offline callsign / DXCC lookup.
    ImGui::SetNextItemWidth(140.0f);
    ImGui::InputTextWithHint("##call_q", tr("Callsign (e.g. BA1AA)", "呼号查询（如 BA1AA）"),
                             call_query_, sizeof(call_query_));
    ImGui::SameLine(0, 6);
    if (ImGui::Button(tr("Lookup DXCC", "查询呼号"))) {
        engine::CallsignInfo info;
        if (engine::lookupCallsign(call_query_, &info)) {
            call_result_ = info.call + " | " + info.text + " (" + info.matched + ")";
        } else {
            call_result_ = tr("No prefix match", "未匹配到 DXCC 前缀");
        }
    }
    if (!call_result_.empty()) {
        ImGui::SameLine(0, 10);
        ImGui::TextColored(pal.good, "%s", call_result_.c_str());
    }

    ImGui::Spacing();
    ImGui::TextColored(pal.text_secondary, "%s", tr("PROTOCOL LOG (PASSWORDS REDACTED)",
                                                    "协议诊断日志（密码与认证哈希已脱敏）"));
    ImGui::SameLine(0, 12);
    if (ImGui::SmallButton(tr("Clear Log", "清空日志"))) {
        engine_.radio().clearLogs();
    }
    ImGui::BeginChild("log_child", ImVec2(0, -FLT_MIN), ImGuiChildFlags_Border);
    if (font_mono_ != nullptr) ImGui::PushFont(font_mono_);
    auto logs = engine_.radio().logs();
    const size_t start = logs.size() > 250 ? logs.size() - 250 : 0;
    for (size_t i = start; i < logs.size(); ++i) {
        const auto& entry = logs[i];
        ImVec4 color = pal.text_secondary;
        const char* prefix = "SYS ";
        switch (entry.kind) {
        case engine::LogEntry::Kind::Tx: color = pal.accent; prefix = "TX  "; break;
        case engine::LogEntry::Kind::Rx: color = pal.good; prefix = "RX  "; break;
        case engine::LogEntry::Kind::Error: color = pal.danger; prefix = "ERR "; break;
        case engine::LogEntry::Kind::System:
        default: color = pal.text_secondary; prefix = "SYS "; break;
        }
        ImGui::TextColored(color, "%s%s", prefix, entry.text.c_str());
    }
    ImGui::SetScrollHereY(1.0f);
    if (font_mono_ != nullptr) ImGui::PopFont();
    ImGui::EndChild();
}

void DesktopApp::drawServerManagerModal()
{
    const ThemePalette pal = makePalette(ui_light_);
    if (server_modal_open_requested_) {
        ImGui::OpenPopup("XDR TCP Server Manager");
        server_modal_open_requested_ = false;
    }

    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f),
                            ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(720.0f * ui_scale_, 460.0f * ui_scale_), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("XDR TCP Server Manager", nullptr, 0)) {
        return;
    }

    ImGui::TextColored(pal.text_secondary, "%s",
                       tr("Manage remote TEF6686 / xdrd XDR-GTK TCP servers (SHA-1 auth, auto-reconnect).",
                          "管理远程 TEF6686 / xdrd XDR TCP 服务器（支持 SHA-1 认证、访客只读与断线重连）。"));
    ImGui::Separator();

    if (ImGui::BeginTable("srv_mgr_cols", 2, ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupColumn("list", ImGuiTableColumnFlags_WidthFixed, 290.0f * ui_scale_);
        ImGui::TableSetupColumn("form", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableNextRow();

        // Left: Saved servers list.
        ImGui::TableSetColumnIndex(0);
        if (ImGui::Button(tr("+ New Server", "+ 新增服务器"), ImVec2(-FLT_MIN, 0))) {
            editing_server_id_.clear();
            srv_edit_name_[0] = '\0';
            srv_edit_host_[0] = '\0';
            srv_edit_port_ = 7373;
            srv_edit_password_[0] = '\0';
            srv_edit_guest_ = false;
            srv_edit_auto_reconnect_ = true;
            srv_edit_note_[0] = '\0';
            srv_edit_audio_mode_ = 0;
            srv_edit_audio_url_[0] = '\0';
            srv_edit_rtp_port_ = 5004;
        }
        ImGui::BeginChild("srv_list", ImVec2(0, 310.0f * ui_scale_), ImGuiChildFlags_Border);
        const auto& profiles = server_profiles_.profiles();
        std::string delete_id;
        for (int i = 0; i < static_cast<int>(profiles.size()); ++i) {
            const auto& p = profiles[static_cast<size_t>(i)];
            ImGui::PushID(p.id.c_str());
            const bool is_sel = (editing_server_id_ == p.id);
            if (ImGui::Selectable(p.name.c_str(), is_sel)) {
                editing_server_id_ = p.id;
                std::snprintf(srv_edit_name_, sizeof(srv_edit_name_), "%s", p.name.c_str());
                std::snprintf(srv_edit_host_, sizeof(srv_edit_host_), "%s", p.host.c_str());
                srv_edit_port_ = p.port;
                std::snprintf(srv_edit_password_, sizeof(srv_edit_password_), "%s",
                              p.password.c_str());
                srv_edit_guest_ = p.guest_only;
                srv_edit_auto_reconnect_ = p.auto_reconnect;
                std::snprintf(srv_edit_note_, sizeof(srv_edit_note_), "%s", p.note.c_str());
                audio::NetAudioMode parsed_mode = audio::NetAudioMode::None;
                (void)audio::parseNetAudioMode(p.audio_mode, &parsed_mode);
                srv_edit_audio_mode_ = static_cast<int>(parsed_mode);
                std::snprintf(srv_edit_audio_url_, sizeof(srv_edit_audio_url_), "%s",
                              p.audio_stream_url.c_str());
                srv_edit_rtp_port_ = p.rtp_port > 0 ? p.rtp_port : 5004;
            }
            if (font_label_ != nullptr) ImGui::PushFont(font_label_);
            ImGui::TextColored(pal.text_secondary, "  %s:%u %s%s", p.host.c_str(),
                               static_cast<unsigned>(p.port),
                               p.guest_only ? "[Guest] " : "",
                               p.last_rtt_ms >= 0 ? (std::to_string(p.last_rtt_ms) + "ms").c_str()
                                                  : "");
            if (font_label_ != nullptr) ImGui::PopFont();
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Connect", "连接"))) {
                conn_mode_ = 1;
                selected_server_index_ = i;
                saveUiPrefs();
                connectServerProfile(p);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine();
            if (ImGui::SmallButton(tr("Del", "删除"))) {
                delete_id = p.id;
            }
            ImGui::Separator();
            ImGui::PopID();
        }
        if (profiles.empty()) {
            ImGui::TextColored(pal.text_muted, "%s",
                               tr("No saved servers yet.\nFill the form on the right to add one.",
                                  "暂无已保存服务器。\n请在右侧填写地址并保存。"));
        }
        if (!delete_id.empty()) {
            server_profiles_.removeProfile(delete_id);
            if (editing_server_id_ == delete_id) editing_server_id_.clear();
            saveServerProfiles();
        }
        ImGui::EndChild();

        if (ImGui::Button(tr("Export (no passwords)", "安全导出（去密码）"), ImVec2(-FLT_MIN, 0))) {
            if (server_profiles_.save("tefdeck-servers-export.json", false)) {
                status_message_ = tr("Exported tefdeck-servers-export.json (passwords stripped)",
                                     "已导出 tefdeck-servers-export.json（已剥离密码）");
            }
        }

        // Right: Edit / Add Form.
        ImGui::TableSetColumnIndex(1);
        ImGui::TextColored(pal.text_secondary, "%s",
                           editing_server_id_.empty()
                               ? tr("NEW SERVER PROFILE", "新增服务器配置")
                               : tr("EDIT SERVER PROFILE", "编辑服务器配置"));
        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##srv_name", tr("Display name (e.g. Balcony TEF)", "显示名称（如 阳台 TEF6686）"),
                                 srv_edit_name_, sizeof(srv_edit_name_));
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 86.0f);
        ImGui::InputTextWithHint("##srv_host", tr("Host / IP (or host:port)", "主机 / IP（支持直接粘贴 host:port）"),
                                 srv_edit_host_, sizeof(srv_edit_host_));
        ImGui::SameLine(0, 6);
        ImGui::SetNextItemWidth(80.0f);
        ImGui::InputInt("##srv_port", &srv_edit_port_, 0, 0);
        srv_edit_port_ = std::clamp(srv_edit_port_, 1, 65535);

        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 68.0f);
        ImGui::InputTextWithHint("##srv_pw", tr("Password (SHA-1 auth)", "连接密码（SHA-1 认证）"),
                                 srv_edit_password_, sizeof(srv_edit_password_),
                                 srv_edit_show_pw_ ? 0 : ImGuiInputTextFlags_Password);
        ImGui::SameLine(0, 6);
        if (ImGui::Button(srv_edit_show_pw_ ? tr("Hide", "隐藏") : tr("Show", "显示"),
                          ImVec2(62.0f, 0))) {
            srv_edit_show_pw_ = !srv_edit_show_pw_;
        }

        ImGui::Checkbox(tr("Guest read-only mode (xdrd a1)", "访客只读模式（xdrd a1）"),
                        &srv_edit_guest_);
        ImGui::Checkbox(tr("Auto-reconnect with exponential backoff", "断线自动重连（指数退避）"),
                        &srv_edit_auto_reconnect_);

        ImGui::SetNextItemWidth(-FLT_MIN);
        ImGui::InputTextWithHint("##srv_note", tr("Note / Antenna location (optional)", "备注 / 天线位置（可选）"),
                                 srv_edit_note_, sizeof(srv_edit_note_));
        static const char* const kSrvAudioModes[] = {"Audio: None", "Audio: HTTP Pull", "Audio: RTP Push",
                                                     "Audio: WebSocket Pull"};
        srv_edit_audio_mode_ = std::clamp(srv_edit_audio_mode_, 0, 3);
        ImGui::SetNextItemWidth(155.0f);
        ImGui::Combo("##srv_audio_mode", &srv_edit_audio_mode_, kSrvAudioModes, 4);
        if (srv_edit_audio_mode_ == 1 || srv_edit_audio_mode_ == 3) {
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##srv_audio",
                                     srv_edit_audio_mode_ == 3
                                         ? tr("WebSocket audio URL (blank -> ws://<host>/ws/audio; ?fmt=pcm for PCM)",
                                              "WebSocket 音频 URL（留空默认 ws://<host>/ws/audio；PCM 加 ?fmt=pcm）")
                                         : tr("HTTP audio URL (blank -> http://<host>/audio)",
                                              "HTTP 音频流 URL（留空默认 http://<host>/audio）"),
                                     srv_edit_audio_url_, sizeof(srv_edit_audio_url_));
        } else if (srv_edit_audio_mode_ == 2) {
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(92.0f);
            ImGui::InputInt("RTP UDP##srv_rtp", &srv_edit_rtp_port_, 0, 0);
            srv_edit_rtp_port_ = std::clamp(srv_edit_rtp_port_, 1, 65535);
        }

        ImGui::Spacing();
        auto buildProfile = [&]() -> engine::ServerProfile {
            engine::ServerProfile p;
            p.id = editing_server_id_;
            p.name = srv_edit_name_;
            p.host = srv_edit_host_;
            p.port = static_cast<uint16_t>(srv_edit_port_);
            p.password = srv_edit_password_;
            p.guest_only = srv_edit_guest_;
            p.auto_reconnect = srv_edit_auto_reconnect_;
            p.note = srv_edit_note_;
            p.audio_mode = audio::netAudioModeName(
                static_cast<audio::NetAudioMode>(std::clamp(srv_edit_audio_mode_, 0, 3)));
            p.audio_stream_url = srv_edit_audio_url_;
            p.rtp_port = static_cast<uint16_t>(std::clamp(srv_edit_rtp_port_, 1, 65535));
            return p;
        };

        if (primaryButton(tr("Save & Connect", "保存并连接"), pal)) {
            engine::ServerProfile p = buildProfile();
            std::string saved_id = p.id;
            bool ok = false;
            if (p.id.empty()) {
                ok = server_profiles_.addProfile(p, &saved_id);
            } else {
                ok = server_profiles_.updateProfile(p);
            }
            if (ok) {
                saveServerProfiles();
                if (const auto* saved = server_profiles_.findProfile(saved_id)) {
                    conn_mode_ = 1;
                    saveUiPrefs();
                    connectServerProfile(*saved);
                    ImGui::CloseCurrentPopup();
                }
            } else {
                status_message_ = tr("Please enter a valid host/IP", "请输入有效的主机或 IP 地址");
            }
        }
        ImGui::SameLine(0, 8);
        if (ImGui::Button(tr("Save Only", "仅保存"))) {
            engine::ServerProfile p = buildProfile();
            std::string saved_id = p.id;
            bool ok = p.id.empty() ? server_profiles_.addProfile(p, &saved_id)
                                   : server_profiles_.updateProfile(p);
            if (ok) {
                editing_server_id_ = saved_id;
                saveServerProfiles();
            }
        }
        ImGui::SameLine(0, 8);
        if (ImGui::Button(tr("Close", "关闭"))) {
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndTable();
    }

    ImGui::EndPopup();
}

void DesktopApp::drawUpdateBanner()
{
    bool show = false;
    engine::ReleaseInfo rel;
    {
        std::lock_guard<std::mutex> lock(update_state_->mutex);
        show = update_state_->available && !update_state_->banner_dismissed;
        rel = update_state_->release;
    }
    if (!show) {
        return;
    }
    const ThemePalette pal = makePalette(ui_light_);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pal.accent_soft);
    ImGui::PushStyleColor(ImGuiCol_Border, pal.accent);
    ImGui::BeginChild("update_banner", ImVec2(0, ImGui::GetFrameHeight() + 10.0f),
                      ImGuiChildFlags_Border, ImGuiWindowFlags_NoScrollbar);
    ImGui::AlignTextToFramePadding();
    ImGui::TextColored(pal.accent, "%s %s",
                       tr("New version available:", "发现新版本："), rel.tag.c_str());
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Download Update", "下载更新"))) {
        openReleaseUrl(rel.download_url.empty() ? rel.html_url : rel.download_url);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton(tr("Skip This Version", "跳过此版本"))) {
        update_prefs_.skipped_version = rel.version;
        saveUiPrefs();
        std::lock_guard<std::mutex> lock(update_state_->mutex);
        update_state_->banner_dismissed = true;
        update_state_->available = false;
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("x##dismiss_upd")) {
        std::lock_guard<std::mutex> lock(update_state_->mutex);
        update_state_->banner_dismissed = true;
    }
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
}

void DesktopApp::drawDataPlaneModal()
{
    const ThemePalette pal = makePalette(ui_light_);
    if (data_plane_modal_open_requested_) {
        requestAudioDevicesRefresh();
        ImGui::OpenPopup("Data Plane & Scenes");
        data_plane_modal_open_requested_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(660.0f * ui_scale_, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Data Plane & Scenes", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::TextColored(pal.accent, "%s",
                           tr("Data Plane & Scene Templates", "数据面与场景中心"));
        ImGui::TextColored(
            pal.text_secondary, "%s",
            tr("Control Plane (USB/TCP/Audio-Only) and Data Plane (Audio Transport + Signal Mode) are independent and freely combinable.",
               "控制面（USB / TCP / 纯音频）与数据面（音频通路 + 信号形态）相互独立，可自由混搭。"));
        ImGui::Separator();

        // 1. Four One-Click Scene Template Cards (2x2 grid).
        ImGui::Text("%s", tr("Quick Scene Templates", "一键场景模板"));
        struct SceneCard {
            const char* title_en;
            const char* title_zh;
            const char* desc_en;
            const char* desc_zh;
            const char* tag_en;
            const char* tag_zh;
        };
        static const SceneCard kScenes[4] = {
            {"USB IQ (48 kHz)", "USB 连续 IQ（48 kHz）",
             "USB CDC control + continuous 48 kHz IQ input.",
             "一根 USB 线同时走串口控制与 48 kHz 连续 IQ 输入。",
             "USB + IQ", "USB + 连续 IQ"},
            {"Remote Station (TCP + Net Audio)", "远程接收站（TCP + 网络音频）",
             "XDR-GTK TCP control + HTTP Pull or RTP Push audio.",
             "XDR TCP 远程控台 + HTTP / RTP 伴随网络音频。",
             "TCP + RTP/HTTP", "远程网络"},
            {"Analog + 3.5 mm Cable (DP-666)", "模拟机 + 3.5mm 音频线",
             "USB/Serial tuner control + sound card Line-In.",
             "适配 DP-666 等常规机型，串口控制配 3.5mm 音频线。",
             "USB + Line-In", "DP-666 / 模拟机"},
            {"Audio-Only / External Radio", "纯音频 / 外置电台解码",
             "No serial/TCP required; feed any SSB/VHF radio via sound card.",
             "免串口直连声卡，外接 SSB/短波/VHF 电台直接瀑布与解码。",
             "Sound Card Only", "免串口解码"},
        };

        const float card_gap = 8.0f;
        const float card_w = (ImGui::GetContentRegionAvail().x - card_gap) * 0.5f;
        const float card_h = 74.0f * ui_scale_;
        for (int i = 0; i < 4; ++i) {
            if (i % 2 == 1) {
                ImGui::SameLine(0, card_gap);
            }
            ImGui::PushID(i + 100);
            ImGui::BeginChild("scene_card", ImVec2(card_w, card_h), ImGuiChildFlags_Border,
                              ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
            ImGui::TextColored(pal.accent, "%s",
                               ui_chinese_ ? kScenes[i].title_zh : kScenes[i].title_en);
            ImGui::TextWrapped("%s", ui_chinese_ ? kScenes[i].desc_zh : kScenes[i].desc_en);
            if (ImGui::SmallButton(tr("Apply Scene", "一键应用"))) {
                applySceneTemplate(i);
                ImGui::CloseCurrentPopup();
            }
            ImGui::SameLine(0, 8);
            ImGui::TextColored(pal.text_muted, "%s",
                               ui_chinese_ ? kScenes[i].tag_zh : kScenes[i].tag_en);
            ImGui::EndChild();
            ImGui::PopID();
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 2. Audio Transport Source.
        ImGui::Text("%s", tr("Audio Transport Source", "音频传输通路"));
        const auto audio_snap = engine_.audio().snapshot();
        const auto na_stat = engine_.netAudio().status();
        if (segmentButton(tr("Local Sound Card / USB Audio", "本机声卡 / USB 音频"),
                          net_audio_mode_idx_ == 0, pal)) {
            net_audio_mode_idx_ = 0;
            if (na_stat.running) {
                engine_.requestStopNetAudio();
                enqueueConnTask([this]() { engine_.stopNetAudio(); });
            }
        }
        ImGui::SameLine(0, 4);
        if (segmentButton(tr("HTTP Pull", "HTTP 拉流"), net_audio_mode_idx_ == 1, pal)) {
            net_audio_mode_idx_ = 1;
        }
        ImGui::SameLine(0, 4);
        if (segmentButton(tr("RTP Push", "RTP 推流"), net_audio_mode_idx_ == 2, pal)) {
            net_audio_mode_idx_ = 2;
        }
        ImGui::SameLine(0, 4);
        if (segmentButton(tr("WebSocket", "WebSocket 拉流"), net_audio_mode_idx_ == 3, pal)) {
            net_audio_mode_idx_ = 3;
        }

        if (net_audio_mode_idx_ == 0) {
            if (!inputs_.empty()) {
                ImGui::SetNextItemWidth(250.0f * ui_scale_);
                if (ImGui::Combo(tr("Input", "输入设备"), &input_index_, [](void* data, int idx) {
                        auto* list = static_cast<std::vector<audio::AudioDeviceInfo>*>(data);
                        return idx >= 0 && idx < static_cast<int>(list->size())
                                   ? (*list)[static_cast<size_t>(idx)].name.c_str()
                                   : "";
                    }, &inputs_, static_cast<int>(inputs_.size()))) {
                    audio_prefs_.input_id = inputs_[static_cast<size_t>(input_index_)].id;
                    persistAudioPrefs();
                }
            }
            if (!outputs_.empty()) {
                ImGui::SetNextItemWidth(250.0f * ui_scale_);
                if (ImGui::Combo(tr("Output", "监听输出"), &output_index_, [](void* data, int idx) {
                        auto* list = static_cast<std::vector<audio::AudioDeviceInfo>*>(data);
                        return idx >= 0 && idx < static_cast<int>(list->size())
                                   ? (*list)[static_cast<size_t>(idx)].name.c_str()
                                   : "";
                    }, &outputs_, static_cast<int>(outputs_.size()))) {
                    audio_prefs_.output_id = outputs_[static_cast<size_t>(output_index_)].id;
                    persistAudioPrefs();
                }
            }
            if (!audio_snap.running || na_stat.running) {
                if (primaryButton(tr("Start Local Audio", "开启本地音频采集"), pal)) {
                    const std::string in_id =
                        inputs_.empty() ? "" : inputs_[static_cast<size_t>(input_index_)].id;
                    const std::string out_id =
                        outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
                    audio_prefs_.input_id = in_id;
                    audio_prefs_.output_id = out_id;
                    persistAudioPrefs();
                    if (!engine_.startAudio(in_id, out_id)) {
                        audio_error_ = engine_.audio().lastError();
                    } else {
                        audio_error_.clear();
                    }
                }
            } else {
                if (ImGui::Button(tr("Stop Audio (Control Only)", "停止音频 (切回仅控台)"))) {
                    engine_.stopAudio();
                }
            }
        } else {
            if (net_audio_mode_idx_ == 1 || net_audio_mode_idx_ == 3) {
                ImGui::SetNextItemWidth(320.0f * ui_scale_);
                ImGui::InputTextWithHint(tr("Stream URL", "音频流地址"),
                                         net_audio_mode_idx_ == 3 ? "ws://192.168.1.50/ws/audio"
                                                                   : "http://192.168.1.50/audio",
                                         net_audio_url_buf_, sizeof(net_audio_url_buf_));
            } else {
                ImGui::SetNextItemWidth(120.0f * ui_scale_);
                ImGui::InputInt(tr("UDP Port", "UDP 端口"), &net_audio_rtp_port_, 1, 10);
                net_audio_rtp_port_ = std::clamp(net_audio_rtp_port_, 1, 65535);
            }
            if (!na_stat.running) {
                if (primaryButton(tr("Start Network Audio", "开启网络音频"), pal)) {
                    audio::NetAudioConfig cfg;
                    cfg.mode = static_cast<audio::NetAudioMode>(net_audio_mode_idx_);
                    cfg.http_url = net_audio_url_buf_;
                    // 连续 IQ（48 kHz）软解需无损 PCM：WS 源自动补 ?fmt=pcm，避免 ADPCM 有损压缩。
                    if (cfg.mode == audio::NetAudioMode::WsPull &&
                        signal_mode_ == engine::SignalMode::Iq40k &&
                        cfg.http_url.find("fmt=pcm") == std::string::npos &&
                        !cfg.http_url.empty()) {
                        cfg.http_url += (cfg.http_url.find('?') == std::string::npos) ? "?fmt=pcm"
                                                                                     : "&fmt=pcm";
                    }
                    cfg.password = active_tcp_password_;
                    cfg.rtp_port = static_cast<uint16_t>(net_audio_rtp_port_);
                    const std::string out_id =
                        outputs_.empty() ? "" : outputs_[static_cast<size_t>(output_index_)].id;
                    audio_error_.clear();
                    engine_.requestStopNetAudio();
                    enqueueConnTask([this, cfg, out_id]() {
                        (void)engine_.startNetAudio(cfg, out_id);
                    });
                }
            } else {
                if (ImGui::Button(tr("Stop Network Audio", "停止网络音频"))) {
                    engine_.requestStopNetAudio();
                    enqueueConnTask([this]() { engine_.stopNetAudio(); });
                }
            }
        }

        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();

        // 3. Three-Tier Signal Morphology Selector.
        ImGui::Text("%s", tr("Signal Morphology", "信号形态（3 档）"));
        if (segmentButton(tr("Audio (Demodulated)", "标准音频 (Audio)"),
                          signal_mode_ == engine::SignalMode::Audio, pal)) {
            setSignalMode(engine::SignalMode::Audio);
        }
        ImGui::SameLine(0, 6);
        if (segmentButton(tr("Continuous IQ (48 kHz)", "连续 IQ（48 kHz）"),
                          signal_mode_ == engine::SignalMode::Iq40k, pal)) {
            setSignalMode(engine::SignalMode::Iq40k);
        }
        ImGui::SameLine(0, 6);
        const std::string dp_raw_lbl = engine::formatRawSignalLabel(
            radio_.raw_mode, radio_.sig_format, radio_.sig_bw_hz,
            radio_.iq_bw_khz, radio_.iq_mode);
        const std::string dp_disc_btn =
            ui_chinese_ ? ("Disc / IF (" + dp_raw_lbl + " 直通)")
                        : ("Disc / IF (" + dp_raw_lbl + " Raw)");
        if (segmentButton(dp_disc_btn.c_str(),
                          signal_mode_ == engine::SignalMode::DiscIf, pal)) {
            setSignalMode(engine::SignalMode::DiscIf);
        }

        if (signal_mode_ == engine::SignalMode::Audio) {
            ImGui::TextColored(
                pal.text_secondary, "%s",
                tr("Standard demodulated audio from TEF668x FM/AM/SSB or external radio sound card.",
                   "常规已解调音频，适配 FM/AM 广播收听及外接 SSB 电台声卡解码。"));
        } else if (signal_mode_ == engine::SignalMode::Iq40k) {
            if (engine::isDspMemoryIqFormat(radio_.sig_format, radio_.iq_mode, radio_.sig_tap)) {
                ImGui::TextColored(
                    pal.warn, "%s",
                    tr("USB IQ (48 kHz) · Stereo L=I / R=Q (+/-24 kHz).",
                       "USB 连续 IQ（48 kHz） · 立体声 L=I / R=Q（±24 kHz）。"));
            }
            ImGui::TextColored(
                pal.accent, "%s",
                tr("48 kHz continuous IQ · +/-24 kHz waterfall with USB/LSB/CW/AM/SAM demod.",
                   "48 kHz 连续 IQ · ±24 kHz 瀑布与 USB/LSB/CW/AM/SAM 软解。"));
            static const char* const kIqModes[] = {"USB", "LSB", "CW", "AM", "SAM"};
            ImGui::SetNextItemWidth(100.0f);
            bool changed = ImGui::Combo(tr("Soft Demod", "软解模式"), &iq_sdr_mode_index_, kIqModes, 5);
            ImGui::SameLine(0, 8);
            ImGui::SetNextItemWidth(160.0f);
            changed |= ImGui::SliderInt("##dp_iq_bw", &iq_sdr_bw_hz_, 200, 12000, "BW %d Hz");
            if (changed) {
                setSignalMode(engine::SignalMode::Iq40k);
            }
        } else {
            if (ui_chinese_) {
                ImGui::TextColored(
                    pal.warn,
                    "鉴频 / %s 无滤波直通：宽带频谱观察 + 原始无滤波 WAV 录制（供外部 Dream 等软件解 DRM）。",
                    dp_raw_lbl.c_str());
            } else {
                ImGui::TextColored(
                    pal.warn,
                    "Unfiltered %s passthrough: full 0-24 kHz wideband spectrum & raw WAV recording for Dream DRM.",
                    dp_raw_lbl.c_str());
            }
        }

        // Current flow chain preview.
        const auto cur_advice = engine::SignalRoutingAdvisor::evaluate(buildRoutingContext());
        ImGui::Spacing();
        ImGui::TextColored(pal.text_secondary, "%s %s",
                           tr("Active Signal Flow:", "当前信号流向："),
                           (ui_chinese_ ? cur_advice.flow_chain_zh : cur_advice.flow_chain_en).c_str());

        ImGui::Spacing();
        if (ImGui::Button(tr("Close", "关闭"))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void DesktopApp::drawSpectrumDetailsModal()
{
    const ThemePalette pal = makePalette(ui_light_);
    if (spectrum_details_open_requested_) {
        ImGui::OpenPopup("Spectrum Details");
        spectrum_details_open_requested_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(640.0f * ui_scale_, 0.0f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Spectrum Details", nullptr,
                                ImGuiWindowFlags_AlwaysAutoResize)) {
        return;
    }

    const dsp::DspRingIqSpectrumSnapshot iq_snap =
        engine_.dspRingIqSpectrum().snapshot();
    const dsp::DspRingIqStatus iq_status = engine_.radio().dspRingIqStatus();
    const dsp::SpectrumSnapshot spec =
        dsp_ring_iq_view_ ? iq_snap.spectrum : engine_.spectrum().snapshot();
    const engine::SpectrumRoutingDecision route = current_spectrum_route_;
    const bool direct_if = (route.effective_source == engine::SpectrumSource::DirectIf40k) && dsp_ring_iq_view_;
    const bool usb_iq = !direct_if && (route.effective_source == engine::SpectrumSource::UsbIq48k) && signal_mode_ == engine::SignalMode::Iq40k;
    const bool audio_fft = (route.effective_source == engine::SpectrumSource::AudioFft);

    ImGui::TextColored(pal.text_secondary, "%s", tr("Spectrum source", "频谱来源"));
    auto chooseModalSource = [&](engine::SpectrumSource src) {
        spectrum_source_ = src;
        spectrum_disc_override_ = false;
        has_last_routed_spectrum_source_ = false;
        last_routed_spectrum_source_ = engine::SpectrumSource::Auto;
        applySpectrumRouting();
    };
    if (segmentButton(tr("Auto", "自动"),
                      spectrum_source_ == engine::SpectrumSource::Auto, pal)) {
        chooseModalSource(engine::SpectrumSource::Auto);
    }
    ImGui::SameLine(0, 4);
    if (segmentButton(tr("Direct IF (40 kHz)", "机内直采（40 kHz）"),
                      spectrum_source_ == engine::SpectrumSource::DirectIf40k, pal)) {
        chooseModalSource(engine::SpectrumSource::DirectIf40k);
    }
    ImGui::SameLine(0, 4);
    if (segmentButton(tr("USB IQ (48 kHz)", "USB 连续 IQ（48 kHz）"),
                      spectrum_source_ == engine::SpectrumSource::UsbIq48k, pal)) {
        chooseModalSource(engine::SpectrumSource::UsbIq48k);
    }
    ImGui::SameLine(0, 4);
    if (segmentButton(tr("Audio FFT (AF)", "音频频谱 (AF)"),
                      spectrum_source_ == engine::SpectrumSource::AudioFft, pal)) {
        chooseModalSource(engine::SpectrumSource::AudioFft);
    }

    const char* source_txt =
        direct_if ? tr("Direct IF (40 kHz)", "机内直采（40 kHz）")
                  : (usb_iq ? tr("USB IQ (48 kHz)", "USB 连续 IQ（48 kHz）")
                            : (audio_fft ? tr("Audio FFT (AF)", "音频频谱 (AF)")
                                         : tr("Audio input", "音频输入")));
    ImGui::TextColored(pal.accent, "%s: %s", tr("Active source", "实际生效来源"), source_txt);
    ImGui::TextColored(
        pal.text_secondary, "%s",
        direct_if
            ? tr("tap=dsp_ring (control-plane direct read; non-WFM, @SIG,off)",
                 "tap=dsp_ring（控制面直读；非 WFM，@SIG,off）")
            : (usb_iq ? tr("USB IQ (48 kHz) · L=I / R=Q",
                           "USB 连续 IQ（48 kHz）· L=I / R=Q")
                      : (audio_fft
                             ? tr("Local audio FFT (0–16 kHz) · tap to tune disabled",
                                  "本地音频频谱（0–16 kHz）· 禁用点击调台")
                             : tr("Standard audio spectrum", "标准音频频谱"))));
    if (usb_iq) {
        ImGui::TextColored(
            pal.warn, "%s",
            tr("USB audio path is now carrying IQ data; demodulated audio cannot be monitored directly",
               "已接管 USB 音频通路输出 IQ 数据流，暂不可直接监听解调声音"));
    }
    if (audio_fft && route.needs_audio_playback) {
        ImGui::TextColored(pal.warn, "%s",
                           tr("Play audio to view the audio spectrum",
                              "播放音频以查看音频频谱"));
    }
    ImGui::Separator();

    if (direct_if) {
        ImGui::TextColored(pal.text_secondary, "%s", tr("Display", "显示"));
        ImGui::Checkbox(tr("Show gap rows on timeline", "按时间轴显示间隔行"),
                        &iq_show_gap_rows_);
        ImGui::Spacing();
        ImGui::TextColored(pal.text_secondary, "%s",
                           tr("Advanced @IQ controls", "高级 @IQ 控制"));
        static const char* const kDspIqModes[] = {"@IQ,read", "@IQ,stream"};
        ImGui::SetNextItemWidth(116.0f);
        ImGui::Combo("##dsp_iq_mode", &dsp_ring_iq_mode_index_, kDspIqModes, 2);
        if (dsp_ring_iq_mode_index_ == 0) {
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(72.0f);
            if (ImGui::InputInt("##dsp_iq_pairs", &dsp_ring_iq_pairs_, 0, 0)) {
                dsp_ring_iq_pairs_ = std::clamp(dsp_ring_iq_pairs_, 1, 128);
            }
            ImGui::SameLine(0, 4);
            ImGui::TextColored(pal.text_secondary, "%s", tr("pairs", "对"));
        } else {
            ImGui::SameLine(0, 6);
            ImGui::SetNextItemWidth(72.0f);
            if (ImGui::InputInt("##dsp_iq_blocks", &dsp_ring_iq_blocks_, 0, 0)) {
                dsp_ring_iq_blocks_ = std::clamp(dsp_ring_iq_blocks_, 1, 64);
            }
            ImGui::SameLine(0, 4);
            ImGui::TextColored(pal.text_secondary, "%s", tr("blocks", "块"));
        }
        ImGui::Spacing();
        ImGui::TextColored(pal.text_secondary, "%s", tr("Diagnostics", "诊断"));
        const int fs_hz =
            iq_snap.has_meta && iq_snap.meta.fs_hz > 0
                ? iq_snap.meta.fs_hz
                : static_cast<int>(spec.sample_rate);
        ImGui::Text("tap=%s  mode=%s  pairs=%d  fs=%d  fft=%d  center=%d",
                    iq_snap.has_meta ? iq_snap.meta.tap.c_str() : "dsp_ring",
                    iq_snap.has_meta ? iq_snap.meta.mode.c_str() : "-",
                    iq_snap.has_meta ? iq_snap.meta.pairs : dsp_ring_iq_pairs_,
                    fs_hz, spec.fft_size,
                    iq_snap.has_meta ? iq_snap.meta.center_hz : 0);
        ImGui::Text("%s: %d  %s: %d  %s: %.1f ms",
                    tr("Data rows", "有效数据行"), iq_snap.data_rows,
                    tr("Gap rows", "间隔行"), iq_snap.gap_rows,
                    tr("Block interval", "块间隔"), iq_snap.avg_period_ms);
        ImGui::Text("%s: %.1f ms  %s: %.1f ms",
                    tr("Avg gap", "平均间隔"), iq_snap.avg_gap_ms,
                    tr("Last gap", "上次间隔"), iq_snap.last_gap_ms);
        ImGui::Text("%s: %llu  %s: %llu  %s: %llu  %s: %llu",
                    tr("Total blocks", "总块数"),
                    static_cast<unsigned long long>(iq_snap.blocks_analyzed),
                    tr("Completed blocks", "完成块"),
                    static_cast<unsigned long long>(iq_status.stats.blocks_completed),
                    tr("Short blocks", "短块"),
                    static_cast<unsigned long long>(iq_status.stats.blocks_short),
                    tr("Skipped", "跳过块"),
                    static_cast<unsigned long long>(iq_snap.blocks_skipped));
        if (!iq_status.last_error_code.empty()) {
            ImGui::TextColored(pal.danger, "@ERR,%s%s%s",
                               iq_status.last_error_code.c_str(),
                               iq_status.last_error_detail.empty() ? "" : ",",
                               iq_status.last_error_detail.c_str());
        }
        if (iq_status.has_summary) {
            const auto& sm = iq_status.last_summary;
            ImGui::TextColored(
                pal.accent,
                "@IQ,stream,end ok=%d failed=%d elapsed_ms=%d avg_block_ms=%.1f blocks=%d",
                sm.ok, sm.failed, sm.elapsed_ms, sm.avg_block_ms, sm.blocks);
        }
    } else if (usb_iq) {
        const bool dsp_memory_iq = engine::isDspMemoryIqFormat(
            radio_.sig_format, radio_.iq_mode, radio_.sig_tap);
        const std::string eff_tap = engine::resolveEffectiveSigTap(
            radio_.raw_mode, radio_.sig_format, radio_.iq_mode, radio_.sig_tap);
        const std::string tap_disp =
            !eff_tap.empty() ? eff_tap : (dsp_memory_iq ? "i2s_mem" : "uac");
        const int fs_hz =
            spec.sample_rate > 0.0 ? static_cast<int>(spec.sample_rate) : 48000;
        ImGui::Text("%s: tap=%s  draft=%d  fs=%d  fft=%d",
                    tr("Diagnostics", "诊断"), tap_disp.c_str(),
                    radio_.sig_draft ? 1 : 0, fs_hz, spec.fft_size);
        const auto audio_snap = engine_.audio().snapshot();
        ImGui::Text("%s: %s", tr("Input device", "输入设备"),
                    audio_snap.input_name.empty() ? tr("(none)", "（未选择）")
                                                  : audio_snap.input_name.c_str());
        ImGui::Spacing();
        ImGui::TextColored(pal.text_secondary, "%s",
                           tr("Advanced @SIG routing", "高级 @SIG 路由"));
        const bool can_req_mem = engine::canRequestDspMemoryIq(radio_);
        const bool can_send_off =
            radio_.connected && radio_.session_ready &&
            radio_.auth_role != engine::AuthRole::Guest &&
            radio_.protocol_mode == protocol::ProtocolMode::Extended;
        if (dsp_memory_iq || radio_.raw_mode == protocol::RawMode::IQ) {
            ImGui::BeginDisabled(!can_send_off);
            if (ImGui::SmallButton("@SIG,off")) {
                (void)engine_.radio().enterSigOff();
            }
            ImGui::EndDisabled();
        } else {
            ImGui::BeginDisabled(!can_req_mem);
            if (ImGui::SmallButton("@SIG,iq,mem")) {
                // mem 模式固件禁止第 4 个带宽参数（带参会回 @ERR,arg），必须发送纯 @SIG,iq,mem。
                (void)engine_.radio().enterSigIq("mem", std::nullopt);
            }
            ImGui::EndDisabled();
        }
    } else {
        const int fft_shown = (spec.dsp_ring_iq && spec.fft_detail_size > 0)
                              ? spec.fft_detail_size
                              : spec.fft_size;
    ImGui::Text("%s: %d  %s: %.0f Hz", tr("FFT size", "FFT 点数"), fft_shown,
                    tr("Sample rate", "采样率"), static_cast<double>(spec.sample_rate));
    }

    ImGui::Spacing();
    ImGui::Separator();
    if (primaryButton(tr("Close", "关闭"), pal, ImVec2(100.0f, 0.0f))) {
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void DesktopApp::drawAboutModal()
{
    const ThemePalette pal = makePalette(ui_light_);
    if (about_open_requested_) {
        ImGui::OpenPopup("About TEF Deck");
        about_open_requested_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(560.0f * ui_scale_, 0.0f), ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("About TEF Deck", nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        const std::string ver = engine::appVersionString();
        ImGui::TextColored(pal.accent, "TEF Deck  v%s", ver.c_str());
        ImGui::TextColored(pal.text_secondary, "%s",
                           tr("Precision Receiver Console · USB/Serial & XDR TCP",
                              "精密无线电控制台 · 支持本地串口/USB 与 XDR TCP 网络"));
        ImGui::Separator();

        // Update section
        bool checking = false;
        bool available = false;
        engine::ReleaseInfo rel;
        std::string status_txt;
        {
            std::lock_guard<std::mutex> lock(update_state_->mutex);
            checking = update_state_->checking;
            available = update_state_->available;
            rel = update_state_->release;
            status_txt = ui_chinese_ ? update_state_->status_zh : update_state_->status_en;
        }
        ImGui::TextColored(pal.text_secondary, "%s", tr("UPDATES", "版本更新"));
        if (ImGui::Checkbox(tr("Auto-check for updates on startup (24h)", "启动时自动检查更新（每 24 小时）"),
                            &update_prefs_.auto_check_updates)) {
            saveUiPrefs();
        }
        int src_idx = static_cast<int>(update_prefs_.update_source);
        const char* src_items[] = {
            tr("Auto (GitHub -> Mirror fallback)", "自动（GitHub 优先，失败回退镜像）"),
            tr("GitHub Only", "仅直连 GitHub"),
            tr("HTTPS Mirror Only", "仅通过 HTTPS 镜像"),
        };
        ImGui::SetNextItemWidth(260.0f * ui_scale_);
        if (ImGui::Combo(tr("Source", "更新源"), &src_idx, src_items, 3)) {
            update_prefs_.update_source = static_cast<engine::UpdateSource>(src_idx);
            saveUiPrefs();
        }
        ImGui::SetNextItemWidth(340.0f * ui_scale_);
        ImGui::InputTextWithHint(tr("Mirror", "镜像模板"),
                                 "https://mirror.example/{url}",
                                 update_mirror_buf_, sizeof(update_mirror_buf_));
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            update_prefs_.mirror_template = update_mirror_buf_;
            saveUiPrefs();
        }
        ImGui::BeginDisabled(checking);
        if (ImGui::Button(checking ? tr("Checking...", "检查中...") : tr("Check for Updates", "检查更新"))) {
            startUpdateCheck(true);
        }
        ImGui::EndDisabled();
        if (available && !rel.tag.empty()) {
            ImGui::SameLine();
            if (primaryButton(tr("Download Update", "下载更新"), pal)) {
                openReleaseUrl(rel.download_url.empty() ? rel.html_url : rel.download_url);
            }
        }
        if (!status_txt.empty()) {
            ImGui::TextColored(available ? pal.accent : pal.text_secondary, "%s",
                               status_txt.c_str());
        }
        if (available && !rel.notes.empty()) {
            ImGui::BeginChild("update_notes_box", ImVec2(0, 96.0f * ui_scale_),
                              ImGuiChildFlags_Border);
            ImGui::TextWrapped("%s", rel.notes.c_str());
            ImGui::EndChild();
        }

        ImGui::Separator();
        ImGui::TextColored(pal.text_secondary, "%s", tr("KEYBOARD SHORTCUTS", "快捷键"));
        if (ImGui::BeginTable("shortcuts_tbl", 2, ImGuiTableFlags_SizingStretchSame)) {
            auto row = [&](const char* k, const char* desc) {
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                if (font_mono_ != nullptr) ImGui::PushFont(font_mono_);
                ImGui::TextColored(pal.accent, "%s", k);
                if (font_mono_ != nullptr) ImGui::PopFont();
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(desc);
            };
            row("[ / ]", tr("Step tune down / up", "按步进降频 / 升频"));
            row("Wheel", tr("Scroll over frequency to tune", "频率大屏滚轮调频"));
            row("F2 / M", tr("Audio capture / Mute monitor", "音频采集 / 静音监听"));
            row("F5 / F6", tr("Band scan / WAV & MP3 record", "波段扫描 / WAV & MP3 录音"));
            row("Ctrl+L", tr("Toggle Dark / Light theme", "切换深色 / 浅色主题"));
            row("Ctrl+G", tr("Toggle English / Chinese", "切换中英文界面"));
            ImGui::EndTable();
        }
        ImGui::Separator();
        ImGui::TextColored(pal.text_secondary,
                           "Dear ImGui · miniaudio · nlohmann/json · ft8_lib · GPL-3.0");
        ImGui::Spacing();
        if (primaryButton(tr("Close", "关闭"), pal, ImVec2(100.0f, 0.0f))) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

void DesktopApp::drawUi()
{
    handleShortcuts();
    const ImGuiIO& io = ImGui::GetIO();
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(io.DisplaySize);
    ImGui::Begin("TEFDeck", nullptr,
                 ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar);

    drawToolbar();
    drawConnectionBanner();
    drawUpdateBanner();
    drawHeroDeck();

    const float left_w = std::clamp(io.DisplaySize.x * 0.22f, 240.0f, 310.0f * ui_scale_);
    ImGui::BeginChild("left_pane", ImVec2(left_w, 0), ImGuiChildFlags_Border);
    drawFavoritesPanel();
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    drawReceiverControlsPanel();
    ImGui::EndChild();

    ImGui::SameLine(0, 8);
    ImGui::BeginChild("right_pane", ImVec2(0, 0), ImGuiChildFlags_Border);
    spectrum_tab_visible_frame_ = false;
    if (ImGui::BeginTabBar("workspace_tabs")) {
        auto tabFlags = [&](int idx) -> ImGuiTabItemFlags {
            return requested_tab_ == idx ? ImGuiTabItemFlags_SetSelected : 0;
        };
        if (ImGui::BeginTabItem(tr("Spectrum & Waterfall", "频谱与瀑布"), nullptr, tabFlags(0))) {
            active_tab_ = 0;
            drawSpectrumTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("Band Scan", "波段扫描"), nullptr, tabFlags(1))) {
            active_tab_ = 1;
            drawScanTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("Decoders", "数据解码"), nullptr, tabFlags(2))) {
            active_tab_ = 2;
            drawDecoderTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("Map", "通联地图"), nullptr, tabFlags(3))) {
            active_tab_ = 3;
            drawMapTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("RDS", nullptr, tabFlags(4))) {
            active_tab_ = 4;
            drawRdsTab();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem(tr("Advanced & Log", "高级与日志"), nullptr, tabFlags(5))) {
            active_tab_ = 5;
            drawAdvancedTab();
            ImGui::EndTabItem();
        }
        requested_tab_ = -1;
        ImGui::EndTabBar();
        // 离开「频谱与瀑布」页签时立即停止 @IQ 流，释放板端带宽。
        if (!spectrum_tab_visible_frame_) {
            const auto iq_st_off = engine_.radio().dspRingIqStatus();
            const bool had_direct = dsp_ring_live_running_ || iq_st_off.stream_active ||
                                    iq_st_off.request_pending;
            dsp_ring_live_running_ = false;
            if (had_direct && !spectrum_stop_sent_hidden_) {
                spectrum_stop_sent_hidden_ = true;
                if (radio_.connected && radio_.session_ready &&
                    radio_.auth_role != engine::AuthRole::Guest) {
                    (void)engine_.radio().requestExtIqStop();
                }
            }
        }
    }
    ImGui::EndChild();

    ImGui::End();
    drawServerManagerModal();
    drawDataPlaneModal();
    drawSpectrumDetailsModal();
    drawAboutModal();
}

int DesktopApp::run()
{
    bool running = true;
    while (running) {
        const Uint32 frame_start_ms = SDL_GetTicks();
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

        int fb_w = 0, fb_h = 0;
        SDL_GL_GetDrawableSize(window_, &fb_w, &fb_h);
        glViewport(0, 0, fb_w, fb_h);
        const ThemePalette pal = makePalette(ui_light_);
        glClearColor(pal.canvas_bg.x, pal.canvas_bg.y, pal.canvas_bg.z, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        SDL_GL_SwapWindow(window_);

        // Fallback frame cap (~60 Hz) when VSync is disabled/ignored (e.g. RDP or software GL).
        const Uint32 frame_elapsed_ms = SDL_GetTicks() - frame_start_ms;
        if (frame_elapsed_ms < 10U) {
            SDL_Delay(16U - frame_elapsed_ms);
        }
    }
    return 0;
}

} // namespace tefdeck::app
