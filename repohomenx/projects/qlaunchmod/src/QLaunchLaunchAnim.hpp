#pragma once

#include "QLaunchArcLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qlaunchmod {

// Authentic Nintendo Switch HOME Menu launch transition choreography:
//   1. Tactile press squash & elastic scale bounce on the selected tile with luminous cyan flash
//   2. Origin-anchored container transform (scale-to-fill) + uniform icon zoom-in toward center
//   3. Simultaneous directional sweep fade-out of the rest of the HOME menu to pure black (#000000)
//   4. Brief pure-black handoff hold so the screen is 100% black right before the game's loading screen
enum class LaunchAnimPhase : int {
    None = 0,
    Bounce,      // Tactile press dip (0.935) -> spring overshoot (1.075) + focus border flash
    ExpandSweep, // Container morphs from tile origin to 1280x720 + icon zooms & dissolves + menu sweeps to black
    HoldBlack,   // Pure #000000 handoff frame(s) while daemon gives fullscreen focus to the game
};

struct LaunchAnimState {
    LaunchAnimPhase phase = LaunchAnimPhase::None;
    float phaseTime = 0.f;
    float totalTime = 0.f;

    // Visual source geometry (exact tile rect on screen at the moment A was pressed)
    float srcX = 106.f;
    float srcY = 192.f;
    float srcW = 256.f;
    float srcH = 256.f;
    int hiddenTileIndex = -1;

    // Target software identity for cover lookup & handoff
    std::uint64_t artId = 0;
    std::uint64_t launchTitleId = 0;
    bool isResume = false;
    bool isCartridge = false;
    bool handoffTriggered = false;

    bool active() const { return phase != LaunchAnimPhase::None; }
};

struct LaunchAnimFrame {
    bool active = false;
    bool fullyBlack = false;

    // Background menu fade-out & subtle directional black sweep
    float menuFadeAlpha = 0.f;     // Uniform darkening of the rest of the menu (0..1)
    float sweepFrontX = -200.f;    // Leading X edge of the soft horizontal sweep veil
    float sweepWidth = 420.f;      // Soft feathered gradient width of the sweep edge
    float sweepAlpha = 0.f;        // Opacity of the directional sweep veil (0..1)
    float sweepDir = 1.f;          // +1 = left-to-right from tile origin, -1 = right-to-left

    // Expanding container transform (morphs smoothly from bounced tile bounds to 1280x720)
    bool drawContainer = false;
    float contX = 106.f;
    float contY = 192.f;
    float contW = 256.f;
    float contH = 256.f;
    float contRadius = 6.f;
    float contFillAlpha = 0.f;     // Deepens cleanly to solid #000000 as container fills viewport

    // Launching game icon (strict 1:1 uniform scale, zero aspect distortion)
    bool drawIcon = false;
    float iconCx = 234.f;
    float iconCy = 320.f;
    float iconSize = 256.f;
    float iconRadius = 4.f;
    float iconAlpha = 1.f;
    float iconFlash = 0.f;         // Crisp white/cyan highlight sheen during tactile press bounce

    // Animated Switch cyan selection frame & outward launch confirmation ripple
    float borderAlpha = 0.f;
    float borderExpand = 9.f;
    float ringAlpha = 0.f;
    float ringExpand = 10.f;
};

struct LaunchAnimStepEvents {
    bool triggerHandoff = false; // Fired once screen is guaranteed 100% black & presented
    bool safetyTimeout = false;  // Recovery guard if process never closed after handoff
};

namespace launch_anim {

inline constexpr float kLaunchBounceDur     = 0.145f;
inline constexpr float kLaunchExpandDur     = 0.315f;
inline constexpr float kLaunchHandoffDelay  = 0.035f; // ~2 black frames presented before SMI launch/exit

inline constexpr float kResumeBounceDur     = 0.110f;
inline constexpr float kResumeExpandDur     = 0.230f;
inline constexpr float kResumeHandoffDelay  = 0.030f;

inline constexpr float kHoldSafetyTimeout   = 3.200f;

inline float easeInOutQuart(float t) {
    t = arc::clamp01(t);
    return (t < 0.5f)
        ? (8.f * t * t * t * t)
        : (1.f - std::pow(-2.f * t + 2.f, 4.f) * 0.5f);
}

inline float easeInQuad(float t) {
    t = arc::clamp01(t);
    return t * t;
}

inline float bounceDur(const LaunchAnimState& st) {
    return st.isResume ? kResumeBounceDur : kLaunchBounceDur;
}

inline float expandDur(const LaunchAnimState& st) {
    return st.isResume ? kResumeExpandDur : kLaunchExpandDur;
}

inline float handoffDelay(const LaunchAnimState& st) {
    return st.isResume ? kResumeHandoffDelay : kLaunchHandoffDelay;
}

inline void start(LaunchAnimState& st,
                  float srcX, float srcY, float srcW, float srcH,
                  int hiddenTileIndex,
                  std::uint64_t artId,
                  std::uint64_t launchTitleId,
                  bool isResume,
                  bool isCartridge) {
    st = LaunchAnimState{};
    st.phase = LaunchAnimPhase::Bounce;
    st.srcX = srcX;
    st.srcY = srcY;
    st.srcW = std::max(32.f, srcW);
    st.srcH = std::max(32.f, srcH);
    st.hiddenTileIndex = hiddenTileIndex;
    st.artId = artId;
    st.launchTitleId = launchTitleId;
    st.isResume = isResume;
    st.isCartridge = isCartridge;
}

inline void reset(LaunchAnimState& st) {
    st = LaunchAnimState{};
}

inline LaunchAnimFrame evaluate(const LaunchAnimState& st) {
    LaunchAnimFrame f{};
    if (!st.active()) return f;
    f.active = true;

    const float srcCx = st.srcX + st.srcW * 0.5f;
    const float srcCy = st.srcY + st.srcH * 0.5f;
    const float baseSize = std::min(st.srcW, st.srcH);
    f.sweepDir = (srcCx <= 640.f) ? 1.f : -1.f;

    constexpr float kSquashScale   = 0.935f;
    constexpr float kReboundScale  = 1.075f;
    constexpr float kPeakIconScale = 2.28f; // Crisp 1:1 zoom-in (~584px) inside fullscreen container

    switch (st.phase) {
        case LaunchAnimPhase::Bounce: {
            const float dur = bounceDur(st);
            const float p = arc::clamp01(st.phaseTime / dur);

            // First 38%: crisp tactile inward press (1.00 -> 0.935);
            // Remaining 62%: elastic spring rebound (0.935 -> 1.075) with gentle lift.
            float scale = 1.f;
            float liftY = 0.f;
            if (p < 0.38f) {
                const float u = arc::easeOutCubic(p / 0.38f);
                scale = 1.f + (kSquashScale - 1.f) * u;
                liftY = 2.f * u;
            } else {
                const float u = (p - 0.38f) / 0.62f;
                const float eb = arc::easeOutBackSoft(u, 0.55f);
                scale = kSquashScale + (kReboundScale - kSquashScale) * eb;
                liftY = 2.f * (1.f - u) - 4.f * arc::easeOutCubic(u);
            }

            const float sz = baseSize * scale;
            f.menuFadeAlpha = 0.16f * arc::easeOutCubic(p);
            f.sweepAlpha = 0.20f * arc::easeOutCubic(arc::phase01(p, 0.30f, 1.0f));
            f.sweepFrontX = (f.sweepDir > 0.f)
                ? (srcCx - 120.f + 220.f * p)
                : (srcCx + 120.f - 220.f * p);
            f.sweepWidth = 380.f;

            f.drawContainer = true;
            f.contW = sz;
            f.contH = sz;
            f.contX = srcCx - sz * 0.5f;
            f.contY = srcCy + liftY - sz * 0.5f;
            f.contRadius = 5.f;
            f.contFillAlpha = 0.12f * p;

            f.drawIcon = true;
            f.iconCx = srcCx;
            f.iconCy = srcCy + liftY;
            f.iconSize = sz;
            f.iconRadius = 4.f;
            f.iconAlpha = 1.f;
            // Subtle white sheen right at press peak
            f.iconFlash = 0.26f * std::sin(arc::phase01(p, 0.05f, 0.85f) * arc::kPi);

            f.borderAlpha = 1.f;
            f.borderExpand = 9.f + 2.5f * arc::phase01(p, 0.38f, 1.0f);
            f.ringAlpha = 0.85f * arc::easeOutCubic(arc::phase01(p, 0.22f, 1.0f));
            f.ringExpand = 10.f + 22.f * arc::easeOutCubic(arc::phase01(p, 0.22f, 1.0f));
            break;
        }

        case LaunchAnimPhase::ExpandSweep: {
            const float dur = expandDur(st);
            const float p = arc::clamp01(st.phaseTime / dur);
            const float eContainer = easeInOutQuart(p);
            const float eCenter    = arc::easeOutCubic(p);
            const float eZoom      = easeInOutQuart(arc::phase01(p, 0.0f, 0.94f));

            // 1. Rest of the menu fades smoothly to black with a subtle directional sweep
            const float fadeT = arc::phase01(p, 0.00f, 0.88f);
            const float fadeEase = (fadeT < 0.5f)
                ? (4.f * fadeT * fadeT * fadeT)
                : (1.f - std::pow(-2.f * fadeT + 2.f, 3.f) * 0.5f);
            f.menuFadeAlpha = 0.16f + 0.84f * fadeEase;
            f.sweepAlpha = arc::clamp01(0.20f + 0.80f * arc::easeOutCubic(arc::phase01(p, 0.00f, 0.65f)));
            f.sweepWidth = 440.f;
            if (f.sweepDir > 0.f) {
                f.sweepFrontX = (srcCx + 100.f) + (1520.f - (srcCx + 100.f)) * arc::easeOutCubic(arc::phase01(p, 0.0f, 0.82f));
            } else {
                f.sweepFrontX = (srcCx - 100.f) + (-240.f - (srcCx - 100.f)) * arc::easeOutCubic(arc::phase01(p, 0.0f, 0.82f));
            }

            // 2. Container transform expanding from the bounced tile bounds to fill 1280x720
            const float startSz = baseSize * kReboundScale;
            const float startCx = srcCx;
            const float startCy = srcCy - 4.f;
            const float startX  = startCx - startSz * 0.5f;
            const float startY  = startCy - startSz * 0.5f;

            f.drawContainer = true;
            f.contX = startX + (0.f - startX) * eContainer;
            f.contY = startY + (0.f - startY) * eContainer;
            f.contW = startSz + (1280.f - startSz) * eContainer;
            f.contH = startSz + (720.f - startSz) * eContainer;
            f.contRadius = 5.f * (1.f - eContainer);
            // Smoothly darkens into pure black #000000 as the container swallows the viewport
            f.contFillAlpha = 0.12f + 0.88f * arc::easeOutCubic(arc::phase01(p, 0.04f, 0.86f));

            // 3. Game icon zooms cleanly from origin toward center (strict 1:1 ratio, zero squash),
            //    dissolving softly into the pure black loading screen right before handoff.
            const float zoomScale = kReboundScale + (kPeakIconScale - kReboundScale) * eZoom;
            f.drawIcon = true;
            f.iconCx = startCx + (640.f - startCx) * eCenter;
            f.iconCy = startCy + (360.f - startCy) * eCenter;
            f.iconSize = baseSize * zoomScale;
            f.iconRadius = 4.f + 14.f * eCenter;
            f.iconAlpha = 1.f - easeInQuad(arc::phase01(p, 0.42f, 0.96f));
            f.iconFlash = 0.f;

            // 4. Focus frame & outward ripple ring expand & fade out gracefully during early expansion
            f.borderAlpha = 1.f - arc::easeOutCubic(arc::phase01(p, 0.00f, 0.36f));
            f.borderExpand = 11.5f + 14.f * arc::phase01(p, 0.00f, 0.36f);
            f.ringAlpha = 0.85f * (1.f - arc::easeOutCubic(arc::phase01(p, 0.00f, 0.48f)));
            f.ringExpand = 32.f + 72.f * arc::easeOutCubic(arc::phase01(p, 0.00f, 0.48f));

            f.fullyBlack = (p >= 0.985f && f.iconAlpha <= 0.01f);
            break;
        }

        case LaunchAnimPhase::HoldBlack: {
            f.fullyBlack = true;
            f.menuFadeAlpha = 1.f;
            f.sweepAlpha = 0.f;
            f.drawContainer = true;
            f.contX = 0.f;
            f.contY = 0.f;
            f.contW = 1280.f;
            f.contH = 720.f;
            f.contRadius = 0.f;
            f.contFillAlpha = 1.f;
            f.drawIcon = false;
            f.iconAlpha = 0.f;
            break;
        }

        case LaunchAnimPhase::None:
        default:
            break;
    }

    return f;
}

inline LaunchAnimStepEvents step(LaunchAnimState& st, float dt) {
    LaunchAnimStepEvents ev{};
    if (!st.active()) return ev;

    const float clampedDt = std::max(0.f, std::min(dt, 0.05f));
    st.phaseTime += clampedDt;
    st.totalTime += clampedDt;

    switch (st.phase) {
        case LaunchAnimPhase::Bounce:
            if (st.phaseTime >= bounceDur(st)) {
                st.phase = LaunchAnimPhase::ExpandSweep;
                st.phaseTime = 0.f;
            }
            break;

        case LaunchAnimPhase::ExpandSweep:
            if (st.phaseTime >= expandDur(st)) {
                st.phase = LaunchAnimPhase::HoldBlack;
                st.phaseTime = 0.f;
            }
            break;

        case LaunchAnimPhase::HoldBlack:
            if (!st.handoffTriggered && st.phaseTime >= handoffDelay(st)) {
                st.handoffTriggered = true;
                ev.triggerHandoff = true;
            } else if (st.handoffTriggered && st.phaseTime >= kHoldSafetyTimeout) {
                reset(st);
                ev.safetyTimeout = true;
            }
            break;

        case LaunchAnimPhase::None:
        default:
            break;
    }

    return ev;
}

} // namespace launch_anim
} // namespace qlaunchmod
