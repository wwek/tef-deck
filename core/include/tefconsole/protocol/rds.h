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
};

// RDS group decoder mirroring the firmware R frame (blocks B/C/D + error map).
class RdsDecoder {
public:
    RdsDecoder();

    void reset();
    RdsChanges group(const RdsGroup& group);
    void setPi(uint32_t pi);

    int pi() const { return pi_; }
    int pty() const { return pty_; }
    bool tp() const { return tp_; }
    bool ta() const { return ta_; }
    bool ms() const { return ms_; }
    bool psReady() const { return ps_ready_; }
    bool rtReady() const { return rt_ready_; }

    const std::string& ps() const { return ps_; }
    const std::string& rt() const { return rt_; }
    const std::string& ptyLabel() const { return pty_label_; }
    const std::vector<uint8_t>& afCodes() const { return af_; }

    static const char* ptyName(int pty);
    static int afToFreqKhz(uint8_t code);

private:
    bool putPsChar(int pos, uint8_t code, RdsChanges& changed);
    bool putRtChar(int pos, uint8_t code, RdsChanges& changed);
    void refreshStrings();

    int pi_ = -1;
    int pty_ = -1;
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
    std::vector<uint8_t> af_;
};

} // namespace tefconsole::protocol
