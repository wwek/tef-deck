#include "tefdeck/engine/server_profiles.h"

#include "tefdeck/audio/net_audio_receiver.h"
#include "tefdeck/io/tcp_transport.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <fstream>

#ifndef _WIN32
#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace tefdeck::engine {
namespace {

uint64_t nowEpochMs()
{
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch())
            .count());
}

std::string trimText(const std::string& value)
{
    size_t b = 0;
    while (b < value.size() && std::isspace(static_cast<unsigned char>(value[b]))) {
        ++b;
    }
    size_t e = value.size();
    while (e > b && std::isspace(static_cast<unsigned char>(value[e - 1]))) {
        --e;
    }
    return value.substr(b, e - b);
}

} // namespace

ServerProfileStore::ServerProfileStore() = default;

std::string ServerProfileStore::nextId()
{
    ++id_seq_;
    return "srv_" + std::to_string(nowEpochMs()) + "_" + std::to_string(id_seq_);
}

void ServerProfileStore::normalizeProfile(ServerProfile* profile)
{
    profile->host = trimText(profile->host);
    // Allow users pasting "host:port" directly into the host field.
    std::string parsed_host;
    uint16_t parsed_port = profile->port > 0 ? profile->port : static_cast<uint16_t>(7373);
    if (!profile->host.empty() &&
        io::TcpTransport::parseEndpoint(profile->host, &parsed_host, &parsed_port,
                                        parsed_port)) {
        profile->host = parsed_host;
        profile->port = parsed_port;
    }
    if (profile->port == 0) {
        profile->port = 7373;
    }
    profile->name = trimText(profile->name);
    if (profile->name.empty() && !profile->host.empty()) {
        profile->name = profile->host + ":" + std::to_string(profile->port);
    }
    profile->note = trimText(profile->note);
    profile->audio_stream_url = trimText(profile->audio_stream_url);
    {
        std::string m = trimText(profile->audio_mode);
        for (char& c : m) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (m != "http_pull" && m != "rtp_push" && m != "ws_pull") {
            m = "none";
        }
        profile->audio_mode = m;
    }
    // Migrate legacy ESP32 HTTP /audio profiles to ws://<host>/ws/audio.
    if (profile->audio_mode == "http_pull" && !profile->host.empty()) {
        const std::string default_http = audio::defaultHttpAudioUrlForHost(profile->host);
        std::string lower_url = profile->audio_stream_url;
        for (char& c : lower_url) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        std::string lower_default = default_http;
        for (char& c : lower_default) {
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        if (profile->audio_stream_url.empty() || lower_url == lower_default) {
            profile->audio_mode = "ws_pull";
            profile->audio_stream_url = audio::defaultWsAudioUrlForHost(profile->host);
        }
    } else if (profile->audio_mode == "ws_pull" && profile->audio_stream_url.empty()) {
        profile->audio_stream_url = audio::defaultWsAudioUrlForHost(profile->host);
    }
    if (profile->rtp_port == 0) {
        profile->rtp_port = 5004;
    }
    if (profile->last_rtt_ms < -1) {
        profile->last_rtt_ms = -1;
    }
}

bool ServerProfileStore::addProfile(ServerProfile profile, std::string* out_id)
{
    normalizeProfile(&profile);
    if (profile.host.empty()) {
        return false;
    }
    if (profile.id.empty()) {
        profile.id = nextId();
    }
    for (const ServerProfile& existing : profiles_) {
        if (existing.id == profile.id) {
            return false;
        }
    }
    if (out_id != nullptr) {
        *out_id = profile.id;
    }
    profiles_.push_back(std::move(profile));
    return true;
}

bool ServerProfileStore::updateProfile(const ServerProfile& raw_profile)
{
    ServerProfile profile = raw_profile;
    normalizeProfile(&profile);
    if (profile.id.empty() || profile.host.empty()) {
        return false;
    }
    for (ServerProfile& existing : profiles_) {
        if (existing.id == profile.id) {
            existing = std::move(profile);
            return true;
        }
    }
    return false;
}

bool ServerProfileStore::removeProfile(const std::string& id)
{
    for (size_t i = 0; i < profiles_.size(); ++i) {
        if (profiles_[i].id == id) {
            profiles_.erase(profiles_.begin() + static_cast<long>(i));
            return true;
        }
    }
    return false;
}

ServerProfile* ServerProfileStore::findProfile(const std::string& id)
{
    for (ServerProfile& item : profiles_) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

const ServerProfile* ServerProfileStore::findProfile(const std::string& id) const
{
    for (const ServerProfile& item : profiles_) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

bool ServerProfileStore::touchConnected(const std::string& id, int rtt_ms)
{
    for (size_t i = 0; i < profiles_.size(); ++i) {
        if (profiles_[i].id == id) {
            profiles_[i].last_connected_ms = nowEpochMs();
            if (rtt_ms >= 0) {
                profiles_[i].last_rtt_ms = rtt_ms;
            }
            if (i > 0) {
                ServerProfile moved = std::move(profiles_[i]);
                profiles_.erase(profiles_.begin() + static_cast<long>(i));
                profiles_.insert(profiles_.begin(), std::move(moved));
            }
            return true;
        }
    }
    return false;
}

bool ServerProfileStore::load(const std::string& path)
{
    profiles_.clear();
    id_seq_ = 0;
    std::ifstream in(path);
    if (!in) {
        return false;
    }
    try {
        nlohmann::json root;
        in >> root;
        if (!root.is_object() || !root.contains("profiles") ||
            !root["profiles"].is_array()) {
            return false;
        }
        for (const auto& entry : root["profiles"]) {
            if (!entry.is_object()) {
                continue;
            }
            ServerProfile profile;
            profile.id = trimText(entry.value("id", std::string()));
            profile.name = entry.value("name", std::string());
            profile.host = entry.value("host", std::string());
            const int port_raw = entry.value("port", 7373);
            profile.port = static_cast<uint16_t>(std::clamp(port_raw, 1, 65535));
            profile.password = entry.value("password", std::string());
            profile.guest_only = entry.value("guest_only", false);
            profile.auto_reconnect = entry.value("auto_reconnect", true);
            profile.note = entry.value("note", std::string());
            profile.audio_mode = entry.value("audio_mode", std::string("none"));
            profile.audio_stream_url = entry.value("audio_stream_url", std::string());
            const int rtp_raw = entry.value("rtp_port", 5004);
            profile.rtp_port = static_cast<uint16_t>(std::clamp(rtp_raw, 1, 65535));
            const long long last_ms = entry.value("last_connected_ms", 0LL);
            profile.last_connected_ms = last_ms > 0 ? static_cast<uint64_t>(last_ms) : 0;
            profile.last_rtt_ms = entry.value("last_rtt_ms", -1);
            normalizeProfile(&profile);
            if (profile.host.empty()) {
                continue;
            }
            if (profile.id.empty()) {
                profile.id = nextId();
            }
            profiles_.push_back(std::move(profile));
        }
    } catch (...) {
        profiles_.clear();
        return false;
    }
    return true;
}

bool ServerProfileStore::save(const std::string& path, bool include_passwords) const
{
    nlohmann::json root;
    root["version"] = 1;
    nlohmann::json arr = nlohmann::json::array();
    for (const ServerProfile& p : profiles_) {
        arr.push_back({
            {"id", p.id},
            {"name", p.name},
            {"host", p.host},
            {"port", p.port},
            {"password", include_passwords ? p.password : std::string()},
            {"guest_only", p.guest_only},
            {"auto_reconnect", p.auto_reconnect},
            {"note", p.note},
            {"audio_mode", p.audio_mode},
            {"audio_stream_url", p.audio_stream_url},
            {"rtp_port", p.rtp_port},
            {"last_connected_ms", p.last_connected_ms},
            {"last_rtt_ms", p.last_rtt_ms},
        });
    }
    root["profiles"] = arr;
    const std::string payload = root.dump(2) + "\n";

#ifndef _WIN32
    // Atomic write with 0600 created up-front to eliminate permission races and truncation corruption.
    const std::string tmp_path = path + ".tmp";
    const mode_t mode = include_passwords ? (S_IRUSR | S_IWUSR) : (S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
    int fd = ::open(tmp_path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (fd < 0) {
        return false;
    }
    size_t written = 0;
    while (written < payload.size()) {
        ssize_t n = ::write(fd, payload.data() + written, payload.size() - written);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            ::close(fd);
            ::unlink(tmp_path.c_str());
            return false;
        }
        written += static_cast<size_t>(n);
    }
    (void)::fsync(fd);
    ::close(fd);
    if (::rename(tmp_path.c_str(), path.c_str()) != 0) {
        ::unlink(tmp_path.c_str());
        return false;
    }
    return true;
#else
    std::ofstream out(path, std::ios::trunc);
    if (!out) {
        return false;
    }
    out.write(payload.data(), static_cast<std::streamsize>(payload.size()));
    out.flush();
    return static_cast<bool>(out);
#endif
}

} // namespace tefdeck::engine
