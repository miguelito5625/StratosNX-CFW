#pragma once

#include "QLaunchArcLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qlaunchmod {

// Delta-time choreography phases when pressing A to mount a cartridge in qLaunch Mod.
enum class MountAnimPhase : int {
    None = 0,         // Normal browsing / standard open-close overlay animations
    ConfirmPulse,     // 1. Lock input, confirmation scale pulse & glow on center cartridge
    OverlayExit,      // 2. Secondary cartridges exit along U-arc; backdrop/line/UI fade out revealing crisp HOME
    InsertPrep,       // 3a. Selected cartridge alone over crisp HOME lifts/dips slightly; top slot opens
    InsertSlide,      // 3b. Firm accelerated slide upward into the top console slot with clip & glow
    InsertWaitMount,  // 4a. Seamless hold at top slot if async mount is still completing (never stalls UI)
    InsertImpact,     // 4b. Crisp lock-in flash at slot + Tile 0 arrival halo, then return control
    ErrorRevert,      // Error path: clean fade/reset + unlock controls with toast
};

struct MountAnimState {
    MountAnimPhase phase = MountAnimPhase::None;
    float phaseTime = 0.f;
    float totalTime = 0.f;
    int targetIndex = -1;
    std::uint64_t targetGameId = 0;

    // Async mount completion flags synced from worker thread
    bool mountResultReady = false;
    bool mountSucceeded = false;

    // Captured pose when entering ErrorRevert so errors at any stage revert smoothly
    float revertStartY = arc::kCenterY;
    float revertStartScale = 1.03f;
    float revertStartChrome = 0.f;

    bool active() const { return phase != MountAnimPhase::None; }
};

struct MountAnimFrame {
    bool active = false;
    bool renderOverlayLayer = false;      // true if secondary carts or overlay chrome still visible
    float overlayChromeAlpha = 0.f;       // 1..0 for dim/blur, glowing curve, header, title pill, bottom pill
    float secondaryExitT = 0.f;           // 0 = resting on arc, 1 = slid out into upper corners & faded

    // Selected cartridge foreground transform (logical 1280x720)
    bool drawSelectedCart = false;
    float cartX = 640.f;
    float cartY = arc::kCenterY;
    float cartScale = 1.f;
    float cartAlpha = 1.f;
    float confirmGlow = 0.f;
    bool useTopClip = false;
    float clipTopY = 0.f;

    // Top console cartridge slot visual feedback
    float slotVis = 0.f;
    float slotGlow = 0.f;
    float slotFlash = 0.f;
    float errorFlash = 0.f;
    bool waitingMount = false;

    // Arrival highlight halo on Tile 0 of the classic HOME Menu
    float tileArrivalFlash = 0.f;
};

struct MountAnimStepEvents {
    bool enteredInsertSlide = false;
    bool enteredImpact = false;
    bool enteredErrorRevert = false;
    bool finishedSuccess = false;
    bool finishedError = false;
};

namespace mount_anim {

inline constexpr float kConfirmPulseDur = 0.16f;
inline constexpr float kOverlayExitDur  = 0.36f;
inline constexpr float kInsertPrepDur   = 0.22f;
inline constexpr float kInsertSlideDur  = 0.36f;
inline constexpr float kInsertImpactDur = 0.36f;
inline constexpr float kErrorRevertDur  = 0.30f;

inline constexpr float kSlotClipY       = 10.f;
inline constexpr float kPrepPeakY       = 398.f;
inline constexpr float kInsertedEndY    = -132.f;

inline float easeInOutCubic(float t) {
    t = arc::clamp01(t);
    return (t < 0.5f) ? (4.f * t * t * t)
                      : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

inline void start(MountAnimState& st, int targetIndex, std::uint64_t targetGameId) {
    st = MountAnimState{};
    st.phase = MountAnimPhase::ConfirmPulse;
    st.targetIndex = targetIndex;
    st.targetGameId = targetGameId;
}

inline void reset(MountAnimState& st) {
    st = MountAnimState{};
}

// Evaluates current visual parameters from state (pure function, safe to call in render or tests).
inline MountAnimFrame evaluate(const MountAnimState& st) {
    MountAnimFrame f{};
    if (!st.active()) return f;
    f.active = true;

    switch (st.phase) {
        case MountAnimPhase::ConfirmPulse: {
            const float p = arc::clamp01(st.phaseTime / kConfirmPulseDur);
            const float bump = std::sin(p * arc::kPi);
            f.renderOverlayLayer = true;
            f.overlayChromeAlpha = 1.f;
            f.secondaryExitT = 0.f;
            f.drawSelectedCart = true;
            f.cartX = 640.f;
            f.cartY = arc::kCenterY - 4.f * bump;
            f.cartScale = 1.00f + 0.055f * bump + 0.03f * arc::easeOutCubic(p);
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.55f + 0.45f * bump;
            break;
        }
        case MountAnimPhase::OverlayExit: {
            const float p = arc::clamp01(st.phaseTime / kOverlayExitDur);
            const float chromeFade = arc::easeOutCubic(arc::phase01(p, 0.00f, 0.86f));
            f.renderOverlayLayer = true;
            f.overlayChromeAlpha = 1.f - chromeFade;
            f.secondaryExitT = easeInOutCubic(p);
            f.drawSelectedCart = true;
            f.cartX = 640.f;
            f.cartY = arc::kCenterY;
            f.cartScale = 1.03f + 0.02f * std::sin(p * arc::kPi);
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.50f * (1.f - 0.35f * p);
            break;
        }
        case MountAnimPhase::InsertPrep: {
            const float p = arc::clamp01(st.phaseTime / kInsertPrepDur);
            const float e = easeInOutCubic(p);
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = true;
            f.cartX = 640.f;
            // Subtle tactile anticipation dip before sliding firmly upward into the top console slot
            f.cartY = arc::kCenterY + (kPrepPeakY - arc::kCenterY) * e;
            f.cartScale = 1.03f + 0.05f * e;
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.32f + 0.25f * e;
            f.slotVis = arc::easeOutCubic(p);
            f.slotGlow = 0.28f * arc::easeOutCubic(p);
            break;
        }
        case MountAnimPhase::InsertSlide: {
            const float p = arc::clamp01(st.phaseTime / kInsertSlideDur);
            // Smooth accelerated insertion curve: decisive push upward with controlled entry
            const float accel = p * p * (2.25f - 1.25f * p);
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = true;
            f.cartX = 640.f;
            f.cartY = kPrepPeakY + (kInsertedEndY - kPrepPeakY) * accel;
            f.cartScale = 1.08f - 0.20f * accel;
            f.cartAlpha = 1.f - arc::phase01(p, 0.90f, 1.00f);
            f.confirmGlow = 0.55f * (1.f - p * 0.55f);
            f.useTopClip = true;
            f.clipTopY = kSlotClipY;
            f.slotVis = 1.f;
            f.slotGlow = 0.28f + 0.72f * arc::easeOutCubic(arc::phase01(p, 0.20f, 1.0f));
            break;
        }
        case MountAnimPhase::InsertWaitMount: {
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = false;
            f.slotVis = 1.f;
            f.slotGlow = 0.65f + 0.35f * std::sin(st.phaseTime * 6.5f);
            f.waitingMount = true;
            break;
        }
        case MountAnimPhase::InsertImpact: {
            const float p = arc::clamp01(st.phaseTime / kInsertImpactDur);
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = false;
            f.slotVis = 1.f - arc::easeInCubic(arc::phase01(p, 0.42f, 1.0f));
            f.slotGlow = (1.f - p) * 0.85f;
            f.slotFlash = 1.f - arc::easeOutCubic(arc::phase01(p, 0.0f, 0.65f));
            f.tileArrivalFlash = std::sin(arc::phase01(p, 0.05f, 0.92f) * arc::kPi);
            break;
        }
        case MountAnimPhase::ErrorRevert: {
            const float p = arc::clamp01(st.phaseTime / kErrorRevertDur);
            const float e = arc::easeOutCubic(p);
            f.renderOverlayLayer = (st.revertStartChrome > 0.01f);
            f.overlayChromeAlpha = st.revertStartChrome * (1.f - e);
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = (st.revertStartY > -90.f);
            f.cartX = 640.f;
            f.cartY = st.revertStartY + 26.f * e;
            f.cartScale = st.revertStartScale * (1.f - 0.14f * e);
            f.cartAlpha = 1.f - e;
            f.slotVis = 1.f - e;
            f.errorFlash = 1.f - e;
            break;
        }
        case MountAnimPhase::None:
        default:
            break;
    }
    return f;
}

// Advances the choreography by delta-time dt and emits transition events for audio/UI hooks.
inline MountAnimStepEvents step(MountAnimState& st, float dt) {
    MountAnimStepEvents ev{};
    if (!st.active()) return ev;

    const float clampedDt = std::max(0.f, std::min(dt, 0.05f));
    st.phaseTime += clampedDt;
    st.totalTime += clampedDt;

    // Early error bailout: if the async mount already failed, revert cleanly right away!
    if (st.mountResultReady && !st.mountSucceeded &&
        st.phase != MountAnimPhase::ErrorRevert &&
        st.phase != MountAnimPhase::InsertImpact) {
        const MountAnimFrame snap = evaluate(st);
        st.revertStartY = snap.drawSelectedCart ? snap.cartY : -140.f;
        st.revertStartScale = snap.cartScale;
        st.revertStartChrome = snap.overlayChromeAlpha;
        st.phase = MountAnimPhase::ErrorRevert;
        st.phaseTime = 0.f;
        ev.enteredErrorRevert = true;
        return ev;
    }

    switch (st.phase) {
        case MountAnimPhase::ConfirmPulse:
            if (st.phaseTime >= kConfirmPulseDur) {
                st.phase = MountAnimPhase::OverlayExit;
                st.phaseTime = 0.f;
            }
            break;

        case MountAnimPhase::OverlayExit:
            if (st.phaseTime >= kOverlayExitDur) {
                st.phase = MountAnimPhase::InsertPrep;
                st.phaseTime = 0.f;
            }
            break;

        case MountAnimPhase::InsertPrep:
            if (st.phaseTime >= kInsertPrepDur) {
                st.phase = MountAnimPhase::InsertSlide;
                st.phaseTime = 0.f;
                ev.enteredInsertSlide = true;
            }
            break;

        case MountAnimPhase::InsertSlide:
            if (st.phaseTime >= kInsertSlideDur) {
                if (st.mountResultReady) {
                    if (st.mountSucceeded) {
                        st.phase = MountAnimPhase::InsertImpact;
                        st.phaseTime = 0.f;
                        ev.enteredImpact = true;
                    } else {
                        st.revertStartY = -140.f;
                        st.revertStartScale = 0.88f;
                        st.revertStartChrome = 0.f;
                        st.phase = MountAnimPhase::ErrorRevert;
                        st.phaseTime = 0.f;
                        ev.enteredErrorRevert = true;
                    }
                } else {
                    st.phase = MountAnimPhase::InsertWaitMount;
                    st.phaseTime = 0.f;
                }
            }
            break;

        case MountAnimPhase::InsertWaitMount:
            if (st.mountResultReady) {
                if (st.mountSucceeded) {
                    st.phase = MountAnimPhase::InsertImpact;
                    st.phaseTime = 0.f;
                    ev.enteredImpact = true;
                } else {
                    st.revertStartY = -140.f;
                    st.revertStartScale = 0.88f;
                    st.revertStartChrome = 0.f;
                    st.phase = MountAnimPhase::ErrorRevert;
                    st.phaseTime = 0.f;
                    ev.enteredErrorRevert = true;
                }
            }
            break;

        case MountAnimPhase::InsertImpact:
            if (st.phaseTime >= kInsertImpactDur) {
                reset(st);
                ev.finishedSuccess = true;
            }
            break;

        case MountAnimPhase::ErrorRevert:
            if (st.phaseTime >= kErrorRevertDur) {
                reset(st);
                ev.finishedError = true;
            }
            break;

        case MountAnimPhase::None:
        default:
            break;
    }

    return ev;
}

} // namespace mount_anim
} // namespace qlaunchmod
