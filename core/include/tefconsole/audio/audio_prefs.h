#pragma once

#include <string>

namespace tefconsole::audio {

// Persisted desktop audio capture/monitor selection.
struct AudioPreferences {
    std::string input_id;
    std::string output_id;
    bool monitor_enabled = true;
    float monitor_volume = 0.8f;
    // Recording container flag. Only "wav" (PCM16 stereo) is supported;
    // MP3 export is intentionally not vendored (no permissive encoder).
    std::string record_format = "wav";
};

// Simple versioned key=value file. Missing file or invalid values fall back to
// defaults without failing startup; device ids may be empty (system default).
bool loadAudioPreferences(const std::string& path, AudioPreferences* out);
bool saveAudioPreferences(const std::string& path, const AudioPreferences& prefs);

} // namespace tefconsole::audio
