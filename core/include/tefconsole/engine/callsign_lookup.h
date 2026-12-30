#pragma once

#include <string>

namespace tefconsole::engine {

struct CallsignInfo {
    std::string call;
    std::string entity;
    int cq = 0;
    int itu = 0;
    std::string continent;      // AS/EU/NA/SA/AF/OC/AN
    std::string continent_name; // Asia/Europe/...
    std::string matched;        // exact call or prefix
    bool exact = false;
    std::string suffix;         // /P -> Portable /P etc.
    std::string text;           // "DXCC Entity/Region · CQ n · ITU n · Continent (XX)"
};

const char* continentName(const std::string& code);
bool lookupCallsign(const std::string& raw, CallsignInfo* out);
std::string callsignInfoText(const std::string& raw);

} // namespace tefconsole::engine
