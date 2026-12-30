#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace tefconsole::engine {

constexpr const char* kUpdateRepoOwner = "wwek";
constexpr const char* kUpdateRepoName = "tef-deck";
constexpr const char* kLatestReleaseApiUrl =
    "https://api.github.com/repos/wwek/tef-deck/releases/latest";
constexpr const char* kReleasesPageUrl =
    "https://github.com/wwek/tef-deck/releases";
constexpr int64_t kUpdateCheckIntervalSec = 24LL * 60LL * 60LL;

enum class TargetPlatform {
    MacOS,
    Windows,
    Linux,
    Android,
};

enum class UpdateSource {
    Auto = 0,       // Official GitHub first; fallback to HTTPS mirror when configured.
    GitHubOnly = 1, // Official GitHub only.
    MirrorOnly = 2, // Configured HTTPS mirror only.
};

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    bool is_prerelease = false;
    std::string prerelease_kind;
    int prerelease_num = 0;
    bool valid = false;
};

struct ReleaseInfo {
    std::string tag;
    std::string version;
    std::string notes;
    std::string html_url;
    std::string asset_name;
    std::string download_url;
    std::string asset_digest;   // lowercase 64-hex from GitHub API "digest": "sha256:..."
    std::string sha256sums_url; // official download URL of SHA256SUMS.txt if attached
    int64_t asset_size = 0;
    bool prerelease = false;
};

struct UpdatePrefs {
    bool auto_check_updates = true;
    int64_t last_check_epoch = 0;
    std::string skipped_version;
    UpdateSource update_source = UpdateSource::Auto;
    std::string mirror_template; // optional HTTPS template supporting {url} or {urlenc}
};

// Return the compile-time application version (e.g. "0.1.0").
std::string appVersionString();

// Current compile-time host platform.
TargetPlatform currentHostPlatform();

// Parse a semantic version string such as "v0.2.0", "0.2.0-beta.2", "0.2.0-rc.1".
SemVer parseSemVer(const std::string& raw);

// Compare two semantic versions. Returns >0 if a > b, <0 if a < b, 0 if equal.
// Invalid version strings safely compare as less than any valid version.
int compareSemVer(const std::string& a, const std::string& b);

// Normalize a version string by stripping leading 'v'/'V' and whitespace.
std::string normalizeVersionString(const std::string& raw);

// Strict official URL whitelist: accepts only HTTPS wwek/tef-deck GitHub API
// or GitHub Releases URLs.
bool isOfficialReleaseUrl(const std::string& url);

// Build a mirror URL for an official GitHub URL using an HTTPS template.
// Supports {url} and {urlenc} placeholders (single-pass); appends after '/' if none.
// Returns empty string when the template or target URL is invalid.
std::string buildMirrorUrl(const std::string& template_str, const std::string& official_url);

// Pure C++17 SHA-256 helpers (lowercase 64-hex).
std::string sha256Hex(const uint8_t* data, size_t len);
std::string sha256Hex(const std::string& data);
bool sha256FileHex(const std::string& path, std::string* out_hex);

// Parse a SHA256SUMS.txt body ("<64hex>  filename" or "<64hex> *filename").
// Returns lowercase 64-hex for exact filename match, or empty string if absent.
std::string checksumForAsset(const std::string& sums_text, const std::string& asset_name);

// Cross-check SHA256SUMS.txt entry against GitHub API asset digest.
// Returns false if both are present and disagree, or if neither provides a valid 64-hex hash.
bool resolveExpectedChecksum(const std::string& sums_text, const std::string& asset_name,
                             const std::string& api_digest, std::string* out_hex);

// Parse GitHub /releases/latest JSON payload and pick the matching platform asset.
// Falls back to html_url (or kReleasesPageUrl) when no specific platform asset matches.
// Returns false for invalid JSON, draft releases, or unreadable tag_name.
bool parseLatestReleaseJson(const std::string& json_body, TargetPlatform platform,
                            ReleaseInfo* out);

// Check whether an automatic startup update check should run (24h throttle).
bool shouldAutoCheckUpdates(const UpdatePrefs& prefs, int64_t now_epoch_sec);

// Decide whether to surface a parsed release to the user.
// Manual checks always report any strictly newer version; auto checks honor skipped_version.
bool shouldNotifyUpdate(const std::string& current_version, const ReleaseInfo& release,
                        const UpdatePrefs& prefs, bool manual);

// Fetch latest release JSON over HTTPS respecting prefs.update_source and mirror fallback.
bool fetchLatestReleaseJson(const std::string& user_agent, const UpdatePrefs& prefs,
                            std::string* out_body, std::string* out_error);

} // namespace tefconsole::engine
