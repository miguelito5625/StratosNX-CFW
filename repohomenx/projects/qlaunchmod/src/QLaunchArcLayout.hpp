#pragma once

#include <algorithm>
#include <cmath>

namespace qlaunchmod {

struct Vec2f {
    float x = 0.f;
    float y = 0.f;
};

struct ArcPose {
    float x = 640.f;
    float y = 370.f;
    float rotZDeg = 0.f;      // Right-handed +Y-up Z rotation (negative = clockwise, positive = counter-clockwise)
    float scale = 1.f;
    float alpha = 1.f;
    float focusFactor = 0.f;  // 1.0 at center (d == 0), falls off smoothly to 0.0
    float arcU = 0.f;         // Normalized horizontal arc coordinate [-1..+1]
};

namespace arc {

inline constexpr float kPi = 3.14159265358979323846f;

// Canonical 1280x720 corner-to-corner U-arc geometry matching the qLaunch Mod overlay reference:
// - Starts near top-left corner (0, 56)
// - Curves smoothly down through center (640, 370)
// - Rises symmetrically to top-right corner (1280, 56)
inline constexpr float kCenterY      = 370.f;
inline constexpr float kCornerY      = 56.f;
inline constexpr float kArcDropY     = kCenterY - kCornerY; // 314.f
inline constexpr float kCurvePower   = 2.32f;

// Center cartridge dimensions (320x448 aspect = 0.7143)
inline constexpr float kBaseCartW    = 176.f;
inline constexpr float kBaseCartH    = 246.f;
inline constexpr float kBaseIconSize = 188.f;

inline float clamp01(float v) {
    return std::clamp(v, 0.f, 1.f);
}

inline float phase01(float t, float start, float end) {
    if (end <= start) return t >= end ? 1.f : 0.f;
    return clamp01((t - start) / (end - start));
}

inline float easeOutCubic(float t) {
    t = clamp01(t);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

inline float easeInCubic(float t) {
    t = clamp01(t);
    return t * t * t;
}

inline float easeOutQuart(float t) {
    t = clamp01(t);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv * inv;
}

inline float easeOutBackSoft(float t, float overshoot = 0.42f) {
    t = clamp01(t);
    const float u = t - 1.f;
    return 1.f + (overshoot + 1.f) * u * u * u + overshoot * u * u;
}

// Evaluates a point (x, y) in screen pixels on the corner-to-corner U-arc for normalized u in [-1.25..+1.25].
inline Vec2f curvePoint(float u, float screenW = 1280.f, float screenH = 720.f) {
    const float sx = screenW / 1280.f;
    const float sy = screenH / 720.f;
    const float au = std::abs(u);
    const float x = (640.f + 640.f * u) * sx;
    const float y = (kCenterY - kArcDropY * std::pow(au, kCurvePower)) * sy;
    return {x, y};
}

// Evaluates the right-handed +Y-up Z rotation angle (in degrees) following the tangent of the U-arc.
//   u == 0 -> 0 deg (strictly upright)
//   u < 0  -> negative degrees (clockwise, tilting top slightly right as curve descends toward center)
//   u > 0  -> positive degrees (counter-clockwise, tilting top slightly left as curve rises to top-right)
inline float tangentRotZDeg(float u, float screenW = 1280.f, float screenH = 720.f) {
    const float au = std::abs(u);
    if (au < 1e-4f) return 0.f;
    const float sx = screenW / 1280.f;
    const float sy = screenH / 720.f;
    const float dxDu = 640.f * sx;
    // dy/du in screen-down coordinates: negative on right (curve rises -> y decreases), positive on left
    const float dyDu = (u >= 0.f ? -1.f : 1.f) * kArcDropY * kCurvePower * std::pow(au, kCurvePower - 1.f) * sy;
    // In +Y-up space, upward slope is -dyDu, so CCW angle = atan2(-dyDu, dxDu).
    // Applying a 0.72 elegance damping gives ~0 deg at center, ~+-7 deg at d=1, ~+-15 deg at d=2, ~+-23 deg at d=3.
    const float rawDeg = std::atan2(-dyDu, dxDu) * (180.f / kPi);
    return std::clamp(rawDeg * 0.72f, -34.f, 34.f);
}

// Maps continuous carousel offset d = (index - scroll) to normalized arc coordinate u.
// Slightly compresses horizontal spacing toward the steep upper ends so arc-length spacing stays balanced.
inline float arcParamForOffset(float d) {
    const float ad = std::abs(d);
    const float sign = (d < 0.f) ? -1.f : 1.f;
    constexpr float kMaxQuad = 3.5f;
    if (ad <= kMaxQuad) {
        return sign * (0.312f * ad - 0.012f * ad * ad);
    }
    const float base = 0.312f * kMaxQuad - 0.012f * kMaxQuad * kMaxQuad;
    const float slope = 0.312f - 0.024f * kMaxQuad; // 0.228f
    return sign * (base + (ad - kMaxQuad) * slope);
}

// Computes the full animated pose of a cartridge at offset d along the arc.
// overlayAnim in [0..1] drives the entrance/exit choreography:
//   - Opening (isClosing=false): cartridges glide inward along the arc from the nearest upper corner
//     with subtle stagger, gentle scale-up, and smooth fade-in.
//   - Closing (isClosing=true): cartridges glide smoothly back outward along the arc into the upper corners.
inline ArcPose evaluatePose(float d, float overlayAnim, bool isClosing,
                            float screenW = 1280.f, float screenH = 720.f) {
    ArcPose pose{};
    const float ad = std::abs(d);
    const float targetU = arcParamForOffset(d);
    const float focus = std::exp(-d * d * 2.8f);

    // Base resting scale: 1.00 at center, ~0.77 at +-1, ~0.69 at +-2, ~0.63 at +-3
    const float sideScale = std::max(0.56f, 0.80f - 0.056f * ad);
    const float targetScale = sideScale + 0.20f * focus;

    // Edge fade near screen corners so cartridges enter/exit cleanly past +-3.4 slots
    const float edgeVis = 1.f - clamp01((std::abs(targetU) - 0.94f) / 0.24f);

    const float anim = clamp01(overlayAnim);
    float itemT = 1.f;
    if (anim < 0.999f) {
        // Staggered timing: center leads slightly on open and trails slightly on close
        const float ring = std::min(ad, 3.2f);
        if (!isClosing) {
            const float start = 0.08f + ring * 0.055f;
            const float end   = std::min(1.0f, start + 0.62f);
            itemT = easeOutCubic(phase01(anim, start, end));
        } else {
            const float start = (3.2f - ring) * 0.045f;
            const float end   = std::min(1.0f, start + 0.68f);
            itemT = easeOutCubic(phase01(anim, start, end));
        }
    }

    // Slide cartridges along the U-arc itself from/to the nearest upper corner!
    // Left side slides from top-left (-1.18), right side from top-right (+1.18).
    // Center cartridge enters gracefully along the arc from upper-left/center-high with subtle rise & scale.
    float curU = targetU;
    float extraY = 0.f;
    float animScaleMul = 1.f;
    float animAlpha = itemT;

    if (itemT < 0.999f) {
        const float inv = 1.f - itemT;
        if (ad < 0.35f) {
            // Center cartridge glides gently along the upper arc & settles into center focal spot
            const float cornerPull = (d < -0.02f) ? -0.36f : ((d > 0.02f) ? 0.36f : -0.22f);
            curU = targetU + cornerPull * inv * (1.f - focus * 0.45f);
            extraY = -44.f * inv * (screenH / 720.f);
            animScaleMul = 0.80f + 0.20f * easeOutBackSoft(itemT, 0.28f);
        } else {
            const float cornerU = (d < 0.f) ? -1.16f : 1.16f;
            curU = targetU + (cornerU - targetU) * inv * 0.72f;
            animScaleMul = 0.82f + 0.18f * itemT;
        }
        animAlpha = clamp01(itemT * 1.25f);
    }

    const Vec2f pt = curvePoint(curU, screenW, screenH);
    pose.arcU = curU;
    pose.x = pt.x;
    pose.y = pt.y + extraY;
    // Keep center cartridge cleanly straight (0 deg) once settled; blend gently during travel
    pose.rotZDeg = tangentRotZDeg(curU, screenW, screenH) * (1.f - focus * itemT);
    pose.scale = targetScale * animScaleMul;
    pose.focusFactor = focus * itemT;
    pose.alpha = edgeVis * animAlpha;
    return pose;
}

} // namespace arc
} // namespace qlaunchmod
