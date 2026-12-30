#include "tefconsole/engine/update_checker.h"

#include "nlohmann/json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string_view>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#elif !defined(__ANDROID__)
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

#ifndef TEF_DECK_VERSION
#define TEF_DECK_VERSION "0.1.0"
#endif

namespace tefconsole::engine {
namespace {

using json = nlohmann::json;

std::string toLowerAscii(std::string s)
{
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::string trimAscii(const std::string& s)
{
    size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) {
        ++b;
    }
    size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) {
        --e;
    }
    return s.substr(b, e - b);
}

bool parseNonNegInt(const std::string& s, int* out)
{
    if (s.empty() || s.size() > 9) {
        return false;
    }
    int v = 0;
    for (char ch : s) {
        if (ch < '0' || ch > '9') {
            return false;
        }
        v = v * 10 + (ch - '0');
    }
    *out = v;
    return true;
}

bool isValidSha256Hex(const std::string& s)
{
    if (s.size() != 64) {
        return false;
    }
    for (unsigned char ch : s) {
        const bool ok = (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f') ||
                        (ch >= 'A' && ch <= 'F');
        if (!ok) {
            return false;
        }
    }
    return true;
}

std::string parseApiDigest(const std::string& raw)
{
    const std::string s = trimAscii(raw);
    const std::string prefix = "sha256:";
    if (s.size() == prefix.size() + 64 &&
        toLowerAscii(s.substr(0, prefix.size())) == prefix) {
        const std::string hex = toLowerAscii(s.substr(prefix.size()));
        if (isValidSha256Hex(hex)) {
            return hex;
        }
    }
    return {};
}

std::string percentEncodeUrl(const std::string& s)
{
    static const char kHex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(s.size() + 16);
    for (unsigned char c : s) {
        const bool unreserved = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                                (c >= '0' && c <= '9') || c == '-' || c == '_' ||
                                c == '.' || c == '~';
        if (unreserved) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(kHex[c >> 4]);
            out.push_back(kHex[c & 0x0F]);
        }
    }
    return out;
}

int prereleaseRank(const std::string& kind)
{
    if (kind == "alpha" || kind == "a") {
        return 1;
    }
    if (kind == "beta" || kind == "b") {
        return 2;
    }
    if (kind == "rc") {
        return 3;
    }
    return kind.empty() ? 0 : 1;
}

bool hasSuffix(const std::string& lower, const char* suffix)
{
    const std::string sfx(suffix);
    return lower.size() >= sfx.size() &&
           lower.compare(lower.size() - sfx.size(), sfx.size(), sfx) == 0;
}

int scoreAssetForPlatform(const std::string& raw_name, TargetPlatform platform)
{
    const std::string name = toLowerAscii(raw_name);
    if (name.find("sha256") != std::string::npos || hasSuffix(name, ".txt") ||
        hasSuffix(name, ".sig") || hasSuffix(name, ".asc")) {
        return -1;
    }

    switch (platform) {
    case TargetPlatform::MacOS: {
        const bool is_mac = name.find("macos") != std::string::npos ||
                            name.find("darwin") != std::string::npos ||
                            name.find("osx") != std::string::npos;
        if (!is_mac) {
            return -1;
        }
        int score = 10;
        if (hasSuffix(name, ".dmg")) score += 20;
        else if (hasSuffix(name, ".zip")) score += 15;
        else return -1;
#if defined(__aarch64__) || defined(__arm64__)
        if (name.find("arm64") != std::string::npos || name.find("universal") != std::string::npos) {
            score += 5;
        }
#else
        if (name.find("x86_64") != std::string::npos || name.find("x64") != std::string::npos ||
            name.find("universal") != std::string::npos) {
            score += 5;
        }
#endif
        return score;
    }
    case TargetPlatform::Windows: {
        const bool is_win = name.find("windows") != std::string::npos ||
                            name.find("win64") != std::string::npos ||
                            name.find("win32") != std::string::npos;
        if (!is_win) {
            return -1;
        }
        if (hasSuffix(name, ".exe") || hasSuffix(name, ".msi")) return 30;
        if (hasSuffix(name, ".zip")) return 25;
        return -1;
    }
    case TargetPlatform::Linux: {
        const bool is_linux = name.find("linux") != std::string::npos;
        if (!is_linux) {
            return -1;
        }
        if (hasSuffix(name, ".appimage")) return 30;
        if (hasSuffix(name, ".tar.gz") || hasSuffix(name, ".tgz")) return 25;
        if (hasSuffix(name, ".deb")) return 20;
        return -1;
    }
    case TargetPlatform::Android: {
        if (!hasSuffix(name, ".apk")) {
            return -1;
        }
        int score = 20;
        if (name.find("unsigned") != std::string::npos) {
            score -= 10;
        }
        if (name.find("arm64") != std::string::npos) {
            score += 5;
        }
        return score;
    }
    }
    return -1;
}

// Pure C++17 FIPS 180-4 SHA-256 implementation (zero external crypto dependencies).
class Sha256Hasher {
public:
    void update(const uint8_t* data, size_t len)
    {
        for (size_t i = 0; i < len; ++i) {
            buf_[buf_len_++] = data[i];
            if (buf_len_ == 64) {
                compress(buf_);
                total_bits_ += 512U;
                buf_len_ = 0;
            }
        }
    }

    std::string finalHex()
    {
        total_bits_ += static_cast<uint64_t>(buf_len_) * 8U;
        buf_[buf_len_++] = 0x80U;
        if (buf_len_ > 56) {
            while (buf_len_ < 64) {
                buf_[buf_len_++] = 0;
            }
            compress(buf_);
            buf_len_ = 0;
        }
        while (buf_len_ < 56) {
            buf_[buf_len_++] = 0;
        }
        for (int i = 7; i >= 0; --i) {
            buf_[buf_len_++] = static_cast<uint8_t>((total_bits_ >> (i * 8)) & 0xFFU);
        }
        compress(buf_);

        static const char kHex[] = "0123456789abcdef";
        std::string out;
        out.reserve(64);
        for (uint32_t word : state_) {
            for (int shift = 28; shift >= 0; shift -= 4) {
                out.push_back(kHex[(word >> shift) & 0xFU]);
            }
        }
        return out;
    }

private:
    static inline uint32_t rotr(uint32_t x, uint32_t n) { return (x >> n) | (x << (32U - n)); }

    void compress(const uint8_t block[64])
    {
        static const uint32_t kK[64] = {
            0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U,
            0x923f82a4U, 0xab1c5ed5U, 0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
            0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U, 0xe49b69c1U, 0xefbe4786U,
            0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
            0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U,
            0x06ca6351U, 0x14292967U, 0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
            0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U, 0xa2bfe8a1U, 0xa81a664bU,
            0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
            0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU,
            0x5b9cca4fU, 0x682e6ff3U, 0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
            0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
        };
        uint32_t w[64];
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(block[i * 4]) << 24) |
                   (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(block[i * 4 + 2]) << 8) |
                   static_cast<uint32_t>(block[i * 4 + 3]);
        }
        for (int i = 16; i < 64; ++i) {
            const uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
            const uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }
        uint32_t a = state_[0], b = state_[1], c = state_[2], d = state_[3];
        uint32_t e = state_[4], f = state_[5], g = state_[6], h = state_[7];
        for (int i = 0; i < 64; ++i) {
            const uint32_t s1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
            const uint32_t ch = (e & f) ^ ((~e) & g);
            const uint32_t temp1 = h + s1 + ch + kK[i] + w[i];
            const uint32_t s0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
            const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const uint32_t temp2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state_[0] += a;
        state_[1] += b;
        state_[2] += c;
        state_[3] += d;
        state_[4] += e;
        state_[5] += f;
        state_[6] += g;
        state_[7] += h;
    }

    uint32_t state_[8] = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };
    uint8_t buf_[64] = {};
    size_t buf_len_ = 0;
    uint64_t total_bits_ = 0;
};

bool fetchHttpsUrl(const std::string& url, const std::string& safe_ua, std::string* out_body,
                   std::string* out_error)
{
    if (url.rfind("https://", 0) != 0) {
        if (out_error) *out_error = "Refused non-HTTPS URL";
        return false;
    }

#ifdef _WIN32
    auto toWide = [](const std::string& s) {
        return std::wstring(s.begin(), s.end());
    };
    const std::wstring w_url = toWide(url);
    URL_COMPONENTS uc {};
    uc.dwStructSize = sizeof(uc);
    wchar_t host_buf[256] = {};
    wchar_t path_buf[1024] = {};
    uc.lpszHostName = host_buf;
    uc.dwHostNameLength = static_cast<DWORD>(std::size(host_buf));
    uc.lpszUrlPath = path_buf;
    uc.dwUrlPathLength = static_cast<DWORD>(std::size(path_buf));
    if (!WinHttpCrackUrl(w_url.c_str(), static_cast<DWORD>(w_url.size()), 0, &uc) ||
        uc.nScheme != INTERNET_SCHEME_HTTPS) {
        if (out_error) *out_error = "Invalid HTTPS URL";
        return false;
    }
    const std::wstring w_ua = toWide(safe_ua);
    HINTERNET h_session = WinHttpOpen(w_ua.c_str(), WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!h_session) {
        if (out_error) *out_error = "WinHttpOpen failed";
        return false;
    }
    WinHttpSetTimeouts(h_session, 5000, 5000, 5000, 6000);
    HINTERNET h_conn = WinHttpConnect(h_session, host_buf, uc.nPort, 0);
    if (!h_conn) {
        WinHttpCloseHandle(h_session);
        if (out_error) *out_error = "Failed to connect";
        return false;
    }
    HINTERNET h_req = WinHttpOpenRequest(h_conn, L"GET", path_buf, nullptr, WINHTTP_NO_REFERER,
                                         WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!h_req) {
        WinHttpCloseHandle(h_conn);
        WinHttpCloseHandle(h_session);
        if (out_error) *out_error = "WinHttpOpenRequest failed";
        return false;
    }
    const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
    BOOL ok = WinHttpSendRequest(h_req, headers, static_cast<DWORD>(-1L), WINHTTP_NO_REQUEST_DATA,
                                 0, 0, 0) &&
              WinHttpReceiveResponse(h_req, nullptr);
    DWORD status = 0;
    DWORD status_sz = sizeof(status);
    if (ok) {
        WinHttpQueryHeaders(h_req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &status, &status_sz,
                            WINHTTP_NO_HEADER_INDEX);
    }
    if (!ok || status != 200) {
        WinHttpCloseHandle(h_req);
        WinHttpCloseHandle(h_conn);
        WinHttpCloseHandle(h_session);
        if (out_error) {
            if (!ok) *out_error = "Network request failed";
            else if (status == 404) *out_error = "No published release yet";
            else if (status == 403) *out_error = "GitHub API rate limit reached";
            else *out_error = "HTTP " + std::to_string(status);
        }
        return false;
    }
    std::string body;
    constexpr size_t kMaxBytes = 512U * 1024U;
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(h_req, &avail) && avail > 0) {
        const size_t chunk = std::min<size_t>(avail, 4096U);
        if (body.size() + chunk > kMaxBytes) {
            break;
        }
        const size_t old_sz = body.size();
        body.resize(old_sz + chunk);
        DWORD read_n = 0;
        if (!WinHttpReadData(h_req, &body[old_sz], static_cast<DWORD>(chunk), &read_n)) {
            break;
        }
        body.resize(old_sz + read_n);
        if (read_n == 0) {
            break;
        }
    }
    WinHttpCloseHandle(h_req);
    WinHttpCloseHandle(h_conn);
    WinHttpCloseHandle(h_session);
    *out_body = std::move(body);
    return !out_body->empty();
#elif defined(__ANDROID__)
    (void)safe_ua;
    (void)out_body;
    if (out_error) *out_error = "Use Android UpdateManager on Android";
    return false;
#else
    int pipefd[2] = {-1, -1};
    if (::pipe(pipefd) != 0) {
        if (out_error) *out_error = "Failed to create pipe";
        return false;
    }

    // Prepare all strings and argv BEFORE spawning (zero heap allocation after spawn).
    std::string bin = "curl";
    std::string a_flags = "-sSL";
    std::string a_proto_flag = "--proto";
    std::string a_proto_val = "=https";
    std::string a_redir_flag = "--proto-redir";
    std::string a_redir_val = "=https";
    std::string a_maxfs_flag = "--max-filesize";
    std::string a_maxfs_val = "524288";
    std::string a_conn_flag = "--connect-timeout";
    std::string a_conn_val = "5";
    std::string a_max_flag = "--max-time";
    std::string a_max_val = "8";
    std::string a_write_flag = "-w";
    std::string a_write_val = "\n%{http_code}";
    std::string a_h1_flag = "-H";
    std::string a_h1_val = "Accept: application/vnd.github+json";
    std::string a_h2_flag = "-H";
    std::string a_ua_hdr = "User-Agent: " + safe_ua;
    std::string a_endopts = "--";
    std::string a_target = url;
    char* argv[] = {
        bin.data(),        a_flags.data(),      a_proto_flag.data(), a_proto_val.data(),
        a_redir_flag.data(), a_redir_val.data(), a_maxfs_flag.data(), a_maxfs_val.data(),
        a_conn_flag.data(), a_conn_val.data(),  a_max_flag.data(),   a_max_val.data(),
        a_write_flag.data(), a_write_val.data(), a_h1_flag.data(),   a_h1_val.data(),
        a_h2_flag.data(),  a_ua_hdr.data(),     a_endopts.data(),    a_target.data(),
        nullptr,
    };

    posix_spawn_file_actions_t actions;
    if (::posix_spawn_file_actions_init(&actions) != 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        if (out_error) *out_error = "Failed to initialize spawn actions";
        return false;
    }
    ::posix_spawn_file_actions_addclose(&actions, pipefd[0]);
    ::posix_spawn_file_actions_adddup2(&actions, pipefd[1], STDOUT_FILENO);
    ::posix_spawn_file_actions_addclose(&actions, pipefd[1]);
    ::posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);

    pid_t pid = -1;
    const int spawn_rc = ::posix_spawnp(&pid, "curl", &actions, nullptr, argv, environ);
    ::posix_spawn_file_actions_destroy(&actions);
    if (spawn_rc != 0 || pid <= 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        if (out_error) *out_error = "Failed to spawn curl";
        return false;
    }

    ::close(pipefd[1]);
    std::string raw;
    char buf[4096];
    constexpr size_t kMaxBytes = 512U * 1024U;
    constexpr size_t kMaxCapture = kMaxBytes + 64U; // Leave room for trailing \n%{http_code}.
    bool truncated = false;
    for (;;) {
        const ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        if (raw.size() + static_cast<size_t>(n) <= kMaxCapture) {
            raw.append(buf, static_cast<size_t>(n));
        } else {
            truncated = true;
        }
    }
    ::close(pipefd[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        if (out_error) *out_error = "Network request failed";
        return false;
    }
    if (truncated) {
        if (out_error) *out_error = "HTTP response exceeded size limit";
        return false;
    }

    const size_t nl = raw.rfind('\n');
    if (nl == std::string::npos) {
        if (out_error) *out_error = "Malformed HTTP response";
        return false;
    }
    const std::string code_str = trimAscii(raw.substr(nl + 1));
    const std::string body = raw.substr(0, nl);
    if (body.size() > kMaxBytes) {
        if (out_error) *out_error = "HTTP response exceeded size limit";
        return false;
    }
    if (code_str != "200") {
        if (out_error) {
            if (code_str == "404") *out_error = "No published release yet";
            else if (code_str == "403") *out_error = "GitHub API rate limit reached";
            else *out_error = "HTTP " + code_str;
        }
        return false;
    }
    *out_body = body;
    return !out_body->empty();
#endif
}

} // namespace

std::string appVersionString()
{
    return TEF_DECK_VERSION;
}

TargetPlatform currentHostPlatform()
{
#if defined(__ANDROID__)
    return TargetPlatform::Android;
#elif defined(__APPLE__)
    return TargetPlatform::MacOS;
#elif defined(_WIN32)
    return TargetPlatform::Windows;
#else
    return TargetPlatform::Linux;
#endif
}

std::string normalizeVersionString(const std::string& raw)
{
    std::string s = trimAscii(raw);
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) {
        s.erase(0, 1);
    }
    return s;
}

SemVer parseSemVer(const std::string& raw)
{
    SemVer out;
    std::string s = normalizeVersionString(raw);
    if (s.empty()) {
        return out;
    }
    const size_t plus = s.find('+');
    if (plus != std::string::npos) {
        s.erase(plus);
    }

    std::string core = s;
    std::string pre;
    const size_t dash = s.find('-');
    if (dash != std::string::npos) {
        core = s.substr(0, dash);
        pre = toLowerAscii(s.substr(dash + 1));
    }

    const size_t d1 = core.find('.');
    if (d1 == std::string::npos) {
        return out;
    }
    const size_t d2 = core.find('.', d1 + 1);
    std::string p0 = core.substr(0, d1);
    std::string p1 = (d2 == std::string::npos) ? core.substr(d1 + 1)
                                               : core.substr(d1 + 1, d2 - d1 - 1);
    std::string p2 = (d2 == std::string::npos) ? "0" : core.substr(d2 + 1);
    if (p2.find('.') != std::string::npos) {
        return out;
    }

    if (!parseNonNegInt(p0, &out.major) || !parseNonNegInt(p1, &out.minor) ||
        !parseNonNegInt(p2, &out.patch)) {
        return SemVer {};
    }

    if (!pre.empty() && pre != "debug") {
        out.is_prerelease = true;
        const size_t dot = pre.find('.');
        if (dot != std::string::npos) {
            out.prerelease_kind = pre.substr(0, dot);
            int num = 0;
            if (parseNonNegInt(pre.substr(dot + 1), &num)) {
                out.prerelease_num = num;
            }
        } else {
            size_t split = pre.size();
            while (split > 0 && std::isdigit(static_cast<unsigned char>(pre[split - 1]))) {
                --split;
            }
            out.prerelease_kind = pre.substr(0, split);
            int num = 0;
            if (split < pre.size() && parseNonNegInt(pre.substr(split), &num)) {
                out.prerelease_num = num;
            }
        }
    }

    out.valid = true;
    return out;
}

int compareSemVer(const std::string& a, const std::string& b)
{
    const SemVer va = parseSemVer(a);
    const SemVer vb = parseSemVer(b);

    auto cmpInt = [](int x, int y) { return (x > y) ? 1 : ((x < y) ? -1 : 0); };

    if (!va.valid && !vb.valid) return 0;
    if (!va.valid) return -1;
    if (!vb.valid) return 1;

    if (va.major != vb.major) return cmpInt(va.major, vb.major);
    if (va.minor != vb.minor) return cmpInt(va.minor, vb.minor);
    if (va.patch != vb.patch) return cmpInt(va.patch, vb.patch);

    if (va.is_prerelease != vb.is_prerelease) {
        return va.is_prerelease ? -1 : 1;
    }
    if (!va.is_prerelease) {
        return 0;
    }

    const int ra = prereleaseRank(va.prerelease_kind);
    const int rb = prereleaseRank(vb.prerelease_kind);
    if (ra != rb) return cmpInt(ra, rb);
    if (va.prerelease_kind != vb.prerelease_kind) {
        return va.prerelease_kind < vb.prerelease_kind ? -1 : 1;
    }
    return cmpInt(va.prerelease_num, vb.prerelease_num);
}

bool isOfficialReleaseUrl(const std::string& url)
{
    constexpr std::string_view kRelPrefix = "https://github.com/wwek/tef-deck/releases";
    constexpr std::string_view kApiPrefix =
        "https://api.github.com/repos/wwek/tef-deck/releases";

    auto matchesPrefix = [&](std::string_view prefix) -> bool {
        return url.size() >= prefix.size() &&
               url.compare(0, prefix.size(), prefix.data(), prefix.size()) == 0 &&
               (url.size() == prefix.size() || url[prefix.size()] == '/');
    };

    const bool match_rel = matchesPrefix(kRelPrefix);
    const bool match_api = matchesPrefix(kApiPrefix);
    if (!match_rel && !match_api) {
        return false;
    }

    for (unsigned char ch : url) {
        if (ch <= 0x20 || ch >= 0x7F || ch == '"' || ch == '\'' || ch == '`' || ch == '<' ||
            ch == '>' || ch == ';' || ch == '\\' || ch == '?' || ch == '#' || ch == '@') {
            return false;
        }
    }

    // Block path traversal ("..", ".", and percent-encoded dot/slash/backslash/NUL).
    if (url.find("..") != std::string::npos) {
        return false;
    }
    const std::string lower = toLowerAscii(url);
    if (lower.find("%2e") != std::string::npos || lower.find("%2f") != std::string::npos ||
        lower.find("%5c") != std::string::npos || lower.find("%00") != std::string::npos) {
        return false;
    }

    const size_t path_start = match_rel ? kRelPrefix.size() : kApiPrefix.size();
    size_t pos = path_start;
    while (pos < url.size()) {
        if (url[pos] == '/') {
            ++pos;
            continue;
        }
        size_t next = url.find('/', pos);
        if (next == std::string::npos) {
            next = url.size();
        }
        const std::string_view seg(url.data() + pos, next - pos);
        if (seg == "." || seg == "..") {
            return false;
        }
        pos = next;
    }
    return true;
}

std::string buildMirrorUrl(const std::string& template_str, const std::string& official_url)
{
    const std::string tpl = trimAscii(template_str);
    if (tpl.size() < 12 || tpl.size() > 400 || official_url.empty() || official_url.size() > 600) {
        return {};
    }
    if (tpl.rfind("https://", 0) != 0) {
        return {};
    }
    for (unsigned char ch : tpl) {
        if (ch <= 0x20 || ch >= 0x7F || ch == '"' || ch == '\'' || ch == '`' || ch == '<' ||
            ch == '>' || ch == ';' || ch == '\\') {
            return {};
        }
    }
    // Validate mirror host authority (no empty host, no userinfo '@', no placeholder in host).
    const size_t auth_start = 8; // after "https://"
    size_t auth_end = tpl.find_first_of("/?#", auth_start);
    if (auth_end == std::string::npos) {
        auth_end = tpl.size();
    }
    const std::string authority = tpl.substr(auth_start, auth_end - auth_start);
    if (authority.empty() || authority.find('@') != std::string::npos ||
        authority.find('{') != std::string::npos || authority.find('}') != std::string::npos ||
        authority.front() == '.' || authority.back() == '.' || authority.front() == '-') {
        return {};
    }
    bool has_dot = false;
    for (unsigned char ch : authority) {
        const bool ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                        (ch >= '0' && ch <= '9') || ch == '.' || ch == '-' || ch == ':' ||
                        ch == '[' || ch == ']';
        if (!ok) {
            return {};
        }
        if (ch == '.') {
            has_dot = true;
        }
    }
    if (!has_dot && authority != "localhost") {
        return {};
    }
    if (!isOfficialReleaseUrl(official_url)) {
        return {};
    }

    std::string out;
    if (tpl.find("{url}") != std::string::npos || tpl.find("{urlenc}") != std::string::npos) {
        int placeholders = 0;
        out.reserve(tpl.size() + official_url.size() + 32);
        size_t i = 0;
        while (i < tpl.size()) {
            if (tpl.compare(i, 5, "{url}") == 0) {
                if (++placeholders > 2) return {};
                out += official_url;
                i += 5;
            } else if (tpl.compare(i, 8, "{urlenc}") == 0) {
                if (++placeholders > 2) return {};
                out += percentEncodeUrl(official_url);
                i += 8;
            } else {
                out.push_back(tpl[i++]);
            }
        }
    } else {
        out = tpl;
        if (!out.empty() && out.back() != '/') {
            out.push_back('/');
        }
        out += official_url;
    }

    if (out.rfind("https://", 0) != 0) {
        return {};
    }
    return out;
}

std::string sha256Hex(const uint8_t* data, size_t len)
{
    Sha256Hasher h;
    if (data != nullptr && len > 0) {
        h.update(data, len);
    }
    return h.finalHex();
}

std::string sha256Hex(const std::string& data)
{
    return sha256Hex(reinterpret_cast<const uint8_t*>(data.data()), data.size());
}

bool sha256FileHex(const std::string& path, std::string* out_hex)
{
    if (out_hex == nullptr) {
        return false;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    Sha256Hasher h;
    char buf[16384];
    while (in.good()) {
        in.read(buf, sizeof(buf));
        const std::streamsize got = in.gcount();
        if (got > 0) {
            h.update(reinterpret_cast<const uint8_t*>(buf), static_cast<size_t>(got));
        }
    }
    *out_hex = h.finalHex();
    return true;
}

std::string checksumForAsset(const std::string& sums_text, const std::string& asset_name)
{
    if (sums_text.empty() || asset_name.empty()) {
        return {};
    }
    size_t pos = 0;
    while (pos < sums_text.size()) {
        size_t end = sums_text.find('\n', pos);
        if (end == std::string::npos) {
            end = sums_text.size();
        }
        std::string line = sums_text.substr(pos, end - pos);
        pos = end + 1;
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        if (line.size() < 66) {
            continue;
        }
        const std::string hash = line.substr(0, 64);
        if (!isValidSha256Hex(hash)) {
            continue;
        }
        if (line[64] != ' ' && line[64] != '\t') {
            continue;
        }
        size_t name_start = 65;
        while (name_start < line.size() && (line[name_start] == ' ' || line[name_start] == '\t')) {
            ++name_start;
        }
        if (name_start < line.size() && line[name_start] == '*') {
            ++name_start;
        }
        const std::string name = line.substr(name_start);
        if (name == asset_name) {
            return toLowerAscii(hash);
        }
    }
    return {};
}

bool resolveExpectedChecksum(const std::string& sums_text, const std::string& asset_name,
                             const std::string& api_digest, std::string* out_hex)
{
    if (out_hex == nullptr) {
        return false;
    }
    out_hex->clear();
    const std::string from_sums = checksumForAsset(sums_text, asset_name);
    std::string from_api = toLowerAscii(trimAscii(api_digest));
    if (from_api.rfind("sha256:", 0) == 0) {
        from_api = from_api.substr(7);
    }
    if (!isValidSha256Hex(from_api)) {
        from_api.clear();
    }

    if (!from_sums.empty() && !from_api.empty() && from_sums != from_api) {
        // Conflicting hashes between SHA256SUMS.txt and API digest: refuse package.
        return false;
    }
    const std::string chosen = !from_sums.empty() ? from_sums : from_api;
    if (chosen.empty()) {
        return false;
    }
    *out_hex = chosen;
    return true;
}

bool parseLatestReleaseJson(const std::string& json_body, TargetPlatform platform,
                            ReleaseInfo* out)
{
    if (out == nullptr || json_body.empty()) {
        return false;
    }
    json root;
    try {
        root = json::parse(json_body);
    } catch (...) {
        return false;
    }
    if (!root.is_object()) {
        return false;
    }
    if (root.value("draft", false)) {
        return false;
    }

    const std::string tag = trimAscii(root.value("tag_name", ""));
    const SemVer parsed = parseSemVer(tag);
    if (!parsed.valid) {
        return false;
    }

    ReleaseInfo info;
    info.tag = tag;
    info.version = normalizeVersionString(tag);
    info.notes = root.value("body", "");
    info.prerelease = root.value("prerelease", false) || parsed.is_prerelease;

    const std::string html = trimAscii(root.value("html_url", ""));
    info.html_url = isOfficialReleaseUrl(html) ? html : std::string(kReleasesPageUrl);
    info.download_url = info.html_url;

    int best_score = -1;
    if (root.contains("assets") && root["assets"].is_array()) {
        for (const auto& asset : root["assets"]) {
            if (!asset.is_object()) {
                continue;
            }
            const std::string name = asset.value("name", "");
            const std::string url = trimAscii(asset.value("browser_download_url", ""));
            if (name.empty() || !isOfficialReleaseUrl(url)) {
                continue;
            }
            if (toLowerAscii(name) == "sha256sums.txt") {
                info.sha256sums_url = url;
                continue;
            }
            const int score = scoreAssetForPlatform(name, platform);
            if (score > best_score) {
                best_score = score;
                info.asset_name = name;
                info.download_url = url;
                info.asset_size = asset.value("size", int64_t {0});
                info.asset_digest = parseApiDigest(asset.value("digest", ""));
            }
        }
    }

    *out = std::move(info);
    return true;
}

bool shouldAutoCheckUpdates(const UpdatePrefs& prefs, int64_t now_epoch_sec)
{
    if (!prefs.auto_check_updates) {
        return false;
    }
    if (prefs.last_check_epoch <= 0) {
        return true;
    }
    if (now_epoch_sec < prefs.last_check_epoch) {
        return true;
    }
    return (now_epoch_sec - prefs.last_check_epoch) >= kUpdateCheckIntervalSec;
}

bool shouldNotifyUpdate(const std::string& current_version, const ReleaseInfo& release,
                        const UpdatePrefs& prefs, bool manual)
{
    if (compareSemVer(release.version, current_version) <= 0) {
        return false;
    }
    if (!manual && !prefs.skipped_version.empty()) {
        if (compareSemVer(release.version, prefs.skipped_version) == 0) {
            return false;
        }
    }
    return true;
}

bool fetchLatestReleaseJson(const std::string& user_agent, const UpdatePrefs& prefs,
                            std::string* out_body, std::string* out_error)
{
    if (out_body == nullptr) {
        return false;
    }
    out_body->clear();
    if (out_error != nullptr) {
        out_error->clear();
    }

    std::string safe_ua = "TEFDeck/";
    for (unsigned char ch : user_agent) {
        if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') ||
            ch == '.' || ch == '-' || ch == '_' || ch == '/') {
            safe_ua.push_back(static_cast<char>(ch));
        }
    }
    if (safe_ua == "TEFDeck/") {
        safe_ua += appVersionString();
    }

    const std::string mirror = buildMirrorUrl(prefs.mirror_template, kLatestReleaseApiUrl);

    if (prefs.update_source == UpdateSource::MirrorOnly) {
        if (mirror.empty()) {
            if (out_error) *out_error = "No valid HTTPS mirror template configured";
            return false;
        }
        return fetchHttpsUrl(mirror, safe_ua, out_body, out_error);
    }

    std::string primary_err;
    if (fetchHttpsUrl(kLatestReleaseApiUrl, safe_ua, out_body, &primary_err)) {
        return true;
    }

    if (prefs.update_source == UpdateSource::Auto && !mirror.empty()) {
        std::string mirror_err;
        if (fetchHttpsUrl(mirror, safe_ua, out_body, &mirror_err)) {
            return true;
        }
        if (out_error) {
            *out_error = primary_err + " (mirror: " + mirror_err + ")";
        }
        return false;
    }

    if (out_error) {
        *out_error = primary_err;
    }
    return false;
}

} // namespace tefconsole::engine
