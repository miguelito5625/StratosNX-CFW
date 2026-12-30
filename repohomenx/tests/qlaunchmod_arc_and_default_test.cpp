#include "QLaunchArcLayout.hpp"
#include "QLaunchLaunchAnim.hpp"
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

    // 6. Case A: InsertOnly choreography (NO previous cartridge mounted -> slot hidden initially,
    //    fades in during OverlayExit, selected cart rotates 0 -> -180 deg, seats halfway at kSlotHalfInsertedY)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::startMount(st, 2, 0x12345678ULL, /*hasPrevMounted=*/false, 0);
        assert(st.active());
        assert(st.mode == qlaunchmod::MountAnimMode::InsertOnly);
        assert(st.phase == qlaunchmod::MountAnimPhase::ConfirmPulse);
        assert(qlaunchmod::mount_anim::evaluate(st).slotVis < 0.01f); // Slot hidden when empty

        st.opResultReady = true;
        st.opSucceeded = true;

        bool sawEject = false, sawOverlayExit = false, sawMove = false, sawSlide = false, sawImpact = false, sawDone = false;
        bool sawRotationMid = false, sawHalfSeatedClipped = false;
        for (int i = 0; i < 90; ++i) {
            const auto ev = qlaunchmod::mount_anim::step(st, 0.03f);
            if (ev.enteredEjectSlide) sawEject = true;
            if (ev.enteredOverlayExit) sawOverlayExit = true;
            if (ev.enteredInsertMove) sawMove = true;
            if (ev.enteredInsertSlide) sawSlide = true;
            if (ev.enteredInsertImpact) sawImpact = true;
            if (ev.finishedSuccess) { sawDone = true; break; }
            const auto f = qlaunchmod::mount_anim::evaluate(st);
            if (st.phase == qlaunchmod::MountAnimPhase::InsertMoveToSlot && st.phaseTime > 0.15f && st.phaseTime < 0.30f) {
                if (f.cartRotZ < -30.f && f.cartRotZ > -160.f) sawRotationMid = true;
            }
            if (st.phase == qlaunchmod::MountAnimPhase::InsertSlide && st.phaseTime > 0.12f) {
                assert(f.useTopClip && std::abs(f.clipTopY - qlaunchmod::mount_anim::kSlotClipY) < 0.01f);
                assert(std::abs(f.cartX - qlaunchmod::mount_anim::kSlotX) < 0.01f);
                assert(std::abs(f.cartRotZ - (-180.f)) < 0.01f); // Strictly vertical, bottom pointing up
                assert(f.cartY >= qlaunchmod::mount_anim::kSlotHalfInsertedY - 0.5f &&
                       f.cartY < qlaunchmod::mount_anim::kSlotEmergedY);
                sawHalfSeatedClipped = true;
            }
            if (st.phase == qlaunchmod::MountAnimPhase::InsertImpact) {
                // Remains persistently visible and half-inserted with zero pop handoff
                assert(f.drawSelectedCart && f.useTopClip && f.slotVis > 0.99f);
                assert(std::abs(f.cartRotZ - (-180.f)) < 0.01f);
                assert(std::abs(f.cartY - qlaunchmod::mount_anim::kSlotHalfInsertedY) <= 3.0f);
            }
        }
        assert(!sawEject && sawOverlayExit && sawMove && sawRotationMid && sawSlide && sawHalfSeatedClipped && sawImpact && sawDone);
        assert(!st.active());
    }

    // 7. Case B: SwapEjectInsert choreography (mounted cart slides down, rotates -180 -> arc tangent into open gap,
    //    then exits with overlay while new cart rotates 0 -> -180 & seats halfway in top-right slot)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::startMount(st, 1, 0x2222ULL, /*hasPrevMounted=*/true, 0x1111ULL,
                                           /*ejectInsertIdx=*/0, /*ejectReturnD=*/-1.f, /*ejectShiftLeft=*/true);
        assert(st.mode == qlaunchmod::MountAnimMode::SwapEjectInsert);
        assert(st.ejectGameId == 0x1111ULL);
        assert(qlaunchmod::mount_anim::evaluate(st).slotVis > 0.99f);

        st.opResultReady = true;
        st.opSucceeded = true;

        bool sawEjectSlide = false, sawEjectReturn = false, sawOverlayAfterReturn = false;
        bool sawMoveAfterOverlay = false, sawSlide = false, sawImpact = false, sawDone = false;
        bool sawGapOpening = false;
        for (int i = 0; i < 130; ++i) {
            const auto ev = qlaunchmod::mount_anim::step(st, 0.03f);
            if (ev.enteredEjectSlide) sawEjectSlide = true;
            if (ev.enteredEjectReturn && sawEjectSlide) sawEjectReturn = true;
            if (ev.enteredOverlayExit && sawEjectReturn) sawOverlayAfterReturn = true;
            if (ev.enteredInsertMove && sawOverlayAfterReturn) sawMoveAfterOverlay = true;
            if (ev.enteredInsertSlide) sawSlide = true;
            if (ev.enteredInsertImpact) sawImpact = true;
            if (ev.finishedSuccess) { sawDone = true; break; }
            const auto f = qlaunchmod::mount_anim::evaluate(st);
            if (st.phase == qlaunchmod::MountAnimPhase::EjectSlideOut && st.phaseTime > 0.10f) {
                assert(f.drawEjectCart && f.ejectUseTopClip && std::abs(f.ejectRotZ - (-180.f)) < 0.01f);
                assert(f.ejectY > qlaunchmod::mount_anim::kSlotHalfInsertedY);
                assert(f.drawSelectedCart);
            }
            if (st.phase == qlaunchmod::MountAnimPhase::EjectReturnToArc && st.phaseTime > 0.15f) {
                assert(f.drawEjectCart && !f.ejectUseTopClip);
                assert(f.ejectRotZ > -175.f); // Rotating back from -180° toward normal arc pose
                assert(f.slotVis > 0.99f);    // Slot stays visible during swap
                if (f.carouselGapOpen > 0.2f) sawGapOpening = true;
            }
        }
        assert(sawEjectSlide && sawEjectReturn && sawGapOpening && sawOverlayAfterReturn &&
               sawMoveAfterOverlay && sawSlide && sawImpact && sawDone);
        assert(!st.active());
    }

    // 8. Case C: EjectToOverlay (Y pressed with overlay open -> slides out of slot, slot fades out to 0,
    //    cart rotates back to 0 deg and lands in overlay carousel while keeping overlay open!)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::startEjectToOverlay(st, 0x3333ULL, /*ejectInsertIdx=*/0, /*ejectReturnD=*/0.f, false);
        assert(st.mode == qlaunchmod::MountAnimMode::EjectToOverlay);
        assert(st.isEjectOnly() && st.keepsOverlayOpen());
        assert(st.phase == qlaunchmod::MountAnimPhase::EjectSlideOut);

        st.opResultReady = true;
        st.opSucceeded = true;
        bool sawReturn = false, sawSlotFadeOut = false, sawDone = false;
        for (int i = 0; i < 60; ++i) {
            const auto ev = qlaunchmod::mount_anim::step(st, 0.03f);
            if (ev.enteredEjectReturn) sawReturn = true;
            if (ev.finishedSuccess) { sawDone = true; break; }
            const auto f = qlaunchmod::mount_anim::evaluate(st);
            if (st.phase == qlaunchmod::MountAnimPhase::EjectReturnToArc && st.phaseTime > 0.30f) {
                assert(f.renderOverlayLayer && f.overlayChromeAlpha > 0.99f);
                assert(f.slotVis < 0.05f); // Slot faded out because no cartridge remains mounted
                assert(std::abs(f.ejectRotZ) < 25.f); // Back to upright 0° at center
                sawSlotFadeOut = true;
            }
        }
        assert(sawReturn && sawSlotFadeOut && sawDone && !st.active());
    }

    // 8b. Case D: EjectFromHome (manual eject when overlay is closed -> slides out & fades slot)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::startEjectFromHome(st, 0x4444ULL);
        assert(st.mode == qlaunchmod::MountAnimMode::EjectFromHome);
        assert(st.isEjectOnly() && !st.keepsOverlayOpen());
        st.opResultReady = true;
        st.opSucceeded = true;
        bool sawDone = false;
        for (int i = 0; i < 40; ++i) {
            const auto ev = qlaunchmod::mount_anim::step(st, 0.03f);
            if (ev.finishedSuccess) { sawDone = true; break; }
        }
        assert(sawDone && !st.active());
    }

    // 9. Async-wait path (slow USB mount finishes AFTER top-right slide completes -> holds cleanly half-inserted)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::startMount(st, 0, 0xCAFEULL, false, 0);
        for (int i = 0; i < 60; ++i) qlaunchmod::mount_anim::step(st, 0.03f);
        assert(st.phase == qlaunchmod::MountAnimPhase::InsertWaitMount);
        auto fw = qlaunchmod::mount_anim::evaluate(st);
        assert(fw.waitingOp && fw.drawSelectedCart && fw.useTopClip && fw.slotVis > 0.99f);
        assert(std::abs(fw.cartY - qlaunchmod::mount_anim::kSlotHalfInsertedY) < 0.01f);
        assert(std::abs(fw.cartRotZ - (-180.f)) < 0.01f);

        st.opResultReady = true;
        st.opSucceeded = true;
        const auto ev = qlaunchmod::mount_anim::step(st, 0.016f);
        assert(ev.enteredInsertImpact && st.phase == qlaunchmod::MountAnimPhase::InsertImpact);
    }

    // 10. Error recovery path (never locks controls)
    {
        qlaunchmod::MountAnimState st{};
        qlaunchmod::mount_anim::startMount(st, 1, 0xBADULL, true, 0x999ULL);
        qlaunchmod::mount_anim::step(st, 0.10f);
        st.opResultReady = true;
        st.opSucceeded = false;
        const auto evErr = qlaunchmod::mount_anim::step(st, 0.016f);
        assert(evErr.enteredErrorRevert && st.phase == qlaunchmod::MountAnimPhase::ErrorRevert);
        bool finishedErr = false;
        for (int i = 0; i < 20; ++i) {
            const auto ev = qlaunchmod::mount_anim::step(st, 0.03f);
            if (ev.finishedError) { finishedErr = true; break; }
        }
        assert(finishedErr && !st.active());
    }

    // 11. Top-right virtual slot geometry stays aligned with the top bar and clears the HOME game row (y=192)
    {
        const float cartHalfH = (qlaunchmod::arc::kBaseCartH * qlaunchmod::mount_anim::kSlotCartScale) * 0.5f;
        const float cartBottomY = qlaunchmod::mount_anim::kSlotHalfInsertedY + cartHalfH;
        assert(qlaunchmod::mount_anim::kSlotY >= 48.f && qlaunchmod::mount_anim::kSlotY <= 72.f);
        assert(cartBottomY < 176.f); // Strictly above HOME game row (192) and focus border (180)
        assert(qlaunchmod::mount_anim::kSlotEmergedY > qlaunchmod::mount_anim::kSlotHalfInsertedY + 120.f);
    }

    // 12. Switch HOME launch transition: strictly in-place tactile bounce (NO zoom-in / NO container expansion)
    //     followed by smooth full-menu fade to pure black before handoff
    {
        qlaunchmod::LaunchAnimState ls{};
        qlaunchmod::launch_anim::start(ls, 378.f, 192.f, 256.f, 256.f, 1,
                                       0x0100123400000000ULL, 0x0100123400000000ULL,
                                       /*isResume=*/false, /*isCartridge=*/false);
        assert(ls.active() && ls.phase == qlaunchmod::LaunchAnimPhase::Bounce);

        const float expectedCx = 378.f + 128.f;
        const float expectedCy = 192.f + 128.f;
        bool sawSquash = false, sawRebound = false, sawFadeOut = false, sawHandoffAfterBlack = false;
        float prevFade = -1.f;
        for (int i = 0; i < 60; ++i) {
            const auto ev = qlaunchmod::launch_anim::step(ls, 0.016f);
            const auto lf = qlaunchmod::launch_anim::evaluate(ls);
            if (lf.drawTile) {
                // Strictly anchored at tile origin; never zooms or expands to fill screen!
                assert(std::abs(lf.tileCx - expectedCx) < 0.01f);
                assert(std::abs(lf.tileCy - expectedCy) < 0.01f);
                assert(lf.tileScale >= 0.90f && lf.tileScale <= 1.06f);
                assert(lf.tileSize <= 256.f * 1.06f);
            }
            if (ls.phase == qlaunchmod::LaunchAnimPhase::Bounce) {
                if (lf.tileSize < 248.f) sawSquash = true;
                if (lf.tileSize > 260.f) sawRebound = true;
                assert(!ev.triggerHandoff);
            }
            if (ls.phase == qlaunchmod::LaunchAnimPhase::FadeOut) {
                sawFadeOut = true;
                assert(std::abs(lf.tileScale - 1.0f) < 0.01f);
                assert(lf.menuFadeAlpha >= prevFade - 0.001f);
                prevFade = lf.menuFadeAlpha;
                assert(!ev.triggerHandoff);
            }
            if (ev.triggerHandoff) {
                assert(lf.fullyBlack && lf.menuFadeAlpha >= 0.99f);
                sawHandoffAfterBlack = true;
                break;
            }
        }
        assert(sawSquash && sawRebound && sawFadeOut && sawHandoffAfterBlack);

        // Resume variant completes briskly and reaches pure black before handoff
        qlaunchmod::LaunchAnimState rs{};
        qlaunchmod::launch_anim::start(rs, 106.f, 192.f, 256.f, 256.f, 0,
                                       0x0100123400000000ULL, 0x0100123400000000ULL,
                                       /*isResume=*/true, /*isCartridge=*/true);
        bool resumeHandoff = false;
        for (int i = 0; i < 40; ++i) {
            const auto ev = qlaunchmod::launch_anim::step(rs, 0.016f);
            if (ev.triggerHandoff) {
                assert(qlaunchmod::launch_anim::evaluate(rs).fullyBlack);
                resumeHandoff = true;
                break;
            }
        }
        assert(resumeHandoff && rs.totalTime < ls.totalTime);
    }

    std::printf("qlaunchmod_arc_and_default_test: ALL PASSED\n");
    return 0;
}
