#include "QLaunchArcLayout.hpp"
#include <switchu/frontend_style.hpp>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

int main() {
    using namespace switchu::frontend;

    // 1. Default theme fallback on clean install (missing or empty frontend.txt -> qLaunch Mod)
    assert(parseKind("") == Kind::QLaunchMod);
    assert(parseKind("   \r\n") == Kind::QLaunchMod);
    assert(parseKind("qlaunchmod") == Kind::QLaunchMod);
    assert(parseKind("qlaunchmod\n") == Kind::QLaunchMod);
    assert(parseKind("unknown_value") == Kind::QLaunchMod);

    // 2. Explicit existing themes remain intact and selectable
    assert(parseKind("xciflow\n") == Kind::XCIFlow);
    assert(parseKind("psvita\r\n") == Kind::PSVita);
    assert(parseKind("cards") == Kind::CardsNX);
    assert(parseKind("homenx") == Kind::HomeNX);

    assert(std::string(kindId(Kind::QLaunchMod)) == "qlaunchmod");
    assert(std::string(kindDisplayName(Kind::QLaunchMod)) == "qLaunch Mod");
    assert(std::string(kindId(Kind::XCIFlow)) == "xciflow");

    // Verify reading a missing file defaults to qLaunch Mod
    {
        const auto missingPath = std::filesystem::temp_directory_path() / "qlaunchmod_nonexistent_frontend.txt";
        std::error_code ec;
        std::filesystem::remove(missingPath, ec);
        assert(readConfiguredKind(missingPath.string().c_str()) == Kind::QLaunchMod);
    }

    // 3. Arched U-curve geometry checks
    using namespace qlaunchmod::arc;
    const auto leftCorner  = curvePoint(-1.f, 1280.f, 720.f);
    const auto centerPt    = curvePoint(0.f,  1280.f, 720.f);
    const auto rightCorner = curvePoint(+1.f, 1280.f, 720.f);
    assert(std::abs(leftCorner.x - 0.f) < 0.01f);
    assert(std::abs(centerPt.x - 640.f) < 0.01f);
    assert(std::abs(rightCorner.x - 1280.f) < 0.01f);
    assert(std::abs(leftCorner.y - rightCorner.y) < 0.01f);
    assert(centerPt.y > leftCorner.y + 200.f); // smooth U-shape dips toward screen center

    // 4. Cartridge pose: center is upright (0 deg) & largest; sides tilt symmetrically & scale down
    const auto p0  = evaluatePose(0.f,  1.f, false);
    const auto pL1 = evaluatePose(-1.f, 1.f, false);
    const auto pR1 = evaluatePose(+1.f, 1.f, false);
    const auto pL3 = evaluatePose(-3.f, 1.f, false);
    const auto pR3 = evaluatePose(+3.f, 1.f, false);

    assert(std::abs(p0.rotZDeg) < 0.01f);
    assert(std::abs(p0.scale - 1.f) < 0.01f);
    assert(p0.focusFactor > 0.99f);
    assert(pL1.rotZDeg < -2.f && pR1.rotZDeg > 2.f); // left clockwise (-), right CCW (+)
    assert(std::abs(pL1.rotZDeg + pR1.rotZDeg) < 0.01f);
    assert(std::abs(pL3.rotZDeg + pR3.rotZDeg) < 0.01f);
    assert(pL3.scale < pL1.scale && pL1.scale < p0.scale);
    assert(pL3.y < pL1.y && pL1.y < p0.y); // side cartridges rise along the U-arc

    // 5. Entrance / exit overlay animation slides cartridges smoothly from/to upper corners
    const auto pL2Closed = evaluatePose(-2.f, 0.f, false);
    const auto pL2Open   = evaluatePose(-2.f, 1.f, false);
    const auto pR2Closed = evaluatePose(+2.f, 0.f, true);
    const auto pR2Open   = evaluatePose(+2.f, 1.f, true);
    assert(pL2Closed.alpha < 0.01f && pL2Open.alpha > 0.95f);
    assert(pL2Closed.x < pL2Open.x && pL2Closed.y < pL2Open.y); // slides in from upper-left corner
    assert(pR2Closed.x > pR2Open.x && pR2Closed.y < pR2Open.y); // slides out toward upper-right corner

    std::printf("qlaunchmod_arc_and_default_test: ALL PASSED\n");
    return 0;
}
