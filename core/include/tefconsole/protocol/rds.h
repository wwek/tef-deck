#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace tefconsole::protocol {

struct RdsGroup {
    uint16_t b = 0;
    uint16_t c = 0;
    uint16_t d = 0;
    uint8_t err = 0;
};

struct RdsChanges {
    bool pi = false;
    bool pty = false;
    bool tp = false;
    bool ta = false;
    bool ms = false;
    bool ps = false;
    bool rt = false;
    bool ecc = false;
    bool ct = false;
    bool rtplus = false;
};

struct RdsRtPlusTag {
    uint8_t content_type = 0;
    uint8_t start = 0;
    uint8_t length = 0; // actual character count (raw_len + 1)
};

// RDS group decoder mirroring the firmware R frame (blocks B/C/D + error map),
// extended with Group 1A (ECC), Group 3A + ODA RT+ (11A/etc.), and Group 4A (CT).
class RdsDecoder {
public:
    RdsDecoder();

    void reset();
    RdsChanges group(const RdsGroup& group);
    void setPi(uint32_t pi);

    int pi() const { return pi_; }
    int pty() const { return pty_; }
    int ecc() const { return ecc_; }
    bool tp() const { return tp_; }
    bool ta() const { return ta_; }
    bool ms() const { return ms_; }
    bool psReady() const { return ps_ready_; }
    bool rtReady() const { return rt_ready_; }
    bool ctValid() const { return ct_valid_; }
    int ctOffsetMinutes() const { return ct_offset_min_; }
    bool rtPlusActive() const { return rtplus_active_; }
    bool rtPlusRunning() const { return rtplus_running_; }

    const std::string& ps() const { return ps_; }
    const std::string& rt() const { return rt_; }
    const std::string& ptyLabel() const { return pty_label_; }
    const std::string& eccEntity() const { return ecc_entity_; }
    const std::string& ctUtc() const { return ct_utc_; }
    const std::string& ctLocal() const { return ct_local_; }
    const std::string& rtPlusTitle() const { return rtplus_title_; }
    const std::string& rtPlusArtist() const { return rtplus_artist_; }
    const std::string& rtPlusAlbum() const { return rtplus_album_; }
    const std::string& rtPlusStation() const { return rtplus_station_; }
    const std::string& rtPlusProgramme() const { return rtplus_programme_; }
    const std::vector<uint8_t>& afCodes() const { return af_; }

    static const char* ptyName(int pty);
    static int afToFreqKhz(uint8_t code);
    // Resolve broadcast DXCC Entity / Region from PI high nibble + Group 1A ECC.
    static std::string eccEntityName(int pi, int ecc);
    // Human-readable RT+ content class label (IEC 62106 / RDS Forum RT+).
    static const char* rtPlusClassName(uint8_t content_type);

private:
    bool putPsChar(int pos, uint8_t code, RdsChanges& changed);
    bool putRtChar(int pos, uint8_t code, RdsChanges& changed);
    void refreshStrings();
    void refreshEccEntity();
    bool applyRtPlusTags();

    int pi_ = -1;
    int pty_ = -1;
    int ecc_ = -1;
    bool tp_ = false;
    bool ta_ = false;
    bool ms_ = false;
    std::array<char, 8> ps_chars_ {};
    std::array<char, 64> rt_chars_ {};
    bool ps_ready_ = false;
    bool rt_ready_ = false;
    int rt_flag_ = -1;
    std::string ps_;
    std::string rt_;
    std::string pty_label_;
    std::string ecc_entity_;
    std::vector<uint8_t> af_;

    // Group 4A Clock Time (CT).
    bool ct_valid_ = false;
    int ct_offset_min_ = 0;
    std::string ct_utc_;
    std::string ct_local_;

    // Group 3A + ODA RT+ (AID = 0x4BD7).
    bool rtplus_active_ = false;
    int rtplus_group_type_ = -1;
    bool rtplus_group_ver_b_ = false;
    int rtplus_toggle_ = -1;
    bool rtplus_running_ = false;
    RdsRtPlusTag rtplus_tag1_ {};
    RdsRtPlusTag rtplus_tag2_ {};
    std::string rtplus_title_;
    std::string rtplus_artist_;
    std::string rtplus_album_;
    std::string rtplus_station_;
    std::string rtplus_programme_;
};

} // namespace tefconsole::protocol
