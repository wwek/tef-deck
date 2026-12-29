#include "tefconsole/protocol/rds.h"

#include <algorithm>
#include <cstdio>

namespace tefconsole::protocol {
namespace {

const char* const kPtyTable[32] = {
    "None", "News", "Current Affairs", "Information",
    "Sport", "Education", "Drama", "Culture",
    "Science", "Varied", "Pop Music", "Rock Music",
    "Easy Listening", "Light Classical", "Serious Classical", "Other Music",
    "Weather", "Finance", "Children's", "Social Affairs",
    "Religion", "Phone In", "Travel", "Leisure",
    "Jazz Music", "Country Music", "National Music", "Oldies Music",
    "Folk Music", "Documentary", "Alarm Test", "Alarm",
};

bool isPrintableRds(uint8_t code)
{
    return code >= 0x20 && code <= 0x7e;
}

} // namespace

RdsDecoder::RdsDecoder()
{
    reset();
}

void RdsDecoder::reset()
{
    pi_ = -1;
    pty_ = -1;
    tp_ = false;
    ta_ = false;
    ms_ = false;
    ps_chars_.fill(' ');
    rt_chars_.fill(' ');
    ps_ready_ = false;
    rt_ready_ = false;
    rt_flag_ = -1;
    ps_.clear();
    rt_.clear();
    pty_label_.clear();
    af_.clear();
}

void RdsDecoder::setPi(uint32_t pi)
{
    pi_ = static_cast<int>(pi & 0xFFFFU);
}

bool RdsDecoder::putPsChar(int pos, uint8_t code, RdsChanges& changed)
{
    if (pos < 0 || pos >= static_cast<int>(ps_chars_.size())) {
        return false;
    }
    char ch = isPrintableRds(code) ? static_cast<char>(code) : ' ';
    if (ps_chars_[static_cast<size_t>(pos)] != ch) {
        ps_chars_[static_cast<size_t>(pos)] = ch;
        ps_ready_ = true;
        changed.ps = true;
        return true;
    }
    return false;
}

bool RdsDecoder::putRtChar(int pos, uint8_t code, RdsChanges& changed)
{
    if (pos < 0 || pos >= static_cast<int>(rt_chars_.size())) {
        return false;
    }
    char ch = isPrintableRds(code) ? static_cast<char>(code) : ' ';
    if (rt_chars_[static_cast<size_t>(pos)] != ch) {
        rt_chars_[static_cast<size_t>(pos)] = ch;
        rt_ready_ = true;
        changed.rt = true;
        return true;
    }
    return false;
}

void RdsDecoder::refreshStrings()
{
    auto trimSpaces = [](const std::array<char, 8>& chars) {
        std::string out(chars.data(), chars.size());
        while (!out.empty() && out.back() == ' ') {
            out.pop_back();
        }
        return out;
    };
    ps_ = trimSpaces(ps_chars_);
    std::string rt(rt_chars_.data(), rt_chars_.size());
    while (!rt.empty() && rt.back() == ' ') {
        rt.pop_back();
    }
    rt_ = std::move(rt);
    if (pty_ >= 0 && pty_ < 32) {
        pty_label_ = kPtyTable[pty_];
    } else {
        pty_label_.clear();
    }
}

RdsChanges RdsDecoder::group(const RdsGroup& grp)
{
    RdsChanges changed;
    const int b = grp.b;
    const int c = grp.c;
    const int d = grp.d;
    const int err = grp.err;

    const int group_type = (b >> 12) & 0x0F;
    const bool version_b = ((b >> 11) & 1) == 1;

    const bool b_clean = (err & 0x03) == 0;
    const bool c_clean = ((err >> 2) & 0x03) == 0;
    const bool d_clean = ((err >> 4) & 0x03) == 0;

    if (b_clean) {
        const int pty = (b >> 5) & 0x1F;
        if (pty != pty_) {
            pty_ = pty;
            changed.pty = true;
        }
        const bool tp = ((b >> 10) & 1) == 1;
        if (tp != tp_) {
            tp_ = tp;
            changed.tp = true;
        }
    }

    switch (group_type) {
    case 0: {
        if (b_clean) {
            const bool ta = ((b >> 4) & 1) == 1;
            if (ta != ta_) {
                ta_ = ta;
                changed.ta = true;
            }
            const bool ms = ((b >> 3) & 1) == 1;
            if (ms != ms_) {
                ms_ = ms;
                changed.ms = true;
            }
        }
        const int pos = 2 * (b & 3);
        if (d_clean) {
            putPsChar(pos, static_cast<uint8_t>((d >> 8) & 0xFF), changed);
            putPsChar(pos + 1, static_cast<uint8_t>(d & 0xFF), changed);
        }
        if (!version_b && b_clean && c_clean) {
            uint8_t af1 = static_cast<uint8_t>((c >> 8) & 0xFF);
            uint8_t af2 = static_cast<uint8_t>(c & 0xFF);
            for (uint8_t code : {af1, af2}) {
                if (code == 0 || code == 250) {
                    continue;
                }
                if (std::find(af_.begin(), af_.end(), code) == af_.end()) {
                    af_.push_back(code);
                }
            }
        }
        break;
    }
    case 2: {
        const int flag = (b >> 4) & 1;
        if (rt_flag_ != -1 && flag != rt_flag_ && rt_ready_) {
            rt_chars_.fill(' ');
            rt_ready_ = false;
            changed.rt = true;
        }
        rt_flag_ = flag;
        if (b_clean) {
            int pos = 4 * (b & 15);
            if (!version_b) {
                if (c_clean) {
                    putRtChar(pos, static_cast<uint8_t>((c >> 8) & 0xFF), changed);
                    putRtChar(pos + 1, static_cast<uint8_t>(c & 0xFF), changed);
                }
                pos += 2;
            } else {
                pos = 2 * (b & 15);
            }
            if (d_clean) {
                putRtChar(pos, static_cast<uint8_t>((d >> 8) & 0xFF), changed);
                putRtChar(pos + 1, static_cast<uint8_t>(d & 0xFF), changed);
            }
        }
        break;
    }
    default:
        break;
    }

    if (changed.pty || changed.tp || changed.ta || changed.ms || changed.ps || changed.rt) {
        refreshStrings();
    }
    return changed;
}

const char* RdsDecoder::ptyName(int pty)
{
    if (pty < 0 || pty >= 32) {
        return "";
    }
    return kPtyTable[pty];
}

int RdsDecoder::afToFreqKhz(uint8_t code)
{
    if (code >= 1 && code <= 204) {
        return 87500 + (static_cast<int>(code) - 1) * 10;
    }
    return -1;
}

} // namespace tefconsole::protocol
