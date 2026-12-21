#include "QLaunchArcLayout.hpp"
#include "QLaunchMountAnim.hpp"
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

    // 6. 4-stage mount & insertion choreography (happy path: mount finishes during animation)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::start(st, 2, 0x12345678ULL);
        assert(st.active());
        assert(st.phase == qlaunchmod::MountAnimPhase::ConfirmPulse);

        // Stage 1: ConfirmPulse keeps overlay chrome & selected cartridge visible with scale pulse
        for (int i = 0; i < 2; ++i) qlaunchmod::mount_anim::step(st, 0.04f); // 0.08s
        auto f1 = qlaunchmod::mount_anim::evaluate(st);
        assert(f1.overlayChromeAlpha > 0.99f);
        assert(f1.drawSelectedCart && f1.cartScale > 1.04f && f1.confirmGlow > 0.8f);

        // Advance into Stage 2: OverlayExit fades chrome & exits secondary cartridges while keeping center cart
        for (int i = 0; i < 3; ++i) qlaunchmod::mount_anim::step(st, 0.04f); // +0.12s -> OverlayExit
        assert(st.phase == qlaunchmod::MountAnimPhase::OverlayExit);
        for (int i = 0; i < 5; ++i) qlaunchmod::mount_anim::step(st, 0.04f); // +0.20s into OverlayExit
        auto f2 = qlaunchmod::mount_anim::evaluate(st);
        assert(f2.overlayChromeAlpha > 0.f && f2.overlayChromeAlpha < 0.7f);
        assert(f2.secondaryExitT > 0.3f && f2.secondaryExitT < 1.f);
        assert(f2.drawSelectedCart && std::abs(f2.cartX - 640.f) < 0.01f);

        // Advance into Stage 3a: InsertPrep -> overlay is completely gone, only selected cartridge + top slot
        for (int i = 0; i < 6; ++i) qlaunchmod::mount_anim::step(st, 0.04f);
        assert(st.phase == qlaunchmod::MountAnimPhase::InsertPrep);
        auto f3a = qlaunchmod::mount_anim::evaluate(st);
        assert(!f3a.renderOverlayLayer && f3a.overlayChromeAlpha == 0.f);
        assert(f3a.drawSelectedCart && f3a.cartY >= kCenterY && f3a.slotVis > 0.f);

        // Async mount finishes cleanly during prep/slide
        st.mountResultReady = true;
        st.mountSucceeded = true;

        // Advance into Stage 3b: InsertSlide -> upward accelerated slide with top clip
        bool sawSlide = false;
        bool sawImpact = false;
        bool sawFinished = false;
        for (int i = 0; i < 40; ++i) {
            const auto ev = qlaunchmod::mount_anim::step(st, 0.03f);
            if (ev.enteredInsertSlide) sawSlide = true;
            if (ev.enteredImpact) sawImpact = true;
            if (ev.finishedSuccess) { sawFinished = true; break; }
            if (st.phase == qlaunchmod::MountAnimPhase::InsertSlide && st.phaseTime > 0.12f) {
                const auto fs = qlaunchmod::mount_anim::evaluate(st);
                assert(fs.useTopClip && fs.clipTopY > 0.f);
                assert(fs.cartY < qlaunchmod::mount_anim::kPrepPeakY);
                assert(fs.slotGlow > 0.25f);
            }
            if (st.phase == qlaunchmod::MountAnimPhase::InsertImpact && st.phaseTime > 0.06f && st.phaseTime < 0.26f) {
                const auto fi = qlaunchmod::mount_anim::evaluate(st);
                assert(!fi.drawSelectedCart);
                assert(fi.tileArrivalFlash > 0.1f);
            }
        }
        assert(sawSlide && sawImpact && sawFinished);
        assert(!st.active());
    }

    // 7. Mount choreography async-wait path (slow USB mount finishes AFTER slide completes)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::start(st, 0, 0xCAFEULL);
        for (int i = 0; i < 45; ++i) qlaunchmod::mount_anim::step(st, 0.03f);
        assert(st.phase == qlaunchmod::MountAnimPhase::InsertWaitMount);
        auto fw = qlaunchmod::mount_anim::evaluate(st);
        assert(fw.waitingMount && !fw.drawSelectedCart && fw.slotVis > 0.99f);

        st.mountResultReady = true;
        st.mountSucceeded = true;
        const auto ev = qlaunchmod::mount_anim::step(st, 0.016f);
        assert(ev.enteredImpact && st.phase == qlaunchmod::MountAnimPhase::InsertImpact);
    }

    // 8. Mount choreography error recovery path (never locks controls)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::start(st, 1, 0xBADULL);
        qlaunchmod::mount_anim::step(st, 0.10f);
        st.mountResultReady = true;
        st.mountSucceeded = false;
        const auto evErr = qlaunchmod::mount_anim::step(st, 0.016f);
        assert(evErr.enteredErrorRevert && st.phase == qlaunchmod::MountAnimPhase::ErrorRevert);
        bool finishedErr = false;
        for (int i = 0; i < 20; ++i) {
            const auto ev = qlaunchmod::mount_anim::step(st, 0.03f);
            if (ev.finishedError) { finishedErr = true; break; }
        }
        assert(finishedErr && !st.active());
    }

    std::printf("qlaunchmod_arc_and_default_test: ALL PASSED\n");
    return 0;
}
