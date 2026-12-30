#pragma once

#include "QLaunchArcLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qlaunchmod {

// Nintendo Switch HOME Menu launch transition choreography:
//   1. Brief tactile scale bounce (press dip -> spring rebound -> settle) strictly in place
//      on the selected game/app cover tile (no zoom-in / no scale-to-fill / no container transform)
//   2. Smooth full-menu fade-out to pure black (#000000) while keeping the tile anchored in place
//   3. Brief pure-black handoff hold so the screen is 100% black right before the title loads
enum class LaunchAnimPhase : int {
    None = 0,
    Bounce,    // In-place press dip (0.925) -> spring rebound (1.045) -> settle (1.000)
    FadeOut,   // Smooth fade of the entire menu (and anchored tile) to pure #000000
    HoldBlack, // Pure #000000 handoff frame(s) while daemon gives fullscreen focus to the game/app
};

struct LaunchAnimState {
    LaunchAnimPhase phase = LaunchAnimPhase::None;
    float phaseTime = 0.f;
    float totalTime = 0.f;

    // Exact tile geometry on the central HOME cover row at the moment A was pressed
    float srcX = 106.f;
    float srcY = 192.f;
    float srcW = 256.f;
    float srcH = 256.f;
    int hiddenTileIndex = -1;

    // Target software identity for cover lookup & launch handoff
    std::uint64_t artId = 0;
    std::uint64_t launchTitleId = 0;
    bool isResume = false;
    bool isCartridge = false;
    bool isAppletNro = false;
    bool isRunningBadge = false;
    bool handoffTriggered = false;

    bool active() const { return phase != LaunchAnimPhase::None; }
};

struct LaunchAnimFrame {
    bool active = false;
    bool fullyBlack = false;

    // Full-screen smooth fade-out veil to pure black (#000000) drawn above menu & tile
    float menuFadeAlpha = 0.f;
    float vignetteAlpha = 0.f;

    // Anchored game/app cover tile performing ONLY a brief in-place scale bounce
    bool drawTile = false;
    float tileCx = 234.f;
    float tileCy = 320.f;
    float tileScale = 1.f;
    float tileSize = 256.f;
    float tileFlash = 0.f;   // Subtle press sheen during tactile dip

    // Switch cyan selection frame & subtle confirmation ripple around the tile
    float borderAlpha = 1.f;
    float borderExpand = 10.f;
    float ringAlpha = 0.f;
    float ringExpand = 10.f;
};

struct LaunchAnimStepEvents {
    bool triggerHandoff = false; // Fired once screen is guaranteed 100% black & presented
    bool safetyTimeout = false;  // Recovery guard if process never closed after handoff
};

namespace launch_anim {

inline constexpr float kLaunchBounceDur     = 0.165f;
inline constexpr float kLaunchFadeOutDur    = 0.220f;
inline constexpr float kLaunchHandoffDelay  = 0.030f; // ~2 pure-black frames before SMI launch/exit

inline constexpr float kResumeBounceDur     = 0.130f;
inline constexpr float kResumeFadeOutDur    = 0.160f;
inline constexpr float kResumeHandoffDelay  = 0.025f;

inline constexpr float kHoldSafetyTimeout   = 3.200f;

inline float easeInOutCubic(float t) {
    t = arc::clamp01(t);
    return (t < 0.5f)
        ? (4.f * t * t * t)
        : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

inline float bounceDur(const LaunchAnimState& st) {
    return st.isResume ? kResumeBounceDur : kLaunchBounceDur;
}

inline float fadeOutDur(const LaunchAnimState& st) {
    return st.isResume ? kResumeFadeOutDur : kLaunchFadeOutDur;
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
                  bool isCartridge,
                  bool isAppletNro = false,
                  bool isRunningBadge = false) {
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
    st.isAppletNro = isAppletNro;
    st.isRunningBadge = isRunningBadge;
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

    constexpr float kSquashScale  = 0.925f;
    constexpr float kReboundScale = 1.045f;

    switch (st.phase) {
        case LaunchAnimPhase::Bounce: {
            const float dur = bounceDur(st);
            const float p = arc::clamp01(st.phaseTime / dur);

            // Strictly in-place tactile scale bounce:
            //   0.00..0.36: quick press squash (1.000 -> 0.925)
            //   0.36..0.76: crisp elastic rebound (0.925 -> 1.045)
            //   0.76..1.00: smooth settle back to natural tile scale (1.045 -> 1.000)
            float scale = 1.f;
            if (p < 0.36f) {
                const float u = arc::easeOutCubic(p / 0.36f);
                scale = 1.f + (kSquashScale - 1.f) * u;
            } else if (p < 0.76f) {
                const float u = (p - 0.36f) / 0.40f;
                scale = kSquashScale + (kReboundScale - kSquashScale) * arc::easeOutCubic(u);
            } else {
                const float u = (p - 0.76f) / 0.24f;
                scale = kReboundScale + (1.f - kReboundScale) * easeInOutCubic(u);
            }

            f.drawTile = true;
            f.tileCx = srcCx;
            f.tileCy = srcCy;
            f.tileScale = scale;
            f.tileSize = baseSize * scale;
            f.tileFlash = 0.24f * std::sin(arc::phase01(p, 0.04f, 0.72f) * arc::kPi);

            f.borderAlpha = 1.f;
            f.borderExpand = 10.f * scale;
            const float ripT = arc::phase01(p, 0.24f, 1.0f);
            f.ringAlpha = 0.70f * std::sin(ripT * arc::kPi);
            f.ringExpand = 10.f + 18.f * arc::easeOutCubic(ripT);

            // Begin gentle fade-to-black during the settle tail of the bounce
            const float tailFade = arc::phase01(p, 0.58f, 1.0f);
            f.menuFadeAlpha = 0.14f * easeInOutCubic(tailFade);
            f.vignetteAlpha = 0.16f * tailFade;
            break;
        }

        case LaunchAnimPhase::FadeOut: {
            const float dur = fadeOutDur(st);
            const float p = arc::clamp01(st.phaseTime / dur);
            const float fadeEase = easeInOutCubic(p);

            // Tile remains strictly anchored in place at natural scale (1.0) while the entire menu fades to black
            f.drawTile = true;
            f.tileCx = srcCx;
            f.tileCy = srcCy;
            f.tileScale = 1.f;
            f.tileSize = baseSize;
            f.tileFlash = 0.f;

            f.borderAlpha = 1.f;
            f.borderExpand = 10.f;
            f.ringAlpha = 0.f;

            f.menuFadeAlpha = 0.14f + 0.86f * fadeEase;
            f.vignetteAlpha = 0.16f * (1.f - fadeEase);
            f.fullyBlack = (p >= 0.99f || f.menuFadeAlpha >= 0.998f);
            break;
        }

        case LaunchAnimPhase::HoldBlack: {
            f.fullyBlack = true;
            f.menuFadeAlpha = 1.f;
            f.vignetteAlpha = 0.f;
            f.drawTile = false;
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
                st.phase = LaunchAnimPhase::FadeOut;
                st.phaseTime = 0.f;
            }
            break;

        case LaunchAnimPhase::FadeOut:
            if (st.phaseTime >= fadeOutDur(st)) {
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
