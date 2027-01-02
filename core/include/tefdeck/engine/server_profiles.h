#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tefdeck::engine {

struct ServerProfile {
    std::string id;
    std::string name;
    std::string host;
    uint16_t port = 7373;
    std::string password;
    bool guest_only = false;
    bool auto_reconnect = true;
    std::string note;
    std::string audio_mode = "none"; // "none", "ws_pull", "http_pull", "rtp_push"
    std::string audio_stream_url;
    uint16_t rtp_port = 5004;
    uint64_t last_connected_ms = 0;
    int last_rtt_ms = -1;
};

// Multi-server XDR TCP profile store with local JSON persistence.
// Shared schema across Desktop and Android apps.
class ServerProfileStore {
public:
    ServerProfileStore();

    const std::vector<ServerProfile>& profiles() const { return profiles_; }
    bool addProfile(ServerProfile profile, std::string* out_id = nullptr);
    bool updateProfile(const ServerProfile& profile);
    bool removeProfile(const std::string& id);
    ServerProfile* findProfile(const std::string& id);
    const ServerProfile* findProfile(const std::string& id) const;

    // Record successful connection timestamp and RTT, promoting item to recent order.
    bool touchConnected(const std::string& id, int rtt_ms);

    bool load(const std::string& path);
    // When include_passwords is false, password fields are stripped (safe for export/share).
    bool save(const std::string& path, bool include_passwords = true) const;

private:
    std::string nextId();
    void normalizeProfile(ServerProfile* profile);

    std::vector<ServerProfile> profiles_;
    uint64_t id_seq_ = 0;
};

} // namespace tefdeck::engine
