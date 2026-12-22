#pragma once

#include "QLaunchArcLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qlaunchmod {

// Choreography mode for virtual cartridge operations in qLaunch Mod.
enum class MountAnimMode : int {
    None = 0,
    InsertOnly,      // No cartridge mounted previously: skip eject and insert directly at top-right
    SwapEjectInsert, // Another cartridge is mounted: eject previous at top-right first, then insert new
    EjectOnly,       // Manual unmount/eject: emerge & slide out from top-right slot
};

// Delta-time choreography phases for virtual cartridge eject & insert at the top-right slot.
enum class MountAnimPhase : int {
    None = 0,          // Normal browsing / standard open-close overlay animations
    ConfirmPulse,      // 1. Lock input, confirmation scale pulse & glow on center cartridge
    OverlayExit,       // 2. Secondary cartridges exit along U-arc; overlay chrome fades revealing crisp HOME
    EjectSlide,        // 3a. Previously mounted cartridge emerges downward/outward from top-right slot
    EjectWaitDone,     // 3b. (EjectOnly) Seamless hold at top-right slot if async unmount still running
    EjectImpact,       // 3c. (EjectOnly) Soft slot close feedback then return control
    InsertMoveToSlot,  // 4a. Selected cartridge glides smoothly to top-right corner & aligns with top edge
    InsertSlide,       // 4b. Firm accelerated slide upward into top-right slot with top-edge clipping
    InsertWaitMount,   // 4c. Seamless hold at top-right slot if async mount still completing
    InsertImpact,      // 4d. Crisp lock-in flash at top-right slot + Tile 0 arrival halo
    ErrorRevert,       // Error path: clean fade/reset + unlock controls with toast
};

struct MountAnimState {
    MountAnimMode mode = MountAnimMode::None;
    MountAnimPhase phase = MountAnimPhase::None;
    float phaseTime = 0.f;
    float totalTime = 0.f;

    // Newly selected cartridge being inserted (InsertOnly / SwapEjectInsert)
    int targetIndex = -1;
    std::uint64_t targetGameId = 0;

    // Previously mounted cartridge being ejected (SwapEjectInsert / EjectOnly)
    bool hasEjectCart = false;
    std::uint64_t ejectGameId = 0;
    bool hadOverlayOpen = false;

    // Async mount/unmount completion flags synced from worker thread
    bool opResultReady = false;
    bool opSucceeded = false;

    // Captured pose when entering ErrorRevert so errors at any stage revert smoothly
    float revertStartX = 640.f;
    float revertStartY = arc::kCenterY;
    float revertStartScale = 1.0f;
    float revertStartChrome = 0.f;

    bool active() const { return phase != MountAnimPhase::None; }
    bool isEjectOnly() const { return mode == MountAnimMode::EjectOnly; }
};

struct MountAnimFrame {
    bool active = false;
    bool renderOverlayLayer = false;      // true if secondary carts or overlay chrome still visible
    float overlayChromeAlpha = 0.f;       // 1..0 for dim/blur, glowing curve, header, title pill, bottom pill
    float secondaryExitT = 0.f;           // 0 = resting on arc, 1 = slid out into upper corners & faded

    // Newly selected cartridge (being inserted)
    bool drawSelectedCart = false;
    float cartX = 640.f;
    float cartY = arc::kCenterY;
    float cartScale = 1.f;
    float cartRotZ = 0.f;
    float cartAlpha = 1.f;
    float confirmGlow = 0.f;
    bool useTopClip = false;
    float clipTopY = 0.f;

    // Previously mounted cartridge (being ejected from top-right slot)
    bool drawEjectCart = false;
    float ejectX = 1096.f;
    float ejectY = -142.f;
    float ejectScale = 0.88f;
    float ejectRotZ = 0.f;
    float ejectAlpha = 0.f;
    bool ejectUseTopClip = false;
    float ejectClipTopY = 0.f;

    // Top-right console cartridge slot visual feedback (emulating physical Switch slot location)
    float slotX = 1096.f;
    float slotVis = 0.f;
    float slotGlow = 0.f;
    float slotFlash = 0.f;
    float errorFlash = 0.f;
    bool waitingOp = false;

    // Arrival highlight halo on Tile 0 of the classic HOME Menu
    float tileArrivalFlash = 0.f;
};

struct MountAnimStepEvents {
    bool enteredEjectSlide = false;
    bool enteredInsertMove = false;
    bool enteredInsertSlide = false;
    bool enteredInsertImpact = false;
    bool enteredEjectImpact = false;
    bool enteredErrorRevert = false;
    bool finishedSuccess = false;
    bool finishedError = false;
};

namespace mount_anim {

inline constexpr float kConfirmPulseDur    = 0.14f;
inline constexpr float kOverlayExitDur     = 0.32f;
inline constexpr float kEjectSlideDur      = 0.44f;
inline constexpr float kEjectImpactDur     = 0.24f;
inline constexpr float kInsertMoveDur      = 0.32f;
inline constexpr float kInsertSlideDur     = 0.36f;
inline constexpr float kInsertImpactDur    = 0.36f;
inline constexpr float kErrorRevertDur     = 0.28f;

// Top-right virtual gamecard slot coordinates (logical 1280x720)
inline constexpr float kSlotX              = 1096.f;
inline constexpr float kSlotClipY          = 10.f;
inline constexpr float kSlotHiddenY        = -142.f; // Completely clipped behind top edge
inline constexpr float kSlotAlignY         = 256.f;  // Upright alignment right below top-right slot
inline constexpr float kEjectEndX          = 1128.f;
inline constexpr float kEjectEndY          = 334.f;
inline constexpr float kSwapParkY          = 424.f;

inline float easeInOutCubic(float t) {
    t = arc::clamp01(t);
    return (t < 0.5f) ? (4.f * t * t * t)
                      : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

inline void startMount(MountAnimState& st, int targetIndex, std::uint64_t targetGameId,
                       bool hasPrevMounted, std::uint64_t prevMountedGameId) {
    st = MountAnimState{};
    st.mode = hasPrevMounted ? MountAnimMode::SwapEjectInsert : MountAnimMode::InsertOnly;
    st.phase = MountAnimPhase::ConfirmPulse;
    st.targetIndex = targetIndex;
    st.targetGameId = targetGameId;
    st.hasEjectCart = hasPrevMounted;
    st.ejectGameId = hasPrevMounted ? prevMountedGameId : 0;
    st.hadOverlayOpen = true;
}

inline void startEject(MountAnimState& st, std::uint64_t mountedGameId, bool overlayWasOpen) {
    st = MountAnimState{};
    st.mode = MountAnimMode::EjectOnly;
    st.hasEjectCart = true;
    st.ejectGameId = mountedGameId;
    st.hadOverlayOpen = overlayWasOpen;
    st.phase = overlayWasOpen ? MountAnimPhase::OverlayExit : MountAnimPhase::EjectSlide;
}

inline void reset(MountAnimState& st) {
    st = MountAnimState{};
}

// Evaluates current visual parameters from state (pure function, safe to call in render or host tests).
inline MountAnimFrame evaluate(const MountAnimState& st) {
    MountAnimFrame f{};
    f.slotX = kSlotX;
    if (!st.active()) return f;
    f.active = true;

    const bool isSwap = (st.mode == MountAnimMode::SwapEjectInsert);
    const bool isEjectOnly = (st.mode == MountAnimMode::EjectOnly);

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
            f.cartScale = 1.00f + 0.05f * bump + 0.025f * arc::easeOutCubic(p);
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.55f + 0.45f * bump;
            break;
        }
        case MountAnimPhase::OverlayExit: {
            const float p = arc::clamp01(st.phaseTime / kOverlayExitDur);
            const float chromeFade = arc::easeOutCubic(arc::phase01(p, 0.00f, 0.85f));
            const float e = easeInOutCubic(p);
            f.renderOverlayLayer = true;
            f.overlayChromeAlpha = 1.f - chromeFade;
            f.secondaryExitT = e;

            if (!isEjectOnly) {
                f.drawSelectedCart = true;
                f.cartX = 640.f;
                // When swapping, smoothly park the new cartridge slightly lower while the old one ejects at top-right
                const float endY = isSwap ? kSwapParkY : arc::kCenterY;
                const float endSc = isSwap ? 0.92f : 1.02f;
                f.cartY = arc::kCenterY + (endY - arc::kCenterY) * e;
                f.cartScale = 1.025f + (endSc - 1.025f) * e;
                f.cartAlpha = 1.f;
                f.confirmGlow = 0.48f * (1.f - 0.35f * p);
            }
            if (isSwap || isEjectOnly) {
                f.slotVis = arc::easeOutCubic(arc::phase01(p, 0.45f, 1.0f));
                f.slotGlow = 0.25f * f.slotVis;
            }
            break;
        }
        case MountAnimPhase::EjectSlide: {
            const float p = arc::clamp01(st.phaseTime / kEjectSlideDur);
            const float slideOut = arc::easeOutCubic(p);
            const float fadeOut = 1.f - arc::easeInCubic(arc::phase01(p, 0.58f, 1.00f));

            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;

            // Keep newly selected cartridge poised cleanly at lower-center during a swap
            if (isSwap) {
                f.drawSelectedCart = true;
                f.cartX = 640.f;
                f.cartY = kSwapParkY + 4.f * std::sin(p * arc::kPi);
                f.cartScale = 0.92f;
                f.cartAlpha = 1.f;
                f.confirmGlow = 0.34f;
            }

            // Previously mounted cartridge emerges downward & slightly outward from the top-right slot
            f.drawEjectCart = true;
            f.ejectX = kSlotX + (kEjectEndX - kSlotX) * arc::easeInCubic(p);
            f.ejectY = kSlotHiddenY + (kEjectEndY - kSlotHiddenY) * slideOut;
            f.ejectScale = 0.86f + 0.06f * slideOut - 0.08f * arc::phase01(p, 0.65f, 1.0f);
            f.ejectRotZ = -7.5f * arc::easeInCubic(arc::phase01(p, 0.28f, 1.0f));
            f.ejectAlpha = fadeOut;
            f.ejectUseTopClip = true;
            f.ejectClipTopY = kSlotClipY;

            f.slotVis = 1.f;
            f.slotGlow = 0.55f * (1.f - 0.45f * p);
            break;
        }
        case MountAnimPhase::EjectWaitDone: {
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.slotVis = 1.f;
            f.slotGlow = 0.42f + 0.28f * std::sin(st.phaseTime * 6.5f);
            f.waitingOp = true;
            break;
        }
        case MountAnimPhase::EjectImpact: {
            const float p = arc::clamp01(st.phaseTime / kEjectImpactDur);
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.slotVis = 1.f - arc::easeInCubic(p);
            f.slotGlow = 0.30f * (1.f - p);
            break;
        }
        case MountAnimPhase::InsertMoveToSlot: {
            const float p = arc::clamp01(st.phaseTime / kInsertMoveDur);
            const float e = easeInOutCubic(p);
            const float startY = isSwap ? kSwapParkY : arc::kCenterY;
            const float startSc = isSwap ? 0.92f : 1.02f;

            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = true;

            // Graceful curved sweep from center to top-right alignment directly under the console slot
            const float arcLift = -26.f * std::sin(p * arc::kPi);
            // Subtle tactile preparation dip in the last 22% before pushing upward into slot
            const float prepDip = 18.f * std::sin(arc::phase01(p, 0.68f, 1.0f) * arc::kPi);
            f.cartX = 640.f + (kSlotX - 640.f) * e;
            f.cartY = startY + (kSlotAlignY - startY) * e + arcLift + prepDip;
            f.cartScale = startSc + (0.90f - startSc) * e;
            // Gentle banking tilt while gliding across, leveling cleanly to 0° upon alignment
            f.cartRotZ = -8.5f * std::sin(p * arc::kPi);
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.36f + 0.24f * e;
            f.slotVis = isSwap ? 1.f : arc::easeOutCubic(p);
            f.slotGlow = 0.30f + 0.20f * e;
            break;
        }
        case MountAnimPhase::InsertSlide: {
            const float p = arc::clamp01(st.phaseTime / kInsertSlideDur);
            // Smooth accelerated insertion push straight upward into the top-right slot
            const float accel = p * p * (2.25f - 1.25f * p);
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = true;
            f.cartX = kSlotX;
            f.cartY = kSlotAlignY + (kSlotHiddenY - kSlotAlignY) * accel;
            f.cartScale = 0.90f - 0.06f * accel;
            f.cartRotZ = 0.f;
            f.cartAlpha = 1.f - arc::phase01(p, 0.90f, 1.00f);
            f.confirmGlow = 0.58f * (1.f - p * 0.55f);
            f.useTopClip = true;
            f.clipTopY = kSlotClipY;
            f.slotVis = 1.f;
            f.slotGlow = 0.38f + 0.62f * arc::easeOutCubic(arc::phase01(p, 0.15f, 1.0f));
            break;
        }
        case MountAnimPhase::InsertWaitMount: {
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = false;
            f.slotVis = 1.f;
            f.slotGlow = 0.65f + 0.35f * std::sin(st.phaseTime * 6.5f);
            f.waitingOp = true;
            break;
        }
        case MountAnimPhase::InsertImpact: {
            const float p = arc::clamp01(st.phaseTime / kInsertImpactDur);
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = false;
            f.slotVis = 1.f - arc::easeInCubic(arc::phase01(p, 0.44f, 1.0f));
            f.slotGlow = (1.f - p) * 0.85f;
            f.slotFlash = 1.f - arc::easeOutCubic(arc::phase01(p, 0.0f, 0.68f));
            f.tileArrivalFlash = std::sin(arc::phase01(p, 0.05f, 0.92f) * arc::kPi);
            break;
        }
        case MountAnimPhase::ErrorRevert: {
            const float p = arc::clamp01(st.phaseTime / kErrorRevertDur);
            const float e = arc::easeOutCubic(p);
            f.renderOverlayLayer = (st.revertStartChrome > 0.01f);
            f.overlayChromeAlpha = st.revertStartChrome * (1.f - e);
            f.secondaryExitT = 1.f;
            f.drawSelectedCart = (!isEjectOnly && st.revertStartY > -95.f);
            f.cartX = st.revertStartX;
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

    // Early error bailout: if the async mount/unmount already failed, revert cleanly right away!
    if (st.opResultReady && !st.opSucceeded &&
        st.phase != MountAnimPhase::ErrorRevert &&
        st.phase != MountAnimPhase::InsertImpact &&
        st.phase != MountAnimPhase::EjectImpact) {
        const MountAnimFrame snap = evaluate(st);
        st.revertStartX = snap.drawSelectedCart ? snap.cartX : kSlotX;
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
                if (st.mode == MountAnimMode::SwapEjectInsert || st.mode == MountAnimMode::EjectOnly) {
                    st.phase = MountAnimPhase::EjectSlide;
                    st.phaseTime = 0.f;
                    ev.enteredEjectSlide = true;
                } else {
                    st.phase = MountAnimPhase::InsertMoveToSlot;
                    st.phaseTime = 0.f;
                    ev.enteredInsertMove = true;
                }
            }
            break;

        case MountAnimPhase::EjectSlide:
            if (st.phaseTime >= kEjectSlideDur) {
                if (st.mode == MountAnimMode::SwapEjectInsert) {
                    st.phase = MountAnimPhase::InsertMoveToSlot;
                    st.phaseTime = 0.f;
                    ev.enteredInsertMove = true;
                } else {
                    // EjectOnly: wait for async unmount if not finished yet
                    if (st.opResultReady) {
                        if (st.opSucceeded) {
                            st.phase = MountAnimPhase::EjectImpact;
                            st.phaseTime = 0.f;
                            ev.enteredEjectImpact = true;
                        } else {
                            st.revertStartX = kSlotX;
                            st.revertStartY = -140.f;
                            st.revertStartScale = 0.88f;
                            st.revertStartChrome = 0.f;
                            st.phase = MountAnimPhase::ErrorRevert;
                            st.phaseTime = 0.f;
                            ev.enteredErrorRevert = true;
                        }
                    } else {
                        st.phase = MountAnimPhase::EjectWaitDone;
                        st.phaseTime = 0.f;
                    }
                }
            }
            break;

        case MountAnimPhase::EjectWaitDone:
            if (st.opResultReady) {
                if (st.opSucceeded) {
                    st.phase = MountAnimPhase::EjectImpact;
                    st.phaseTime = 0.f;
                    ev.enteredEjectImpact = true;
                } else {
                    st.revertStartX = kSlotX;
                    st.revertStartY = -140.f;
                    st.revertStartScale = 0.88f;
                    st.revertStartChrome = 0.f;
                    st.phase = MountAnimPhase::ErrorRevert;
                    st.phaseTime = 0.f;
                    ev.enteredErrorRevert = true;
                }
            }
            break;

        case MountAnimPhase::EjectImpact:
            if (st.phaseTime >= kEjectImpactDur) {
                reset(st);
                ev.finishedSuccess = true;
            }
            break;

        case MountAnimPhase::InsertMoveToSlot:
            if (st.phaseTime >= kInsertMoveDur) {
                st.phase = MountAnimPhase::InsertSlide;
                st.phaseTime = 0.f;
                ev.enteredInsertSlide = true;
            }
            break;

        case MountAnimPhase::InsertSlide:
            if (st.phaseTime >= kInsertSlideDur) {
                if (st.opResultReady) {
                    if (st.opSucceeded) {
                        st.phase = MountAnimPhase::InsertImpact;
                        st.phaseTime = 0.f;
                        ev.enteredInsertImpact = true;
                    } else {
                        st.revertStartX = kSlotX;
                        st.revertStartY = -140.f;
                        st.revertStartScale = 0.86f;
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
            if (st.opResultReady) {
                if (st.opSucceeded) {
                    st.phase = MountAnimPhase::InsertImpact;
                    st.phaseTime = 0.f;
                    ev.enteredInsertImpact = true;
                } else {
                    st.revertStartX = kSlotX;
                    st.revertStartY = -140.f;
                    st.revertStartScale = 0.86f;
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
