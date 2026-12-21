#pragma once
#include <nlohmann/json.hpp>
#include <switchu/frontend_style.hpp>
#include <filesystem>
#include <fstream>
#include <string>

namespace switchu::lock_screen {
inline bool enabled() {
    const auto kind = switchu::frontend::readConfiguredKind();
    if (kind == switchu::frontend::Kind::QLaunchMod ||
        kind == switchu::frontend::Kind::XCIFlow ||
        kind == switchu::frontend::Kind::PSVita) {
        return false;
    }
    if (kind == switchu::frontend::Kind::CardsNX) {
        std::ifstream in("sdmc:/config/CardsNX/settings.json");
        const auto settings = nlohmann::json::parse(in, nullptr, false);
        if (!settings.is_object()) return false;
        const auto at = settings.find("lockScreen");
        return at != settings.end() && at->is_boolean() && at->get<bool>();
    }
    std::error_code ec;
    return std::filesystem::exists("sdmc:/config/SwitchU/lock_screen", ec);
}
}
