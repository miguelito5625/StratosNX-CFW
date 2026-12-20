#pragma once

#include <algorithm>
#include <array>
#include <nlohmann/json.hpp>
#include <string>

namespace xciflow {

// Persistent user preferences and view state stored in sdmc:/config/SwitchU/xciflow_state.json.
// Defaults intentionally preserve the original XCI Flow behavior:
//   - layoutId = "coverflow" (classic 3D CoverFlow)
//   - cartridgeSoundsEnabled = true (game navigation jingles enabled)
//   - nextendoEnabled = true
struct XciFlowPrefs {
    int category = 0;
    bool nextendoEnabled = true;
    bool cartridgeSoundsEnabled = true;
    std::string layoutId = "coverflow";
    bool wiiDarkMode = false; // false = Light Wii (default), true = Dark Wii (toggled with Minus)
    std::array<int, 3> sel{0, 0, 0};
};

inline XciFlowPrefs parseXciFlowPrefs(const std::string& jsonText, int categoryCount = 3) {
    XciFlowPrefs out{};
    if (jsonText.empty()) return out;
    const auto j = nlohmann::json::parse(jsonText, nullptr, false);
    if (!j.is_object()) return out;

    const int maxCat = std::max(0, categoryCount - 1);
    if (j.contains("category") && j["category"].is_number_integer()) {
        out.category = std::clamp(j["category"].get<int>(), 0, maxCat);
    }
    if (j.contains("nextendo") && j["nextendo"].is_boolean()) {
        out.nextendoEnabled = j["nextendo"].get<bool>();
    }
    if (j.contains("cartridge_sounds") && j["cartridge_sounds"].is_boolean()) {
        out.cartridgeSoundsEnabled = j["cartridge_sounds"].get<bool>();
    }
    if (j.contains("layout") && j["layout"].is_string()) {
        const std::string lid = j["layout"].get<std::string>();
        if (!lid.empty()) out.layoutId = lid;
    }
    if (j.contains("wii_dark") && j["wii_dark"].is_boolean()) {
        out.wiiDarkMode = j["wii_dark"].get<bool>();
    }
    if (j.contains("sel") && j["sel"].is_array()) {
        for (std::size_t i = 0; i < out.sel.size() && i < j["sel"].size(); ++i) {
            if (j["sel"][i].is_number_integer()) {
                out.sel[i] = std::max(0, j["sel"][i].get<int>());
            }
        }
    }
    return out;
}

inline std::string serializeXciFlowPrefs(const XciFlowPrefs& prefs) {
    nlohmann::json j = {
        {"category", prefs.category},
        {"nextendo", prefs.nextendoEnabled},
        {"cartridge_sounds", prefs.cartridgeSoundsEnabled},
        {"layout", prefs.layoutId.empty() ? std::string("coverflow") : prefs.layoutId},
        {"wii_dark", prefs.wiiDarkMode},
        {"sel", {prefs.sel[0], prefs.sel[1], prefs.sel[2]}},
    };
    return j.dump();
}

} // namespace xciflow
