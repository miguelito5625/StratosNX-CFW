#include "CartridgeLayout.hpp"
#include "LayoutManager.hpp"
#include "XciFlowPrefs.hpp"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <memory>
#include <string>

namespace {

constexpr float kEps = 1e-3f;

bool approx(float a, float b, float eps = kEps) {
    return std::fabs(a - b) <= eps;
}

float maxPoseDiff(const xciflow::LayoutPose& a, const xciflow::LayoutPose& b) {
    float m = 0.f;
    m = std::max(m, std::fabs(a.x - b.x));
    m = std::max(m, std::fabs(a.y - b.y));
    m = std::max(m, std::fabs(a.z - b.z));
    m = std::max(m, std::fabs(a.rotYDeg - b.rotYDeg));
    m = std::max(m, std::fabs(a.scale - b.scale));
    m = std::max(m, std::fabs(a.alpha - b.alpha));
    m = std::max(m, std::fabs(a.focusHighlight - b.focusHighlight));
    m = std::max(m, std::fabs(a.pointerStrength - b.pointerStrength));
    m = std::max(m, std::fabs(a.reflectionAlpha - b.reflectionAlpha));
    return m;
}

// Custom 3rd layout proving extensibility without editing existing layouts or LayoutManager.
class MockArcFanLayout final : public xciflow::ICartridgeLayout {
public:
    const char* id() const override { return "mock_arc_fan"; }
    const char* displayName() const override { return "Arco de prueba"; }

    xciflow::LayoutPose computePose(float d, const xciflow::LayoutContext& /*ctx*/, bool /*isSlotItem*/) const override {
        xciflow::LayoutPose p{};
        p.x = d * 190.f;
        p.y = -110.f - d * d * 18.f;
        p.z = -40.f * std::fabs(d);
        p.rotZDeg = -d * 7.5f;
        p.scale = std::max(0.45f, 0.85f - 0.08f * std::fabs(d));
        p.alpha = std::clamp(1.f - std::max(0.f, std::fabs(d) - 3.f) * 0.8f, 0.f, 1.f);
        p.focusHighlight = (std::fabs(d) < 0.5f) ? 1.f : 0.f;
        return p;
    }

    void applyEnterAnimation(xciflow::LayoutPose& pose, float enterProgress01) const override {
        pose.alpha *= std::clamp(enterProgress01, 0.f, 1.f);
    }

    void applyExitAnimation(xciflow::LayoutPose& pose, float exitProgress01) const override {
        pose.alpha *= (1.f - std::clamp(exitProgress01, 0.f, 1.f));
    }

    xciflow::LayoutVisualStyle visualStyle(xciflow::ArtStyle /*style*/) const override {
        xciflow::LayoutVisualStyle s{};
        s.bannerOpacity = 0.5f;
        s.ambientGlowOpacity = 0.5f;
        s.heroAlignT = 0.5f;
        s.slotStrength = 0.f;
        s.arrowY = 480.f;
        s.chevronArrowMix = 1.f;
        s.dragPixelsPerItem = 180.f;
        return s;
    }

    int hitTest(float /*x*/, float /*y*/, const xciflow::LayoutContext& ctx) const override {
        return ctx.itemCount > 0 ? ctx.focusIndex : -1;
    }

    int hitTestArrow(float x, float y, xciflow::ArtStyle /*style*/) const override {
        if (y < 420.f || y > 540.f) return 0;
        if (x <= 72.f) return -1;
        if (x >= 1208.f) return +1;
        return 0;
    }
};

void testDefaultAndCycleX() {
    xciflow::LayoutManager mgr;
    assert(mgr.count() == 4);
    assert(mgr.activeIndex() == 0);
    assert(std::string(mgr.activeId()) == "coverflow");
    assert(mgr.activeCartridgeArtStyle() == xciflow::ArtStyle::Cartridge);
    assert(!mgr.isTransitioning());

    // Pressing X cycles Cartridges -> Boxes (Box Flow) with flip/scale/fade art transition
    assert(mgr.cycleNext(true));
    assert(mgr.activeIndex() == 1);
    assert(std::string(mgr.activeId()) == "boxflow");
    assert(mgr.activeCartridgeArtStyle() == xciflow::ArtStyle::BoxCase);
    assert(mgr.isTransitioning());
    // First half of art swap renders outgoing Cartridge with flip/scale-down
    assert(mgr.renderCartridgeArtStyle() == xciflow::ArtStyle::Cartridge);
    {
        const auto fxStart = mgr.evaluateArtSwapEffect(true);
        assert(fxStart.active);
        const auto fxApp = mgr.evaluateArtSwapEffect(false);
        assert(!fxApp.active);
    }
    // Step past midpoint -> switches smoothly to BoxCase
    for (int f = 0; f < 14; ++f) mgr.update(1.f / 60.f);
    assert(mgr.renderCartridgeArtStyle() == xciflow::ArtStyle::BoxCase);
    // Complete transition
    for (int f = 0; f < 60; ++f) mgr.update(1.f / 60.f);
    assert(!mgr.isTransitioning());
    assert(!mgr.evaluateArtSwapEffect(true).active);

    // Pressing X again cycles Boxes -> Bottom Row
    assert(mgr.cycleNext(true));
    assert(mgr.activeIndex() == 2);
    assert(std::string(mgr.activeId()) == "bottom_row");
    assert(mgr.activeCartridgeArtStyle() == xciflow::ArtStyle::Cartridge);
    for (int f = 0; f < 60; ++f) mgr.update(1.f / 60.f);
    assert(!mgr.isTransitioning());

    // Pressing X again cycles Bottom Row -> Wii Channels (smooth wiiChannelMix fade, no card flip)
    assert(mgr.cycleNext(true));
    assert(mgr.activeIndex() == 3);
    assert(std::string(mgr.activeId()) == "wii_channels");
    assert(mgr.activeCartridgeArtStyle() == xciflow::ArtStyle::WiiChannel);
    assert(!mgr.evaluateArtSwapEffect(true).active);
    assert(mgr.renderCartridgeArtStyle() == xciflow::ArtStyle::Cartridge);
    for (int f = 0; f < 12; ++f) mgr.update(1.f / 60.f);
    {
        const auto midVis = mgr.evaluateVisualStyle(xciflow::ArtStyle::Cartridge);
        assert(midVis.wiiChannelMix > 0.1f && midVis.wiiChannelMix < 0.9f);
    }
    for (int f = 0; f < 60; ++f) mgr.update(1.f / 60.f);
    assert(!mgr.isTransitioning());
    assert(approx(mgr.evaluateVisualStyle(xciflow::ArtStyle::WiiChannel).wiiChannelMix, 1.f));

    // Pressing X again wraps cleanly back to default Cartridges (CoverFlow)
    assert(mgr.cycleNext(true));
    assert(mgr.activeIndex() == 0);
    assert(std::string(mgr.activeId()) == "coverflow");
    for (int f = 0; f < 60; ++f) mgr.update(1.f / 60.f);
    assert(!mgr.isTransitioning());
    assert(approx(mgr.evaluateVisualStyle(xciflow::ArtStyle::Cartridge).wiiChannelMix, 0.f));

    // Invalid ID leaves active layout unchanged
    assert(!mgr.setActiveById("nonexistent_layout", false));
    assert(std::string(mgr.activeId()) == "coverflow");
    std::cout << "[PASS] testDefaultAndCycleX\n";
}

void testSmoothBidirectionalTransitionsAndMidFlightInterrupt() {
    xciflow::LayoutManager mgr;
    xciflow::LayoutContext ctx{};
    ctx.style = xciflow::ArtStyle::Cartridge;
    ctx.itemCount = 25;
    ctx.focusIndex = 12;
    ctx.scroll = 12.f;

    const xciflow::LayoutPose cfCenter = mgr.evaluatePose(0.f, ctx, false);
    const xciflow::LayoutPose cfSide1  = mgr.evaluatePose(1.f, ctx, false);
    const xciflow::LayoutVisualStyle cfVis = mgr.evaluateVisualStyle(xciflow::ArtStyle::Cartridge);
    assert(approx(cfVis.bannerOpacity, 0.f));
    assert(approx(cfVis.heroAlignT, 0.f));
    assert(approx(cfVis.slotStrength, 1.f));
    assert(approx(cfCenter.rotYDeg, 0.f));
    assert(cfSide1.rotYDeg < -35.f);

    // 1. Forward transition CoverFlow -> BottomRow
    assert(mgr.setActiveById("bottom_row", true));
    // Immediately at t=0, pose must match starting CoverFlow pose with zero snap!
    assert(maxPoseDiff(mgr.evaluatePose(0.f, ctx, false), cfCenter) < 1e-4f);
    assert(maxPoseDiff(mgr.evaluatePose(1.f, ctx, false), cfSide1) < 1e-4f);

    xciflow::LayoutPose prevPose = cfSide1;
    float maxDy = 0.f, maxDrot = 0.f, maxDscale = 0.f;
    int steps = 0;
    while (mgr.isTransitioning() && steps < 120) {
        mgr.update(1.f / 60.f);
        const xciflow::LayoutPose cur = mgr.evaluatePose(1.f, ctx, false);
        // Smooth per-frame delta (cubic ease-in-out peak derivative = 3.0 -> ~21.4 units/frame max on 180 dy)
        const float dy = std::fabs(cur.y - prevPose.y);
        const float drot = std::fabs(cur.rotYDeg - prevPose.rotYDeg);
        const float dscale = std::fabs(cur.scale - prevPose.scale);
        maxDy = std::max(maxDy, dy);
        maxDrot = std::max(maxDrot, drot);
        maxDscale = std::max(maxDscale, dscale);
        assert(dy < 25.f);
        assert(drot < 6.0f);
        assert(dscale < 0.06f);
        prevPose = cur;
        ++steps;
    }
    assert(maxDy > 1.f && maxDrot > 0.5f && maxDscale > 0.005f);
    assert(!mgr.isTransitioning());
    assert(steps >= 15 && steps <= 40);

    const xciflow::LayoutPose brCenter = mgr.evaluatePose(0.f, ctx, false);
    const xciflow::LayoutPose brSide1  = mgr.evaluatePose(1.f, ctx, false);
    const xciflow::LayoutVisualStyle brVis = mgr.evaluateVisualStyle(xciflow::ArtStyle::Cartridge);
    assert(approx(brVis.bannerOpacity, 1.f));
    assert(approx(brVis.heroAlignT, 1.f));
    assert(approx(brVis.slotStrength, 1.f));
    assert(approx(brVis.slotCutY, 674.f));
    assert(approx(brVis.slotCartWidth, 163.f));
    assert(approx(brVis.slotScale, 0.78f));
    assert(brCenter.y < cfCenter.y - 120.f); // Moved down to bottom strip
    assert(brCenter.scale > brSide1.scale);  // Focused cartridge larger than neighbors
    assert(approx(brSide1.rotYDeg, 0.f));    // Forward-facing row
    assert(brCenter.focusHighlight > 0.99f);
    assert(brCenter.pointerStrength > 0.99f);
    assert(brCenter.reflectionAlpha > 0.1f);

    // 1b. Verify BottomRow cartridge insertion & ejection animation (0 -> 1 -> 0)
    {
        xciflow::LayoutContext insCtx = ctx;
        insCtx.insertDepth = 0.f;
        const xciflow::LayoutPose restPose = mgr.evaluatePose(0.f, insCtx, true);
        assert(maxPoseDiff(restPose, brCenter) < 1e-4f);

        insCtx.insertDepth = 0.5f;
        const xciflow::LayoutPose midPose = mgr.evaluatePose(0.f, insCtx, true);
        assert(midPose.y < restPose.y - 40.f);
        assert(midPose.pointerStrength < 0.05f);

        insCtx.insertDepth = 1.f;
        const xciflow::LayoutPose seatedPose = mgr.evaluatePose(0.f, insCtx, true);
        assert(seatedPose.y < midPose.y - 40.f);
        assert(approx(seatedPose.scale, restPose.scale * xciflow::layout_metrics::kInsertScale, 2e-3f));
        assert(approx(seatedPose.pointerStrength, 0.f));
        assert(approx(seatedPose.reflectionAlpha, 0.f));

        // Ejecting back to insertDepth == 0 restores resting pose identically
        insCtx.insertDepth = 0.f;
        const xciflow::LayoutPose ejectedPose = mgr.evaluatePose(0.f, insCtx, true);
        assert(maxPoseDiff(ejectedPose, restPose) < 1e-4f);
    }

    // 2. Reverse transition BottomRow -> CoverFlow with mid-flight interruption!
    assert(mgr.setActiveById("coverflow", true));
    for (int f = 0; f < 10; ++f) mgr.update(1.f / 60.f);
    assert(mgr.isTransitioning());
    const xciflow::LayoutPose midBeforeInterrupt = mgr.evaluatePose(1.f, ctx, false);
    const xciflow::LayoutVisualStyle midVisBefore = mgr.evaluateVisualStyle(xciflow::ArtStyle::Cartridge);

    // Interrupt mid-transition back to BottomRow -> must be C0 continuous (zero jump!)
    assert(mgr.setActiveById("bottom_row", true));
    const xciflow::LayoutPose midAfterInterrupt = mgr.evaluatePose(1.f, ctx, false);
    const xciflow::LayoutVisualStyle midVisAfter = mgr.evaluateVisualStyle(xciflow::ArtStyle::Cartridge);
    assert(maxPoseDiff(midBeforeInterrupt, midAfterInterrupt) < 1e-3f);
    assert(approx(midVisBefore.bannerOpacity, midVisAfter.bannerOpacity, 1e-3f));
    assert(approx(midVisBefore.heroAlignT, midVisAfter.heroAlignT, 1e-3f));

    for (int f = 0; f < 60; ++f) mgr.update(1.f / 60.f);
    assert(!mgr.isTransitioning());
    assert(maxPoseDiff(mgr.evaluatePose(0.f, ctx, false), brCenter) < 1e-4f);

    // Complete clean reverse back to CoverFlow
    assert(mgr.setActiveById("coverflow", true));
    for (int f = 0; f < 60; ++f) mgr.update(1.f / 60.f);
    assert(!mgr.isTransitioning());
    assert(maxPoseDiff(mgr.evaluatePose(0.f, ctx, false), cfCenter) < 1e-4f);
    assert(maxPoseDiff(mgr.evaluatePose(1.f, ctx, false), cfSide1) < 1e-4f);
    std::cout << "[PASS] testSmoothBidirectionalTransitionsAndMidFlightInterrupt\n";
}

void testLargeLibraryNavigationAndHitTesting() {
    xciflow::LayoutManager mgr;
    assert(mgr.setActiveById("bottom_row", false));

    // Simulate 30 cartridges (far more than 7 visible on screen) and navigate across all of them
    xciflow::LayoutContext ctx{};
    ctx.style = xciflow::ArtStyle::Cartridge;
    ctx.itemCount = 30;
    for (int sel = 0; sel < 30; ++sel) {
        ctx.focusIndex = sel;
        ctx.scroll = static_cast<float>(sel);

        float prevX = -1e9f;
        for (int offset = -3; offset <= 3; ++offset) {
            const xciflow::LayoutPose p = mgr.evaluatePose(static_cast<float>(offset), ctx, false);
            assert(p.x > prevX); // Strictly ordered left-to-right
            assert(approx(p.alpha, 1.f));
            prevX = p.x;
        }
        // Far off-screen cartridges cleanly fade to 0
        assert(approx(mgr.evaluatePose(5.f, ctx, false).alpha, 0.f));
        assert(approx(mgr.evaluatePose(-5.f, ctx, false).alpha, 0.f));
    }

    // Touch hit-testing on centered and neighbor cards in BottomRow
    ctx.focusIndex = 14;
    ctx.scroll = 14.f;
    assert(mgr.hitTest(640.f, 565.f, ctx) == 14);
    assert(mgr.hitTest(640.f - 170.f, 575.f, ctx) == 13);
    assert(mgr.hitTest(640.f + 170.f, 575.f, ctx) == 15);
    assert(mgr.hitTest(640.f + 465.f, 575.f, ctx) == 17);
    assert(mgr.hitTest(640.f, 200.f, ctx) == -1); // Upper banner area does not falsely hit cards

    // Arrow hit-testing in BottomRow vs CoverFlow
    assert(mgr.hitTestArrow(30.f, 576.f, xciflow::ArtStyle::Cartridge) == -1);
    assert(mgr.hitTestArrow(1250.f, 576.f, xciflow::ArtStyle::Cartridge) == +1);
    assert(mgr.hitTestArrow(30.f, 405.f, xciflow::ArtStyle::Cartridge) == 0);

    assert(mgr.setActiveById("coverflow", false));
    assert(mgr.hitTestArrow(30.f, 405.f, xciflow::ArtStyle::Cartridge) == -1);
    assert(mgr.hitTestArrow(1250.f, 405.f, xciflow::ArtStyle::Cartridge) == +1);
    assert(mgr.hitTest(640.f, 400.f, ctx) == 14);
    std::cout << "[PASS] testLargeLibraryNavigationAndHitTesting\n";
}

void testExtensibilityThirdLayout() {
    xciflow::LayoutManager mgr;
    assert(mgr.registerLayout(std::make_unique<MockArcFanLayout>()));
    assert(mgr.count() == 5);
    // Rejects duplicate IDs cleanly
    assert(!mgr.registerLayout(std::make_unique<MockArcFanLayout>()));
    assert(mgr.count() == 5);

    // Cycle 0 (coverflow) -> 1 (boxflow) -> 2 (bottom_row) -> 3 (mock_arc_fan) -> 0
    assert(std::string(mgr.activeId()) == "coverflow");
    assert(mgr.cycleNext(true));
    assert(std::string(mgr.activeId()) == "boxflow");

    // Interrupt mid-flight from 0->1 directly to 3 (multi-way simultaneous blend!)
    xciflow::LayoutContext ctx{};
    ctx.style = xciflow::ArtStyle::Cartridge;
    ctx.itemCount = 10;
    ctx.focusIndex = 5;
    ctx.scroll = 5.f;
    for (int f = 0; f < 10; ++f) mgr.update(1.f / 60.f);
    const xciflow::LayoutPose before3Way = mgr.evaluatePose(2.f, ctx, false);

    assert(mgr.setActiveById("mock_arc_fan", true));
    assert(std::string(mgr.activeId()) == "mock_arc_fan");
    const xciflow::LayoutPose after3Way = mgr.evaluatePose(2.f, ctx, false);
    assert(maxPoseDiff(before3Way, after3Way) < 1e-3f); // C0 continuous across multiple layouts!

    for (int f = 0; f < 60; ++f) mgr.update(1.f / 60.f);
    assert(!mgr.isTransitioning());
    assert(approx(mgr.evaluatePose(2.f, ctx, false).rotZDeg, -15.f));

    // Wrap cleanly back to default 0
    assert(mgr.cycleNext(false));
    assert(mgr.activeIndex() == 0);
    assert(std::string(mgr.activeId()) == "coverflow");
    std::cout << "[PASS] testExtensibilityThirdLayout\n";
}

void testBoxFlowOpenNeighborSpreading() {
    xciflow::LayoutManager mgr;
    assert(mgr.setActiveById("boxflow", false));

    xciflow::LayoutContext ctx{};
    ctx.style = xciflow::ArtStyle::BoxCase;
    ctx.itemCount = 20;
    ctx.focusIndex = 9;
    ctx.scroll = 9.f;
    ctx.boxOpenActive = false;
    ctx.insertDepth = 0.f;

    const xciflow::LayoutPose closedLeft1  = mgr.evaluatePose(-1.f, ctx, false);
    const xciflow::LayoutPose closedRight1 = mgr.evaluatePose(+1.f, ctx, false);
    const xciflow::LayoutPose closedLeft4  = mgr.evaluatePose(-4.f, ctx, false);
    assert(approx(closedLeft1.x, -closedRight1.x));
    assert(closedLeft1.rotYDeg > 35.f);    // Left boxes show their red spine facing camera
    assert(closedRight1.rotYDeg < -35.f);  // Right boxes show their frosted clear plastic edge
    assert(closedLeft4.alpha > 0.9f);      // All 4 boxes on each side remain clearly visible

    // When center box opens, adjacent boxes glide smoothly outward symmetrically with zero jump
    ctx.boxOpenActive = true;
    float prevX = closedRight1.x;
    for (int step = 0; step <= 36; ++step) {
        ctx.insertDepth = static_cast<float>(step) / 36.f;
        const xciflow::LayoutPose r1 = mgr.evaluatePose(+1.f, ctx, false);
        const xciflow::LayoutPose l1 = mgr.evaluatePose(-1.f, ctx, false);
        assert(approx(l1.x, -r1.x, 1e-2f));
        assert(r1.x >= prevX - 1e-3f);
        assert(std::fabs(r1.x - prevX) < 15.f);
        prevX = r1.x;
    }

    ctx.insertDepth = 1.f;
    const xciflow::LayoutPose openRight1 = mgr.evaluatePose(+1.f, ctx, false);
    assert(openRight1.x > closedRight1.x + 100.f);
    assert(openRight1.z < closedRight1.z - 20.f);

    // Closing back to insertDepth == 0 restores exact resting CoverFlow spacing
    ctx.insertDepth = 0.f;
    const xciflow::LayoutPose reclosedRight1 = mgr.evaluatePose(+1.f, ctx, false);
    assert(maxPoseDiff(reclosedRight1, closedRight1) < 1e-4f);

    // Navigating away while mounted: openBoxRelD = -1 keeps focused box (d=0) pinned at x=0
    // while shifting the opened box (d=-1) and further-left boxes cleanly away to avoid overlap!
    ctx.boxOpenActive = true;
    ctx.insertDepth = 1.f;
    ctx.openBoxRelD = -1.f;
    const xciflow::LayoutPose focusedWhileSideOpen = mgr.evaluatePose(0.f, ctx, false);
    const xciflow::LayoutPose openedAtMinus1 = mgr.evaluatePose(-1.f, ctx, true);
    const xciflow::LayoutPose boxAtMinus2 = mgr.evaluatePose(-2.f, ctx, false);
    assert(approx(focusedWhileSideOpen.x, 0.f, 1e-3f));
    assert(openedAtMinus1.x < closedLeft1.x - 60.f);
    assert(boxAtMinus2.x < openedAtMinus1.x - 160.f);

    // CoverFlow & BottomRow also keep mounted cartridge lowered when scrolled to d = -1
    assert(mgr.setActiveById("coverflow", false));
    xciflow::LayoutContext cfCtx{};
    cfCtx.style = xciflow::ArtStyle::Cartridge;
    cfCtx.itemCount = 20;
    cfCtx.focusIndex = 10;
    cfCtx.scroll = 10.f;
    cfCtx.insertDepth = 1.f;
    const xciflow::LayoutPose cfSideRest = mgr.evaluatePose(-1.f, cfCtx, false);
    const xciflow::LayoutPose cfSideIns  = mgr.evaluatePose(-1.f, cfCtx, true);
    const xciflow::LayoutPose cfCenter   = mgr.evaluatePose(0.f, cfCtx, false);
    assert(approx(cfCenter.x, 0.f));
    assert(cfSideIns.y < cfSideRest.y - 60.f);

    assert(mgr.setActiveById("bottom_row", false));
    const xciflow::LayoutPose brSideRest = mgr.evaluatePose(-1.f, cfCtx, false);
    const xciflow::LayoutPose brSideIns  = mgr.evaluatePose(-1.f, cfCtx, true);
    const xciflow::LayoutPose brCenter   = mgr.evaluatePose(0.f, cfCtx, false);
    assert(approx(brCenter.x, 0.f));
    assert(brSideIns.y < brSideRest.y - 50.f);
    std::cout << "[PASS] testBoxFlowOpenNeighborSpreading\n";
}

void testPersistentPrefsDefaultsAndRoundTrip() {
    // 1. Fresh/empty state uses defaults: coverflow layout & cartridge sounds ENABLED
    const xciflow::XciFlowPrefs emptyPrefs = xciflow::parseXciFlowPrefs("");
    assert(emptyPrefs.cartridgeSoundsEnabled == true);
    assert(emptyPrefs.layoutId == "coverflow");
    assert(emptyPrefs.nextendoEnabled == true);
    assert(emptyPrefs.category == 0);

    // 2. Legacy state JSON (before this update) preserves existing values & defaults new fields cleanly
    const std::string legacyJson = R"({"category":1,"nextendo":false,"sel":[4,2,7]})";
    const xciflow::XciFlowPrefs legacyPrefs = xciflow::parseXciFlowPrefs(legacyJson);
    assert(legacyPrefs.category == 1);
    assert(legacyPrefs.nextendoEnabled == false);
    assert(legacyPrefs.cartridgeSoundsEnabled == true);
    assert(legacyPrefs.layoutId == "coverflow");
    assert(legacyPrefs.sel[0] == 4 && legacyPrefs.sel[1] == 2 && legacyPrefs.sel[2] == 7);

    // 3. Disabling cartridge sounds + switching to wii_channels & dark mode persists across restart
    xciflow::XciFlowPrefs saved{};
    saved.category = 0;
    saved.nextendoEnabled = true;
    saved.cartridgeSoundsEnabled = false;
    saved.layoutId = "wii_channels";
    saved.wiiDarkMode = true;
    saved.sel = {9, 3, 1};

    const std::string dumped = xciflow::serializeXciFlowPrefs(saved);
    const xciflow::XciFlowPrefs reloaded = xciflow::parseXciFlowPrefs(dumped);
    assert(reloaded.category == 0);
    assert(reloaded.nextendoEnabled == true);
    assert(reloaded.cartridgeSoundsEnabled == false);
    assert(reloaded.layoutId == "wii_channels");
    assert(reloaded.wiiDarkMode == true);
    assert(reloaded.sel[0] == 9 && reloaded.sel[1] == 3 && reloaded.sel[2] == 1);
    std::cout << "[PASS] testPersistentPrefsDefaultsAndRoundTrip\n";
}

} // namespace

int main() {
    testDefaultAndCycleX();
    testSmoothBidirectionalTransitionsAndMidFlightInterrupt();
    testLargeLibraryNavigationAndHitTesting();
    testExtensibilityThirdLayout();
    testBoxFlowOpenNeighborSpreading();
    testPersistentPrefsDefaultsAndRoundTrip();
    std::cout << "ALL XCIFLOW LAYOUT & PREFS TESTS PASSED!\n";
    return 0;
}
