#include "tefconsole/engine/callsign_lookup.h"

#include <cstdint>

#include "callsign_data.inc"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string_view>
#include <utility>
#include <vector>

namespace tefconsole::engine {
namespace {

std::string normalizeCall(const std::string& raw)
{
    std::string out;
    for (char c : raw) {
        const unsigned char u = static_cast<unsigned char>(c);
        if (std::isalnum(u)) {
            out.push_back(static_cast<char>(std::toupper(u)));
        } else if (c == '/') {
            out.push_back('/');
        }
    }
    size_t b = 0;
    while (b < out.size() && out[b] == '/') {
        ++b;
    }
    size_t e = out.size();
    while (e > b && out[e - 1] == '/') {
        --e;
    }
    std::string collapsed;
    for (size_t i = b; i < e; ++i) {
        if (out[i] == '/' && !collapsed.empty() && collapsed.back() == '/') {
            continue;
        }
        collapsed.push_back(out[i]);
    }
    return collapsed;
}

std::vector<std::string> splitParts(const std::string& call)
{
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= call.size()) {
        const size_t slash = call.find('/', start);
        const std::string part = slash == std::string::npos
                                     ? call.substr(start)
                                     : call.substr(start, slash - start);
        if (!part.empty()) {
            parts.push_back(part);
        }
        if (slash == std::string::npos) {
            break;
        }
        start = slash + 1;
    }
    return parts;
}

int findExact(const std::string& call)
{
    int lo = 0;
    int hi = callsign_data::kExactCount - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) / 2;
        const std::string_view entry(
            callsign_data::kExactBlob + callsign_data::kExactOff[mid],
            callsign_data::kExactLen[mid]);
        if (entry == call) {
            return mid;
        }
        if (entry < call) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

struct Match {
    int entity = -1;
    int cq = -1;
    int itu = -1;
    std::string matched;
    bool exact = false;
    int score = 0;
    bool valid = false;
};

void considerExact(int index, const std::string& call, Match* best)
{
    if (index < 0) {
        return;
    }
    const int score = 1000 + static_cast<int>(call.size());
    if (!best->valid || score > best->score) {
        best->valid = true;
        best->entity = callsign_data::kExactEntity[index];
        best->cq = callsign_data::kExactCq[index];
        best->itu = callsign_data::kExactItu[index];
        best->matched = call;
        best->exact = true;
        best->score = score;
    }
}

void considerPrefix(int index, Match* best)
{
    const int len = callsign_data::kPrefixLen[index];
    if (!best->valid || len > best->score) {
        best->valid = true;
        best->entity = callsign_data::kPrefixEntity[index];
        best->cq = callsign_data::kPrefixCq[index];
        best->itu = callsign_data::kPrefixItu[index];
        best->matched.assign(callsign_data::kPrefixBlob + callsign_data::kPrefixOff[index],
                             static_cast<size_t>(len));
        best->exact = false;
        best->score = len;
    }
}

std::string entityName(int index)
{
    if (index < 0 || index >= callsign_data::kEntityCount) {
        return {};
    }
    return std::string(callsign_data::kEntityBlob + callsign_data::kEntityNameOff[index],
                       callsign_data::kEntityNameLen[index]);
}

std::string suffixLabel(const std::string& suffix)
{
    if (suffix == "P") return "Portable /P";
    if (suffix == "M") return "Mobile /M";
    if (suffix == "MM") return "Maritime /MM";
    if (suffix == "AM") return "Aeronautical /AM";
    if (suffix == "QRP") return "Low power /QRP";
    if (suffix == "QRPP") return "QRPp /QRPP";
    if (suffix == "A") return "Alternate /A";
    if (suffix == "LH") return "Lighthouse /LH";
    return "/" + suffix;
}

} // namespace

const char* continentName(const std::string& code)
{
    if (code == "AS") return "Asia";
    if (code == "EU") return "Europe";
    if (code == "NA") return "North America";
    if (code == "SA") return "South America";
    if (code == "AF") return "Africa";
    if (code == "OC") return "Oceania";
    if (code == "AN") return "Antarctica";
    return "Unknown";
}

bool lookupCallsign(const std::string& raw, CallsignInfo* out)
{
    const std::string call = normalizeCall(raw);
    if (call.empty()) {
        return false;
    }
    const std::vector<std::string> parts = splitParts(call);
    Match best;
    considerExact(findExact(call), call, &best);
    for (const std::string& part : parts) {
        considerExact(findExact(part), part, &best);
    }
    if (!best.valid) {
        std::vector<std::string> candidates;
        candidates.push_back(call);
        for (const std::string& part : parts) {
            candidates.push_back(part);
        }
        for (const std::string& cand : candidates) {
            for (int i = 0; i < callsign_data::kPrefixCount; ++i) {
                const size_t len = callsign_data::kPrefixLen[i];
                if (cand.size() < len) {
                    continue;
                }
                if (std::memcmp(cand.data(),
                                callsign_data::kPrefixBlob + callsign_data::kPrefixOff[i],
                                len) == 0) {
                    considerPrefix(i, &best);
                    break;
                }
            }
        }
    }
    if (!best.valid || best.entity < 0 || best.entity >= callsign_data::kEntityCount) {
        return false;
    }
    CallsignInfo info;
    info.call = call;
    info.entity = entityName(best.entity);
    info.cq = best.cq >= 0 ? best.cq : callsign_data::kEntityCq[best.entity];
    info.itu = best.itu >= 0 ? best.itu : callsign_data::kEntityItu[best.entity];
    info.continent = callsign_data::kEntityCont[best.entity] != nullptr
                         ? callsign_data::kEntityCont[best.entity]
                         : "";
    info.continent_name = continentName(info.continent);
    info.matched = best.matched;
    info.exact = best.exact;
    if (parts.size() > 1 && parts.back() != call) {
        info.suffix = suffixLabel(parts.back());
    }
    info.text = info.entity + " · CQ " + std::to_string(info.cq) + " · ITU " +
                std::to_string(info.itu) + " · " + info.continent_name + " (" +
                info.continent + ")";
    if (!info.suffix.empty()) {
        info.text += " · " + info.suffix;
    }
    if (out != nullptr) {
        *out = info;
    }
    return true;
}

std::string callsignInfoText(const std::string& raw)
{
    CallsignInfo info;
    return lookupCallsign(raw, &info) ? info.text : std::string();
}

} // namespace tefconsole::engine
