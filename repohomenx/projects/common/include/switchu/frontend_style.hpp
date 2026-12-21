#pragma once

#include <cctype>
#include <fstream>
#include <string>

namespace switchu::frontend {

inline constexpr const char* kFrontendPath = "sdmc:/config/SwitchU/frontend.txt";

inline constexpr const char* kIdQLaunchMod = "qlaunchmod";
inline constexpr const char* kIdXciFlow    = "xciflow";
inline constexpr const char* kIdPsVita     = "psvita";
inline constexpr const char* kIdCards      = "cards";
inline constexpr const char* kIdHomeNx     = "homenx";

enum class Kind {
    QLaunchMod,
    XCIFlow,
    PSVita,
    CardsNX,
    HomeNX,
};

inline std::string trimLine(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) {
        s.pop_back();
    }
    std::size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    if (start > 0) s.erase(0, start);
    return s;
}

// Parses the raw contents of frontend.txt.
// Clean installs (missing or empty frontend.txt) default to qLaunch Mod.
inline Kind parseKind(const std::string& raw) {
    const std::string s = trimLine(raw);
    if (s.empty() || s.rfind(kIdQLaunchMod, 0) == 0) return Kind::QLaunchMod;
    if (s.rfind(kIdXciFlow, 0) == 0)                 return Kind::XCIFlow;
    if (s.rfind(kIdPsVita, 0) == 0)                  return Kind::PSVita;
    if (s.rfind(kIdCards, 0) == 0)                   return Kind::CardsNX;
    if (s.rfind(kIdHomeNx, 0) == 0)                  return Kind::HomeNX;
    return Kind::QLaunchMod;
}

inline Kind readConfiguredKind(const char* path = kFrontendPath) {
    std::string line;
    std::ifstream in(path);
    if (in) {
        std::getline(in, line);
    }
    return parseKind(line);
}

inline const char* kindId(Kind k) {
    switch (k) {
        case Kind::XCIFlow:    return kIdXciFlow;
        case Kind::PSVita:     return kIdPsVita;
        case Kind::CardsNX:    return kIdCards;
        case Kind::HomeNX:     return kIdHomeNx;
        case Kind::QLaunchMod:
        default:               return kIdQLaunchMod;
    }
}

inline const char* kindDisplayName(Kind k) {
    switch (k) {
        case Kind::XCIFlow:    return "XCIFlow";
        case Kind::PSVita:     return "PS Vita";
        case Kind::CardsNX:    return "CardsNX";
        case Kind::HomeNX:     return "HomeNX";
        case Kind::QLaunchMod:
        default:               return "qLaunch Mod";
    }
}

} // namespace switchu::frontend
