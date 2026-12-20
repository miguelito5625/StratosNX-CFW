#include "BoxArtDownloader.hpp"

#include <cassert>
#include <iostream>
#include <string>
#include <vector>

namespace cards {
// Minimal host stubs for Library.hpp symbols referenced by BoxArtDownloader.cpp on host
std::string steamGridDbKey() { return {}; }
bool startNetwork() { return false; }
void threadDone() {}
} // namespace cards

namespace nxui {
Vec2 Font::measure(const std::string& text) const {
    return {static_cast<float>(text.size()) * 8.f, 16.f};
}
void Renderer::drawRoundedRect(const Rect&, const Color&, float) {}
void Renderer::drawRoundedRectOutline(const Rect&, const Color&, float, float) {}
void Renderer::drawLine(const Vec2&, const Vec2&, const Color&, float) {}
void Renderer::drawText(const std::string&, const Vec2&, Font*, const Color&, float) {}
} // namespace nxui

namespace {

void testNameNormalizationAndProductCode() {
    assert(xciflow::BoxArtDownloader::normalizeGameTdbName("Mario Kart 8 Deluxe") == "mario kart 8 deluxe");
    assert(xciflow::BoxArtDownloader::normalizeGameTdbName("Pokémon™ Legends: Arceus") == "pokemon legends arceus");
    assert(xciflow::BoxArtDownloader::normalizeGameTdbName("The Legend of Zelda: Breath of the Wild") ==
           "the legend of zelda breath of the wild");

    assert(xciflow::BoxArtDownloader::extractCartProductCode("LA-H-AABPA-USA") == "AABPA");
    assert(xciflow::BoxArtDownloader::extractCartProductCode("LA-H-AAAAA") == "AAAAA");
    assert(xciflow::BoxArtDownloader::extractCartProductCode("HAC-P-AQMXA") == "AQMXA");
    assert(xciflow::BoxArtDownloader::extractCartProductCode("AABPA") == "AABPA");
    // Synthetic numeric fallback codes must NOT be treated as retail GameTDB IDs
    assert(xciflow::BoxArtDownloader::extractCartProductCode("LA-H-0000-0000").empty());
    assert(xciflow::BoxArtDownloader::extractCartProductCode("LA-H-1234-0000").empty());

    assert(xciflow::BoxArtDownloader::sanitizeLibretroName("Mario & Luigi: Brothership™") ==
           "Mario _ Luigi_ Brothership");
    assert(xciflow::BoxArtDownloader::sanitizeLibretroName("Super Smash Bros.™ Ultimate") ==
           "Super Smash Bros. Ultimate");
    assert(xciflow::BoxArtDownloader::sanitizeLibretroName("Metroid™ Dread") == "Metroid Dread");
    std::cout << "[PASS] testNameNormalizationAndProductCode\n";
}

void testTitleIdResolutionAndLifecycle() {
    cards::Game g1{};
    g1.id = 0xFD00000000000001ULL;
    g1.xciTitleId = 0x0100152000022800ULL; // update bit should be masked off
    assert(xciflow::BoxArtDownloader::resolveBaseTitleId(g1) == 0x0100152000022000ULL);
    assert(xciflow::BoxArtDownloader::formatTitleIdHex(0x0100152000022800ULL) == "0100152000022000");

    cards::Game g2{};
    g2.id = 0xFD00000000000002ULL;
    g2.xciPath = "usb:/games/Kirby [01004D300C5AE000].xci";
    assert(xciflow::BoxArtDownloader::resolveBaseTitleId(g2) == 0x01004D300C5AE000ULL);

    xciflow::BoxArtDownloader dl;
    dl.start([]() { return false; });
    assert(!dl.isHudVisible());

    std::vector<cards::Game> list{g1, g2};
    // Offline: does not start HUD or crash
    dl.syncForCartridges(list, 0, false, false);
    dl.update(1.f / 60.f);
    assert(!dl.isHudVisible());
    assert(dl.takeCompleted().empty());

    dl.stop();
    assert(!dl.isHudVisible());
    std::cout << "[PASS] testTitleIdResolutionAndLifecycle\n";
}

} // namespace

int main() {
    testNameNormalizationAndProductCode();
    testTitleIdResolutionAndLifecycle();
    std::cout << "ALL XCIFLOW BOXART DOWNLOADER TESTS PASSED!\n";
    return 0;
}
