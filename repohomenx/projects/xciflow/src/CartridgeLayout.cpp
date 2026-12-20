#include "CartridgeLayout.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace xciflow {
namespace {

inline float lerpScalar(float a, float b, float t) {
    return a + (b - a) * t;
}

inline float smoothstep(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

inline float easeInCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return t * t * t;
}

inline float computeProjScale(float screenH) {
    const float safeH = (screenH > 0.f) ? screenH : 720.f;
    return (safeH * 0.5f) /
           (layout_metrics::kCamZ * std::tan(layout_metrics::kFovYDeg * 0.5f * layout_metrics::kPi / 180.f));
}

} // namespace

LayoutPose LayoutPose::lerp(const LayoutPose& a, const LayoutPose& b, float t) {
    LayoutPose out{};
    out.x               = lerpScalar(a.x, b.x, t);
    out.y               = lerpScalar(a.y, b.y, t);
    out.z               = lerpScalar(a.z, b.z, t);
    out.rotXDeg         = lerpScalar(a.rotXDeg, b.rotXDeg, t);
    out.rotYDeg         = lerpScalar(a.rotYDeg, b.rotYDeg, t);
    out.rotZDeg         = lerpScalar(a.rotZDeg, b.rotZDeg, t);
    out.scale           = lerpScalar(a.scale, b.scale, t);
    out.shadeL          = lerpScalar(a.shadeL, b.shadeL, t);
    out.shadeR          = lerpScalar(a.shadeR, b.shadeR, t);
    out.alpha           = lerpScalar(a.alpha, b.alpha, t);
    out.focusHighlight  = lerpScalar(a.focusHighlight, b.focusHighlight, t);
    out.pointerStrength = lerpScalar(a.pointerStrength, b.pointerStrength, t);
    out.reflectionAlpha = lerpScalar(a.reflectionAlpha, b.reflectionAlpha, t);
    out.thicknessEdge   = lerpScalar(a.thicknessEdge, b.thicknessEdge, t);
    return out;
}

LayoutVisualStyle LayoutVisualStyle::lerp(const LayoutVisualStyle& a, const LayoutVisualStyle& b, float t) {
    LayoutVisualStyle out{};
    out.bannerOpacity      = lerpScalar(a.bannerOpacity, b.bannerOpacity, t);
    out.ambientGlowOpacity = lerpScalar(a.ambientGlowOpacity, b.ambientGlowOpacity, t);
    out.heroAlignT         = lerpScalar(a.heroAlignT, b.heroAlignT, t);
    out.slotStrength       = lerpScalar(a.slotStrength, b.slotStrength, t);
    out.slotCutY           = lerpScalar(a.slotCutY, b.slotCutY, t);
    out.slotCartWidth      = lerpScalar(a.slotCartWidth, b.slotCartWidth, t);
    out.slotScale          = lerpScalar(a.slotScale, b.slotScale, t);
    out.arrowY             = lerpScalar(a.arrowY, b.arrowY, t);
    out.arrowMarginX       = lerpScalar(a.arrowMarginX, b.arrowMarginX, t);
    out.chevronArrowMix    = lerpScalar(a.chevronArrowMix, b.chevronArrowMix, t);
    out.dragPixelsPerItem  = lerpScalar(a.dragPixelsPerItem, b.dragPixelsPerItem, t);
    out.visibleHalfSpan    = std::max(a.visibleHalfSpan, b.visibleHalfSpan);
    out.visibleRadius      = std::max(a.visibleRadius, b.visibleRadius);
    out.impactOriginY      = lerpScalar(a.impactOriginY, b.impactOriginY, t);
    out.impactCartWidth    = lerpScalar(a.impactCartWidth, b.impactCartWidth, t);
    out.wiiChannelMix      = lerpScalar(a.wiiChannelMix, b.wiiChannelMix, t);
    return out;
}

// ===========================================================================
// CoverFlowLayout (Default 3D CoverFlow / WiiFlow presentation)
// ===========================================================================

LayoutPose CoverFlowLayout::computePose(float d, const LayoutContext& ctx, bool isSlotItem) const {
    LayoutPose p{};
    const float ad = std::abs(d);
    const float sign = (d < 0.f) ? -1.f : 1.f;
    const float sideMix = smoothstep(0.f, 1.0f, ad);

    if (ctx.style == ArtStyle::Cartridge) {
        // Classic 3D CoverFlow: centered front cartridge (~377px tall) with 4 angled
        // cartridges fanning cleanly to each side and generous top/bottom black margins.
        const float baseGap = 232.f;
        const float extraStep = 136.f;
        p.x = (ad <= 1.f) ? (d * baseGap)
                          : (sign * (baseGap + (ad - 1.f) * extraStep));
        p.y = layout_metrics::kBaseY;
        p.z = -175.f * sideMix - 74.f * std::max(0.f, ad - 1.f);
        p.rotYDeg = -sign * (42.f * sideMix + 6.f * std::min(ad - 1.f, 2.f) * (ad > 1.f ? 1.f : 0.f));
        p.scale = 1.0f - 0.15f * sideMix - 0.04f * std::max(0.f, ad - 1.f);

        if (isSlotItem && ctx.insertDepth > 0.0005f) {
            // Perspective-aware vertical descent into the cartridge's own virtual slot so
            // it stays cleanly ~47% submerged both at center (d=0) and while browsing away (d!=0).
            const float projScale = computeProjScale(720.f);
            const float depthFactor = layout_metrics::kCamZ / std::max(100.f, layout_metrics::kCamZ - p.z);
            const float worldToScreen = projScale * depthFactor;
            const float restBotY = 360.f - (p.y - layout_metrics::kCartHalfH * p.scale) * worldToScreen;
            const float localCutY = std::min(restBotY + 6.f * depthFactor, 720.f * 0.836f);
            const float insertedScale = p.scale * layout_metrics::kInsertScale;
            const float insertedCartH = 2.f * layout_metrics::kCartHalfH * insertedScale * worldToScreen;
            const float targetTopY = localCutY - (1.f - layout_metrics::kSubmergedRatio) * insertedCartH;
            const float targetMidY = targetTopY + 0.5f * insertedCartH;
            const float insertedWorldY = (360.f - targetMidY) / worldToScreen;
            const float localDescentDeltaY = insertedWorldY - p.y;

            p.y += localDescentDeltaY * ctx.insertDepth;
            const float clamped = std::clamp(ctx.insertDepth, 0.f, 1.f);
            p.scale *= (1.0f - (1.0f - layout_metrics::kInsertScale) * clamped);
        }
    } else {
        // Crisp rounded square icons in the same balanced 3D perspective.
        const float baseGap = 278.f;
        const float extraStep = 162.f;
        p.x = (ad <= 1.f) ? (d * baseGap)
                          : (sign * (baseGap + (ad - 1.f) * extraStep));
        p.y = layout_metrics::kBaseY;
        p.z = -185.f * sideMix - 78.f * std::max(0.f, ad - 1.f);
        p.rotYDeg = -sign * (40.f * sideMix + 5.f * std::min(ad - 1.f, 2.f) * (ad > 1.f ? 1.f : 0.f));
        p.scale = 1.0f - 0.14f * sideMix - 0.04f * std::max(0.f, ad - 1.f);
    }

    // Subtle directional lighting: inner edge brighter, outer recessed edge gently shaded
    const float baseShade = std::clamp(1.0f - 0.14f * sideMix - 0.10f * std::max(0.f, ad - 1.f), 0.34f, 1.0f);
    if (ad < 0.05f) {
        p.shadeL = p.shadeR = 1.0f;
    } else if (d < 0.f) {
        p.shadeL = baseShade * 0.80f;
        p.shadeR = baseShade * 1.00f;
    } else {
        p.shadeL = baseShade * 1.00f;
        p.shadeR = baseShade * 0.80f;
    }

    p.alpha = std::clamp(1.0f - std::max(0.f, ad - 3.65f) * 0.65f, 0.f, 1.f);
    p.focusHighlight = 0.f;
    p.pointerStrength = 0.f;
    p.reflectionAlpha = 0.f;
    p.thicknessEdge = 1.f;
    return p;
}

void CoverFlowLayout::applyEnterAnimation(LayoutPose& pose, float enterProgress01) const {
    const float ep = std::clamp(enterProgress01, 0.f, 1.f);
    if (ep >= 0.999f) return;
    const float ee = easeOutCubic(ep);
    pose.y -= 195.f * (1.f - ee);
    pose.scale *= (0.90f + 0.10f * ee);
    pose.alpha *= std::clamp(ep * 1.45f, 0.f, 1.f);
}

void CoverFlowLayout::applyExitAnimation(LayoutPose& pose, float exitProgress01) const {
    const float p = std::clamp(exitProgress01, 0.f, 1.f);
    const float ei = easeInCubic(p);
    pose.y -= 195.f * ei;
    pose.z -= 22.f * ei;
    pose.scale *= (1.0f - 0.10f * ei);
    pose.alpha *= (1.0f - std::clamp(p * 1.15f, 0.f, 1.f));
}

LayoutVisualStyle CoverFlowLayout::visualStyle(ArtStyle /*style*/) const {
    LayoutVisualStyle s{};
    s.bannerOpacity      = 0.f;
    s.ambientGlowOpacity = 1.f;
    s.heroAlignT         = 0.f;
    s.slotStrength       = 1.f;
    s.slotCutY           = 600.f;
    s.slotCartWidth      = 262.f;
    s.slotScale          = 1.f;
    s.arrowY             = 405.f;
    s.arrowMarginX       = 32.f;
    s.chevronArrowMix    = 0.f;
    s.dragPixelsPerItem  = 220.f;
    s.visibleHalfSpan    = 4.6f;
    s.visibleRadius      = 5;
    s.impactOriginY      = 600.f;
    s.impactCartWidth    = 264.f;
    return s;
}

int CoverFlowLayout::hitTest(float x, float y, const LayoutContext& ctx) const {
    if (ctx.itemCount <= 0 || y < 200.f || y > 620.f) return -1;
    const int center = std::clamp(static_cast<int>(std::lround(ctx.scroll)), 0, ctx.itemCount - 1);
    const float centerHalfW = (ctx.style == ArtStyle::Cartridge) ? 140.f : 142.f;
    if (std::abs(x - 640.f) <= centerHalfW) return center;
    const float step = (ctx.style == ArtStyle::Cartridge) ? 142.f : 165.f;
    const float delta = (x - 640.f) / step;
    return std::clamp(static_cast<int>(std::lround(ctx.scroll + delta)), 0, ctx.itemCount - 1);
}

int CoverFlowLayout::hitTestArrow(float x, float y, ArtStyle /*style*/) const {
    if (y < 340.f || y > 470.f) return 0;
    if (x <= 72.f) return -1;
    if (x >= 1208.f) return +1;
    return 0;
}

// ===========================================================================
// BoxFlowLayout (3D CoverFlow of official Nintendo Switch retail boxes)
// ===========================================================================

LayoutPose BoxFlowLayout::computePose(float d, const LayoutContext& ctx, bool /*isSlotItem*/) const {
    LayoutPose p{};
    const float ad = std::abs(d);
    const float sign = (d < 0.f) ? -1.f : 1.f;
    const float sideMix = smoothstep(0.f, 1.0f, ad);

    if (ctx.style == ArtStyle::BoxCase || ctx.style == ArtStyle::Cartridge) {
        // Authentic retail Switch box CoverFlow: 4 angled cases fanning smoothly to each side
        // with the selected center case slightly larger & forward.
        constexpr float kBaseGap   = 218.f;
        constexpr float kExtraStep = 122.f;
        p.x = (ad <= 1.f) ? (d * kBaseGap)
                          : (sign * (kBaseGap + (ad - 1.f) * kExtraStep));
        p.y = layout_metrics::kBaseY + 8.f * (1.f - sideMix);
        p.z = 18.f * (1.f - sideMix) - 182.f * sideMix - 74.f * std::max(0.f, ad - 1.f);
        p.rotYDeg = -sign * (42.f * sideMix + 5.f * std::min(ad - 1.f, 2.f) * (ad > 1.f ? 1.f : 0.f));
        p.scale = 1.02f - 0.16f * sideMix - 0.045f * std::max(0.f, ad - 1.f);

        // When any visible box is opened like a book (at center OR while browsing away),
        // smoothly spread boxes around ctx.openBoxRelD while pinning the focused box (d=0) at x=0.
        if (ctx.boxOpenActive && ctx.insertDepth > 0.0005f) {
            const float openSpread = smoothstep(0.0f, 0.42f, std::clamp(ctx.insertDepth, 0.f, 1.f));
            const float absOpenD = std::abs(ctx.openBoxRelD);
            const float visibilityFade = 1.f - smoothstep(3.5f, 4.6f, absOpenD);
            const float spreadMag = 108.f * openSpread * visibilityFade *
                                    (1.f - 0.16f * smoothstep(0.f, 1.5f, absOpenD));

            auto rawShift = [&](float sampleD) -> float {
                const float rel = sampleD - ctx.openBoxRelD;
                const float aRel = std::abs(rel);
                if (aRel <= 0.05f) return 0.f;
                const float rSign = (rel < 0.f) ? -1.f : 1.f;
                return rSign * spreadMag * smoothstep(0.05f, 0.85f, aRel);
            };
            const float centerPin = rawShift(0.f);
            p.x += rawShift(d) - centerPin;

            const float relToOpen = std::abs(d - ctx.openBoxRelD);
            if (relToOpen > 0.05f && ad > 0.05f) {
                p.z -= 28.f * openSpread * visibilityFade * smoothstep(0.05f, 0.85f, relToOpen)
                                                          * smoothstep(0.05f, 0.85f, ad);
            }
        }
    } else {
        constexpr float kBaseGap   = 278.f;
        constexpr float kExtraStep = 162.f;
        p.x = (ad <= 1.f) ? (d * kBaseGap)
                          : (sign * (kBaseGap + (ad - 1.f) * kExtraStep));
        p.y = layout_metrics::kBaseY;
        p.z = -185.f * sideMix - 78.f * std::max(0.f, ad - 1.f);
        p.rotYDeg = -sign * (40.f * sideMix + 5.f * std::min(ad - 1.f, 2.f) * (ad > 1.f ? 1.f : 0.f));
        p.scale = 1.0f - 0.14f * sideMix - 0.04f * std::max(0.f, ad - 1.f);
    }

    // Directional depth shading: side boxes gently darkened while keeping vivid artwork legible
    const float baseShade = std::clamp(1.0f - 0.14f * sideMix - 0.08f * std::max(0.f, ad - 1.f), 0.38f, 1.0f);
    if (ad < 0.05f) {
        p.shadeL = p.shadeR = 1.0f;
    } else if (d < 0.f) {
        p.shadeL = baseShade * 0.84f;
        p.shadeR = baseShade * 1.00f;
    } else {
        p.shadeL = baseShade * 1.00f;
        p.shadeR = baseShade * 0.84f;
    }

    p.alpha = std::clamp(1.0f - std::max(0.f, ad - 4.05f) * 0.90f, 0.f, 1.f);
    p.focusHighlight = 0.f;
    p.pointerStrength = 0.f;
    p.reflectionAlpha = 0.f;
    p.thicknessEdge = 1.f;
    return p;
}

void BoxFlowLayout::applyEnterAnimation(LayoutPose& pose, float enterProgress01) const {
    const float ep = std::clamp(enterProgress01, 0.f, 1.f);
    if (ep >= 0.999f) return;
    const float ee = easeOutCubic(ep);
    pose.y -= 195.f * (1.f - ee);
    pose.scale *= (0.90f + 0.10f * ee);
    pose.alpha *= std::clamp(ep * 1.45f, 0.f, 1.f);
}

void BoxFlowLayout::applyExitAnimation(LayoutPose& pose, float exitProgress01) const {
    const float p = std::clamp(exitProgress01, 0.f, 1.f);
    const float ei = easeInCubic(p);
    pose.y -= 195.f * ei;
    pose.z -= 22.f * ei;
    pose.scale *= (1.0f - 0.10f * ei);
    pose.alpha *= (1.0f - std::clamp(p * 1.15f, 0.f, 1.f));
}

LayoutVisualStyle BoxFlowLayout::visualStyle(ArtStyle /*style*/) const {
    LayoutVisualStyle s{};
    s.bannerOpacity      = 0.f;
    s.ambientGlowOpacity = 1.f;
    s.heroAlignT         = 0.f;
    s.slotStrength       = 1.f;
    s.slotCutY           = 600.f;
    s.slotCartWidth      = 262.f;
    s.slotScale          = 1.f;
    s.arrowY             = 405.f;
    s.arrowMarginX       = 32.f;
    s.chevronArrowMix    = 0.f;
    s.dragPixelsPerItem  = 220.f;
    s.visibleHalfSpan    = 4.6f;
    s.visibleRadius      = 5;
    s.impactOriginY      = 600.f;
    s.impactCartWidth    = 264.f;
    return s;
}

int BoxFlowLayout::hitTest(float x, float y, const LayoutContext& ctx) const {
    if (ctx.itemCount <= 0 || y < 185.f || y > 625.f) return -1;
    const int center = std::clamp(static_cast<int>(std::lround(ctx.scroll)), 0, ctx.itemCount - 1);
    const float centerHalfW = (ctx.style == ArtStyle::SquareIcon) ? 142.f : 132.f;
    if (std::abs(x - 640.f) <= centerHalfW) return center;
    const float step = (ctx.style == ArtStyle::SquareIcon) ? 165.f : 138.f;
    const float delta = (x - 640.f) / step;
    return std::clamp(static_cast<int>(std::lround(ctx.scroll + delta)), 0, ctx.itemCount - 1);
}

int BoxFlowLayout::hitTestArrow(float x, float y, ArtStyle /*style*/) const {
    if (y < 340.f || y > 470.f) return 0;
    if (x <= 72.f) return -1;
    if (x >= 1208.f) return +1;
    return 0;
}

// ===========================================================================
// BottomRowLayout (Single horizontal bottom strip + full-screen game banner)
// ===========================================================================

LayoutPose BottomRowLayout::computePose(float d, const LayoutContext& ctx, bool isSlotItem) const {
    LayoutPose p{};
    const float ad = std::abs(d);
    const float sign = (d < 0.f) ? -1.f : 1.f;
    const float focusMix = 1.f - smoothstep(0.f, 0.85f, ad);

    if (ctx.style == ArtStyle::Cartridge) {
        // 7 crisp forward-facing cartridges in a single bottom row (3 left, 1 enlarged center, 3 right).
        // Continuous scrolling supports unlimited library sizes with smooth edge fades.
        constexpr float kBaseGap   = 178.f;
        constexpr float kExtraStep = 156.f;
        p.x = (ad <= 1.f) ? (d * kBaseGap)
                          : (sign * (kBaseGap + (ad - 1.f) * kExtraStep));
        // Focused cartridge sits at wy=-201 (bottom ~672.9 px, strictly above cutY=674 px -> 0 px clip at rest)
        p.y = -226.f + 25.f * focusMix;
        p.z = 26.f * focusMix;
        p.rotYDeg = 0.f;
        p.scale = 0.475f + 0.130f * focusMix; // 0.605 center (~168x234 px), 0.475 side (~128x179 px)

        if (isSlotItem && ctx.insertDepth > 0.0005f) {
            // Smoothly lowers the selected cartridge into the proportional bottom virtual slot
            // so at insertDepth == 1.0 exactly ~47% is submerged below slotCutY = 674 px.
            constexpr float kBottomSlotCutY = 674.f;
            const float projScale = computeProjScale(720.f);
            const float depthFactor = layout_metrics::kCamZ / std::max(100.f, layout_metrics::kCamZ - p.z);
            const float worldToScreen = projScale * depthFactor;
            const float insertedScale = p.scale * layout_metrics::kInsertScale;
            const float insertedCartH = 2.f * layout_metrics::kCartHalfH * insertedScale * worldToScreen;
            const float targetTopY = kBottomSlotCutY - (1.f - layout_metrics::kSubmergedRatio) * insertedCartH;
            const float targetMidY = targetTopY + 0.5f * insertedCartH;
            const float insertedWorldY = (360.f - targetMidY) / worldToScreen;
            const float bottomDescentDeltaY = insertedWorldY - p.y;

            p.y += bottomDescentDeltaY * ctx.insertDepth;
            const float clamped = std::clamp(ctx.insertDepth, 0.f, 1.f);
            p.scale *= (1.0f - (1.0f - layout_metrics::kInsertScale) * clamped);
        }
    } else {
        // Matching 7-card bottom strip for square installed apps and NRO homebrew icons.
        constexpr float kBaseGap   = 184.f;
        constexpr float kExtraStep = 160.f;
        p.x = (ad <= 1.f) ? (d * kBaseGap)
                          : (sign * (kBaseGap + (ad - 1.f) * kExtraStep));
        p.y = -226.f + 14.f * focusMix;
        p.z = 24.f * focusMix;
        p.rotYDeg = 0.f;
        p.scale = 0.50f + 0.135f * focusMix; // 0.635 center (~175x175 px), 0.50 side (~135x135 px)
    }

    // Crisp even illumination: selected cartridge pops at 100%, neighbors slightly toned
    const float shade = 0.85f + 0.15f * focusMix;
    p.shadeL = shade;
    p.shadeR = shade;

    // 7 items [-3..+3] stay at full opacity; smooth fade-out near left/right arrows
    p.alpha = std::clamp(1.0f - std::max(0.f, ad - 3.15f) * 1.15f, 0.f, 1.f);
    const float slotFadeOut = (isSlotItem && ctx.insertDepth > 0.0005f)
        ? (1.f - smoothstep(0.f, 0.28f, std::clamp(ctx.insertDepth, 0.f, 1.f)))
        : 1.f;
    p.focusHighlight = focusMix * (0.28f + 0.72f * slotFadeOut);
    p.pointerStrength = smoothstep(0.55f, 1.0f, focusMix) * slotFadeOut;
    p.reflectionAlpha = 0.28f * (0.72f + 0.28f * focusMix) * slotFadeOut;
    p.thicknessEdge = 0.f;
    return p;
}

void BottomRowLayout::applyEnterAnimation(LayoutPose& pose, float enterProgress01) const {
    const float ep = std::clamp(enterProgress01, 0.f, 1.f);
    if (ep >= 0.999f) return;
    const float ee = easeOutCubic(ep);
    pose.y -= 110.f * (1.f - ee);
    pose.scale *= (0.88f + 0.12f * ee);
    pose.alpha *= std::clamp(ep * 1.5f, 0.f, 1.f);
}

void BottomRowLayout::applyExitAnimation(LayoutPose& pose, float exitProgress01) const {
    const float p = std::clamp(exitProgress01, 0.f, 1.f);
    const float ei = easeInCubic(p);
    pose.y -= 110.f * ei;
    pose.scale *= (1.0f - 0.12f * ei);
    pose.alpha *= (1.0f - std::clamp(p * 1.2f, 0.f, 1.f));
}

LayoutVisualStyle BottomRowLayout::visualStyle(ArtStyle /*style*/) const {
    LayoutVisualStyle s{};
    s.bannerOpacity      = 1.f;
    s.ambientGlowOpacity = 0.14f;
    s.heroAlignT         = 1.f;
    s.slotStrength       = 1.f;
    s.slotCutY           = 674.f;
    s.slotCartWidth      = 163.f;
    s.slotScale          = 0.78f;
    s.arrowY             = 576.f;
    s.arrowMarginX       = 34.f;
    s.chevronArrowMix    = 1.f;
    s.dragPixelsPerItem  = 152.f;
    s.visibleHalfSpan    = 4.2f;
    s.visibleRadius      = 5;
    s.impactOriginY      = 674.f;
    s.impactCartWidth    = 163.f;
    return s;
}

int BottomRowLayout::hitTest(float x, float y, const LayoutContext& ctx) const {
    if (ctx.itemCount <= 0 || y < 430.f || y > 708.f) return -1;

    const float projScale = computeProjScale(720.f);
    const float halfW = (ctx.style == ArtStyle::Cartridge) ? layout_metrics::kCartHalfW : layout_metrics::kIconHalf;
    const float halfH = (ctx.style == ArtStyle::Cartridge) ? layout_metrics::kCartHalfH : layout_metrics::kIconHalf;

    const int center = std::clamp(static_cast<int>(std::lround(ctx.scroll)), 0, ctx.itemCount - 1);
    std::vector<int> candidates;
    candidates.reserve(9);
    for (int i = std::max(0, center - 4); i <= std::min(ctx.itemCount - 1, center + 4); ++i) {
        if (std::abs(static_cast<float>(i) - ctx.scroll) <= 3.8f) {
            candidates.push_back(i);
        }
    }
    // Check front-to-back (closest to center first) so the raised center item wins overlap
    std::sort(candidates.begin(), candidates.end(), [&](int a, int b) {
        return std::abs(static_cast<float>(a) - ctx.scroll) <
               std::abs(static_cast<float>(b) - ctx.scroll);
    });

    for (int idx : candidates) {
        const float d = static_cast<float>(idx) - ctx.scroll;
        const LayoutPose pose = computePose(d, ctx, false);
        if (pose.alpha <= 0.10f) continue;
        const float depthFactor = layout_metrics::kCamZ / std::max(100.f, layout_metrics::kCamZ - pose.z);
        const float sx = 640.f + pose.x * projScale * depthFactor;
        const float sy = 360.f - pose.y * projScale * depthFactor;
        const float hw = halfW * pose.scale * projScale * depthFactor + 6.f;
        const float hh = halfH * pose.scale * projScale * depthFactor + 6.f;
        if (x >= sx - hw && x <= sx + hw && y >= sy - hh && y <= sy + hh) {
            return idx;
        }
    }
    return -1;
}

int BottomRowLayout::hitTestArrow(float x, float y, ArtStyle /*style*/) const {
    if (y < 508.f || y > 644.f) return 0;
    if (x <= 76.f) return -1;
    if (x >= 1204.f) return +1;
    return 0;
}

// ===========================================================================
// WiiChannelsLayout (Light minimalist Wii Menu 4x3 Channel Grid + Fullscreen)
// ===========================================================================

LayoutPose WiiChannelsLayout::computePose(float d, const LayoutContext& /*ctx*/, bool /*isSlotItem*/) const {
    LayoutPose p{};
    // Gently fold outgoing carousel items inward toward the 4x3 grid center while fading out
    const float col = std::clamp(d, -2.5f, 2.5f);
    p.x = col * 118.f;
    p.y = -10.f;
    p.z = -180.f;
    p.rotXDeg = 0.f;
    p.rotYDeg = 0.f;
    p.rotZDeg = 0.f;
    p.scale = 0.62f;
    p.shadeL = 1.f;
    p.shadeR = 1.f;
    p.alpha = 0.f;
    p.focusHighlight = 0.f;
    p.pointerStrength = 0.f;
    p.reflectionAlpha = 0.f;
    p.thicknessEdge = 0.f;
    return p;
}

void WiiChannelsLayout::applyEnterAnimation(LayoutPose& pose, float enterProgress01) const {
    pose.alpha *= std::clamp(enterProgress01, 0.f, 1.f);
}

void WiiChannelsLayout::applyExitAnimation(LayoutPose& pose, float exitProgress01) const {
    pose.alpha *= (1.f - std::clamp(exitProgress01, 0.f, 1.f));
}

LayoutVisualStyle WiiChannelsLayout::visualStyle(ArtStyle /*style*/) const {
    LayoutVisualStyle s{};
    s.bannerOpacity      = 0.f;
    s.ambientGlowOpacity = 0.f;
    s.heroAlignT         = 0.f;
    s.slotStrength       = 0.f;
    s.slotCutY           = 600.f;
    s.slotCartWidth      = 262.f;
    s.slotScale          = 1.f;
    s.arrowY             = 360.f;
    s.arrowMarginX       = 32.f;
    s.chevronArrowMix    = 1.f;
    s.dragPixelsPerItem  = 220.f;
    s.visibleHalfSpan    = 4.6f;
    s.visibleRadius      = 5;
    s.impactOriginY      = 600.f;
    s.impactCartWidth    = 264.f;
    s.wiiChannelMix      = 1.f;
    return s;
}

int WiiChannelsLayout::hitTest(float /*x*/, float /*y*/, const LayoutContext& /*ctx*/) const {
    // Touch hit-testing in Wii Channels mode is handled directly by WiiChannelView.
    return -1;
}

int WiiChannelsLayout::hitTestArrow(float /*x*/, float /*y*/, ArtStyle /*style*/) const {
    return 0;
}

} // namespace xciflow
