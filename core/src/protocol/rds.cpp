#include "tefconsole/protocol/rds.h"

#include <algorithm>
#include <cmath>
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

constexpr uint16_t kOdaAidRtPlus = 0x4BD7;

bool isPrintableRds(uint8_t code)
{
    return code >= 0x20 && code <= 0x7e;
}

std::string trimWhitespace(std::string s)
{
    while (!s.empty() && s.back() == ' ') s.pop_back();
    size_t b = 0;
    while (b < s.size() && s[b] == ' ') ++b;
    return s.substr(b);
}

// Convert Modified Julian Date (MJD) to Gregorian calendar date (IEC 62106 Annex G).
bool mjdToYmd(int mjd, int* year, int* month, int* day)
{
    if (mjd < 40586 || mjd > 100001) { // 1969-12-31 .. ~2132 (1-day padding for timezone wrap)
        return false;
    }
    const int y_prime = static_cast<int>((static_cast<double>(mjd) - 15078.2) / 365.25);
    const int m_prime = static_cast<int>(
        (static_cast<double>(mjd) - 14956.1 - static_cast<int>(y_prime * 365.25)) / 30.6001);
    const int d = mjd - 14956 - static_cast<int>(y_prime * 365.25) -
                  static_cast<int>(m_prime * 30.6001);
    const int k = (m_prime == 14 || m_prime == 15) ? 1 : 0;
    const int y = y_prime + k + 1900;
    const int m = m_prime - 1 - k * 12;
    if (y < 1969 || y > 2150 || m < 1 || m > 12 || d < 1 || d > 31) {
        return false;
    }
    *year = y;
    *month = m;
    *day = d;
    return true;
}

struct EccEntry {
    uint8_t ecc;
    uint8_t pi_nibble;
    const char* entity;
};

// ITU / IEC 62106 Annex D Extended Country Code + PI country-code lookup (DXCC Entity / Region).
constexpr EccEntry kEccTable[] = {
    // Region 3 (Asia-Pacific): F0..F3
    {0xF0, 0x1, "Australia"},
    {0xF0, 0x2, "Australia"},
    {0xF0, 0x3, "Australia"},
    {0xF0, 0x4, "Australia"},
    {0xF0, 0x5, "Australia"},
    {0xF0, 0x6, "Australia"},
    {0xF0, 0x7, "Australia"},
    {0xF0, 0x8, "Australia"},
    {0xF0, 0x9, "Japan"},
    {0xF0, 0xA, "Japan"},
    {0xF0, 0xB, "New Zealand"},
    {0xF0, 0xC, "China"},
    {0xF0, 0xD, "China"},
    {0xF0, 0xE, "China"},
    {0xF0, 0xF, "Malaysia"},
    {0xF1, 0x2, "China (Hong Kong)"},
    {0xF1, 0x3, "Thailand"},
    {0xF1, 0x6, "Vietnam"},
    {0xF1, 0x7, "Singapore"},
    {0xF1, 0x8, "Philippines"},
    {0xF1, 0x9, "New Zealand"},
    {0xF1, 0xD, "China (Taiwan)"},
    {0xF1, 0xE, "South Korea"},
    {0xF2, 0x5, "India"},
    {0xF2, 0x7, "Indonesia"},
    {0xF2, 0x8, "China (Macao)"},
    // Region 1 (Europe / EMEA): E0..E4
    {0xE0, 0x1, "Germany"},
    {0xE0, 0x2, "Algeria"},
    {0xE0, 0x3, "Andorra"},
    {0xE0, 0x4, "Israel"},
    {0xE0, 0x5, "Italy"},
    {0xE0, 0x6, "Belgium"},
    {0xE0, 0x7, "Russia"},
    {0xE0, 0x9, "Albania"},
    {0xE0, 0xA, "Austria"},
    {0xE0, 0xB, "Hungary"},
    {0xE0, 0xC, "Malta"},
    {0xE0, 0xD, "Germany"},
    {0xE0, 0xE, "Egypt"},
    {0xE0, 0xF, "Greece"},
    {0xE1, 0x1, "Greece"},
    {0xE1, 0x2, "Cyprus"},
    {0xE1, 0x4, "Switzerland"},
    {0xE1, 0x5, "Jordan"},
    {0xE1, 0x6, "Finland"},
    {0xE1, 0x7, "Luxembourg"},
    {0xE1, 0x8, "Bulgaria"},
    {0xE1, 0x9, "Denmark"},
    {0xE1, 0xC, "United Kingdom"},
    {0xE1, 0xE, "Spain"},
    {0xE1, 0xF, "France"},
    {0xE2, 0x1, "Czechia"},
    {0xE2, 0x2, "Ireland"},
    {0xE2, 0x3, "Poland"},
    {0xE2, 0x4, "Romania"},
    {0xE2, 0x5, "Slovakia"},
    {0xE2, 0x8, "Portugal"},
    {0xE2, 0x9, "Norway"},
    {0xE2, 0xE, "Sweden"},
    {0xE3, 0x2, "Estonia"},
    {0xE3, 0x3, "Netherlands"},
    {0xE3, 0x4, "Switzerland"},
    {0xE3, 0x6, "Ukraine"},
    {0xE3, 0x8, "Croatia"},
    {0xE3, 0x9, "Latvia"},
    {0xE3, 0xA, "Lithuania"},
    {0xE3, 0xB, "Belarus"},
    {0xE3, 0xE, "Turkey"},
    {0xE4, 0x2, "Slovenia"},
    {0xE4, 0x6, "Serbia"},
    // Region 2 (Americas): A0..A6
    {0xA0, 0x1, "United States"},
    {0xA0, 0x2, "United States"},
    {0xA0, 0x3, "United States"},
    {0xA0, 0x4, "United States"},
    {0xA0, 0x5, "United States"},
    {0xA0, 0x6, "United States"},
    {0xA0, 0x7, "United States"},
    {0xA0, 0x8, "United States"},
    {0xA0, 0x9, "United States"},
    {0xA0, 0xA, "United States"},
    {0xA0, 0xB, "United States"},
    {0xA0, 0xC, "United States"},
    {0xA0, 0xD, "United States"},
    {0xA0, 0xE, "United States"},
    {0xA0, 0xF, "United States"},
    {0xA1, 0xB, "Canada"},
    {0xA1, 0xC, "Canada"},
    {0xA1, 0xD, "Canada"},
    {0xA1, 0xE, "Canada"},
    {0xA1, 0xF, "Canada"},
    {0xA2, 0xB, "Brazil"},
    {0xA2, 0xF, "Mexico"},
};

} // namespace

RdsDecoder::RdsDecoder()
{
    reset();
}

void RdsDecoder::reset()
{
    pi_ = -1;
    pty_ = -1;
    ecc_ = -1;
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
    ecc_entity_.clear();
    af_.clear();

    ct_valid_ = false;
    ct_offset_min_ = 0;
    ct_utc_.clear();
    ct_local_.clear();

    rtplus_active_ = false;
    rtplus_group_type_ = -1;
    rtplus_group_ver_b_ = false;
    rtplus_toggle_ = -1;
    rtplus_running_ = false;
    rtplus_tag1_ = {};
    rtplus_tag2_ = {};
    rtplus_title_.clear();
    rtplus_artist_.clear();
    rtplus_album_.clear();
    rtplus_station_.clear();
    rtplus_programme_.clear();
}

void RdsDecoder::setPi(uint32_t pi)
{
    pi_ = static_cast<int>(pi & 0xFFFFU);
    refreshEccEntity();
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

void RdsDecoder::refreshEccEntity()
{
    if (ecc_ > 0 && pi_ >= 0) {
        ecc_entity_ = eccEntityName(pi_, ecc_);
    } else {
        ecc_entity_.clear();
    }
}

bool RdsDecoder::applyRtPlusTags()
{
    if (!rtplus_active_ || !rt_ready_) {
        return false;
    }
    auto extractTag = [&](const RdsRtPlusTag& tag) -> std::string {
        if (tag.content_type == 0 || tag.length == 0 || tag.start >= rt_chars_.size()) {
            return {};
        }
        const size_t avail = rt_chars_.size() - static_cast<size_t>(tag.start);
        const size_t count = std::min<size_t>(tag.length, avail);
        return trimWhitespace(std::string(rt_chars_.data() + tag.start, count));
    };

    bool updated = false;
    auto assignField = [&](uint8_t type, const std::string& val) {
        if (val.empty()) return;
        std::string* dst = nullptr;
        switch (type) {
        case 1: dst = &rtplus_title_; break;
        case 2: dst = &rtplus_album_; break;
        case 4: dst = &rtplus_artist_; break;
        case 31:
        case 32: dst = &rtplus_station_; break;
        case 33: dst = &rtplus_programme_; break;
        default: break;
        }
        if (dst != nullptr && *dst != val) {
            *dst = val;
            updated = true;
        }
    };

    assignField(rtplus_tag1_.content_type, extractTag(rtplus_tag1_));
    assignField(rtplus_tag2_.content_type, extractTag(rtplus_tag2_));
    return updated;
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

    // Dynamic ODA RT+ group handler (typically Group 11A, declared by Group 3A AID=0x4BD7).
    if (rtplus_active_ && b_clean && c_clean && d_clean &&
        group_type == rtplus_group_type_ && version_b == rtplus_group_ver_b_) {
        const int toggle = (b >> 4) & 0x01;
        const bool running = ((b >> 3) & 0x01) != 0;
        if (rtplus_toggle_ != -1 && toggle != rtplus_toggle_) {
            rtplus_title_.clear();
            rtplus_artist_.clear();
            rtplus_album_.clear();
            changed.rtplus = true;
        }
        rtplus_toggle_ = toggle;
        if (rtplus_running_ != running) {
            rtplus_running_ = running;
            changed.rtplus = true;
        }

        RdsRtPlusTag t1;
        t1.content_type = static_cast<uint8_t>(((b & 0x07) << 3) | ((c >> 13) & 0x07));
        t1.start = static_cast<uint8_t>((c >> 7) & 0x3F);
        t1.length = static_cast<uint8_t>(((c >> 1) & 0x3F) + 1);

        RdsRtPlusTag t2;
        t2.content_type = static_cast<uint8_t>(((c & 0x01) << 5) | ((d >> 11) & 0x1F));
        t2.start = static_cast<uint8_t>((d >> 5) & 0x3F);
        t2.length = static_cast<uint8_t>((d & 0x1F) + 1);

        rtplus_tag1_ = t1;
        rtplus_tag2_ = t2;
        if (applyRtPlusTags()) {
            changed.rtplus = true;
        }
        return changed;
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
    case 1: {
        // Group 1A: Slow Labelling Codes — Variant 0 carries Extended Country Code (ECC).
        if (!version_b && b_clean && c_clean) {
            const int variant = (c >> 12) & 0x07;
            if (variant == 0) {
                const int ecc_val = c & 0xFF;
                if (ecc_val > 0 && ecc_val != ecc_) {
                    ecc_ = ecc_val;
                    refreshEccEntity();
                    changed.ecc = true;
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
    case 3: {
        // Group 3A: Open Data Applications (ODA) Identification.
        if (!version_b && b_clean && c_clean && d_clean) {
            const uint16_t aid = static_cast<uint16_t>(d & 0xFFFF);
            if (aid == kOdaAidRtPlus) {
                const int agt = b & 0x1F;
                const int target_type = (agt >> 1) & 0x0F;
                const bool target_ver_b = (agt & 0x01) != 0;
                // Valid ODA carrier groups are 3B..13A (exclude 0/1/2/3A/4A/14/15).
                if (target_type >= 5 && target_type <= 13) {
                    rtplus_active_ = true;
                    rtplus_group_type_ = target_type;
                    rtplus_group_ver_b_ = target_ver_b;
                    changed.rtplus = true;
                }
            }
        }
        break;
    }
    case 4: {
        // Group 4A: Clock-Time and Date (CT) per IEC 62106 Section 3.1.5.6.
        if (!version_b && b_clean && c_clean && d_clean) {
            const int mjd = ((b & 0x03) << 15) | ((c >> 1) & 0x7FFF);
            const int hour = ((c & 0x01) << 4) | ((d >> 12) & 0x0F);
            const int minute = (d >> 6) & 0x3F;
            const int offset_sign = (d >> 5) & 0x01;
            const int offset_half_hours = d & 0x1F;

            int y = 0, m = 0, day = 0;
            if (mjdToYmd(mjd, &y, &m, &day) &&
                hour >= 0 && hour <= 23 &&
                minute >= 0 && minute <= 59 &&
                offset_half_hours <= 28) {
                const int off_min = (offset_sign ? -1 : 1) * offset_half_hours * 30;
                char utc_buf[32];
                std::snprintf(utc_buf, sizeof(utc_buf), "%04d-%02d-%02d %02d:%02d UTC",
                              y, m, day, hour, minute);

                // Compute local date/time by adjusting MJD + minutes cleanly across midnight.
                int total_min = hour * 60 + minute + off_min;
                int local_mjd = mjd;
                while (total_min < 0) {
                    total_min += 1440;
                    --local_mjd;
                }
                while (total_min >= 1440) {
                    total_min -= 1440;
                    ++local_mjd;
                }
                int ly = y, lm = m, ld = day;
                if (!mjdToYmd(local_mjd, &ly, &lm, &ld)) {
                    break;
                }
                const int lh = total_min / 60;
                const int lmin = total_min % 60;
                const int abs_off = std::abs(off_min);
                char local_buf[40];
                std::snprintf(local_buf, sizeof(local_buf), "%04d-%02d-%02d %02d:%02d %c%02d:%02d",
                              ly, lm, ld, lh, lmin, off_min >= 0 ? '+' : '-',
                              abs_off / 60, abs_off % 60);

                if (!ct_valid_ || ct_utc_ != utc_buf || ct_local_ != local_buf) {
                    ct_valid_ = true;
                    ct_offset_min_ = off_min;
                    ct_utc_ = utc_buf;
                    ct_local_ = local_buf;
                    changed.ct = true;
                }
            }
        }
        break;
    }
    default:
        break;
    }

    if (changed.pty || changed.tp || changed.ta || changed.ms || changed.ps || changed.rt) {
        refreshStrings();
        if (changed.rt && applyRtPlusTags()) {
            changed.rtplus = true;
        }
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

std::string RdsDecoder::eccEntityName(int pi, int ecc)
{
    if (pi < 0 || ecc <= 0 || ecc > 0xFF) {
        return {};
    }
    const uint8_t pi_nibble = static_cast<uint8_t>((pi >> 12) & 0x0F);
    const uint8_t ecc_byte = static_cast<uint8_t>(ecc & 0xFF);
    for (const auto& entry : kEccTable) {
        if (entry.ecc == ecc_byte && entry.pi_nibble == pi_nibble) {
            return entry.entity;
        }
    }
    char fallback[32];
    std::snprintf(fallback, sizeof(fallback), "ECC %02X (PI %X)",
                  static_cast<unsigned>(ecc_byte), static_cast<unsigned>(pi_nibble));
    return fallback;
}

const char* RdsDecoder::rtPlusClassName(uint8_t content_type)
{
    switch (content_type) {
    case 1: return "Title";
    case 2: return "Album";
    case 3: return "Track";
    case 4: return "Artist";
    case 5: return "Composition";
    case 9: return "Band";
    case 31: return "Station (Short)";
    case 32: return "Station";
    case 33: return "Programme";
    case 34: return "Next";
    case 39: return "Homepage";
    case 41: return "Phone";
    default: return "Other";
    }
}

} // namespace tefconsole::protocol
