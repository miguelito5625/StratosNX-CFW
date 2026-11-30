#pragma once

#include "Library.hpp"
#include <cstdint>
#include <vector>

namespace xciflow {

// Strictly filters HOS application records for the "Apps instaladas" tab:
// keeps ONLY installed digital titles and NSP forwarders, guaranteeing that
// NO title originating from a virtual XCI / GameCard mount ever appears here.
std::vector<cards::Game> filterInstalledApps(const std::vector<cards::Game>& rawGames,
                                             std::uint64_t mountedXciTitleId,
                                             const std::vector<cards::Game>& xciCatalog);

// Lists standalone .nro homebrew files from sdmc:/switch/ for the "Apps NRO"
// category (each launched strictly in Album/applet mode).
std::vector<cards::Game> filterAppletNroApps(const std::vector<cards::Game>& rawHomebrew);

} // namespace xciflow
