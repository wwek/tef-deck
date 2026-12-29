#include "tefconsole/audio/audio_prefs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>

namespace tefconsole::audio {
namespace {

std::string sanitizeValue(const std::string& value)
{
    std::string out;
    out.reserve(value.size());
    for (char c : value) {
        if (c == '\n' || c == '\r') {
            out.push_back(' ');
        } else {
            out.push_back(c);
        }
    }
    return out;
}

} // namespace

bool loadAudioPreferences(const std::string& path, AudioPreferences* out)
{
    if (out == nullptr) {
        return false;
    }
    AudioPreferences prefs;
    std::ifstream in(path);
    if (!in) {
        *out = prefs;
        return false;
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
        if (key == "input") {
            prefs.input_id = value;
        } else if (key == "output") {
            prefs.output_id = value;
        } else if (key == "monitor_enabled") {
            if (value == "1" || value == "true") {
                prefs.monitor_enabled = true;
            } else if (value == "0" || value == "false") {
                prefs.monitor_enabled = false;
            }
        } else if (key == "monitor_volume") {
            char* endp = nullptr;
            const double v = std::strtod(value.c_str(), &endp);
            if (endp != nullptr && *endp == '\0' && std::isfinite(v)) {
                prefs.monitor_volume = static_cast<float>(std::clamp(v, 0.0, 2.0));
            }
        } else if (key == "record_format") {
            if (value == "wav") {
                prefs.record_format = "wav";
            }
        }
    }
    *out = prefs;
    return true;
}

bool saveAudioPreferences(const std::string& path, const AudioPreferences& prefs)
{
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        return false;
    }
    char volume[32];
    std::snprintf(volume, sizeof(volume), "%.2f",
                  static_cast<double>(std::clamp(prefs.monitor_volume, 0.0f, 2.0f)));
    out << "version=1\n";
    out << "input=" << sanitizeValue(prefs.input_id) << "\n";
    out << "output=" << sanitizeValue(prefs.output_id) << "\n";
    out << "monitor_enabled=" << (prefs.monitor_enabled ? "1" : "0") << "\n";
    out << "monitor_volume=" << volume << "\n";
    out << "record_format=wav\n";
    return static_cast<bool>(out);
}

} // namespace tefconsole::audio
