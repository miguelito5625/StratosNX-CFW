#pragma once

#include "QLaunchArcLayout.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace qlaunchmod {

// Choreography mode for virtual cartridge operations in qLaunch Mod.
enum class MountAnimMode : int {
    None = 0,
    InsertOnly,      // Case A: No cartridge mounted -> overlay exits, slot fades in, cart rotates 180° & seats halfway
    SwapEjectInsert, // Case B: Cartridge mounted + A on new -> eject old back into arc -> overlay exits -> insert new 180° halfway
    EjectToOverlay,  // Case C: Y pressed with overlay open -> eject old from slot, slot fades out, cart rotates 0° back into arc, overlay stays open
    EjectFromHome,   // Case D: Manual eject from base HOME (+ menu / Settings) -> slide out of slot, rotate & fade, slot fades out
};

// Delta-time choreography phases for virtual cartridge eject, swap, and half-inserted mounting.
enum class MountAnimPhase : int {
    None = 0,          // Normal browsing / standard open-close overlay animations
    ConfirmPulse,      // 1. Lock input, confirmation scale pulse & glow on center cartridge (InsertOnly / SwapEjectInsert)
    EjectSlideOut,     // 2a. Previously mounted cartridge slides downward out of top-right slot (clipped at slot opening)
    EjectReturnToArc,  // 2b. Ejected cartridge rotates 180° -> carousel orientation & glides smoothly into its arc slot
    EjectFadeOutHome,  // 2c. (EjectFromHome) Ejected cartridge glides gently away & fades while slot fades out
    EjectWaitDone,     // 2d. Seamless hold if async unmount is still completing (never stalls UI)
    OverlayExit,       // 3. Secondary cartridges (including newly ejected one) exit along U-arc; overlay chrome fades out
    InsertMoveToSlot,  // 4a. Selected cartridge travels to top-right slot while smoothly rotating 0° -> -180° (bottom up)
    InsertSlide,       // 4b. Smooth push upward into top-right slot stopping EXACTLY halfway inside (y = 104, clipped)
    InsertWaitMount,   // 4c. Seamless hold half-inserted in slot if async mount is still completing
    InsertImpact,      // 4d. Crisp lock-in flash at slot + Tile 0 arrival halo, keeping cart persistently half-inserted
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

    // Previously mounted cartridge being ejected (SwapEjectInsert / EjectToOverlay / EjectFromHome)
    bool hasEjectCart = false;
    std::uint64_t ejectGameId = 0;
    int ejectInsertIdx = 0;          // Index in filtered overlay list where ejected cart re-enters
    float ejectReturnD = 0.f;        // Target carousel offset d relative to current scroll
    float ejectReturnX = 640.f;      // Exact landing X on the U-arc
    float ejectReturnY = arc::kCenterY;
    float ejectReturnRotZ = 0.f;     // Exact landing tangential rotation on the U-arc (0° at center)
    float ejectReturnScale = 1.f;    // Exact landing scale on the U-arc
    bool ejectShiftLeft = false;     // Whether existing items < ejectInsertIdx shift left (true) or >= shift right (false)

    // Async mount/unmount completion flags synced from worker thread
    bool opResultReady = false;
    bool opSucceeded = false;

    // Captured pose when entering ErrorRevert so errors at any stage revert cleanly
    float revertStartX = 640.f;
    float revertStartY = arc::kCenterY;
    float revertStartRotZ = 0.f;
    float revertStartScale = 1.0f;
    float revertStartChrome = 0.f;
    float revertStartSlotVis = 0.f;

    bool active() const { return phase != MountAnimPhase::None; }
    bool isEjectOnly() const {
        return mode == MountAnimMode::EjectToOverlay || mode == MountAnimMode::EjectFromHome;
    }
    bool keepsOverlayOpen() const { return mode == MountAnimMode::EjectToOverlay; }
};

struct MountAnimFrame {
    bool active = false;
    bool renderOverlayLayer = false;      // true if overlay dim/blur, curve, UI, or secondary carts are visible
    float overlayChromeAlpha = 0.f;       // 1..0 for dim/blur, glowing curve, header, title pill, bottom pill
    float secondaryExitT = 0.f;           // 0 = resting on arc, 1 = slid out into upper corners & faded
    float carouselGapOpen = 0.f;          // 0..1 smooth space opening in overlay carousel for returning ejected cart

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
    float ejectX = 1126.f;
    float ejectY = 60.f;
    float ejectScale = 0.78f;
    float ejectRotZ = -180.f;
    float ejectAlpha = 0.f;
    bool ejectUseTopClip = false;
    float ejectClipTopY = 0.f;

    // Top-right virtual cartridge slot (aligned with the top bar)
    float slotX = 1126.f;
    float slotY = 60.f;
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
    bool enteredEjectReturn = false;
    bool enteredOverlayExit = false;
    bool enteredInsertMove = false;
    bool enteredInsertSlide = false;
    bool enteredInsertImpact = false;
    bool enteredErrorRevert = false;
    bool finishedSuccess = false;
    bool finishedError = false;
};

namespace mount_anim {

inline constexpr float kConfirmPulseDur    = 0.13f;
inline constexpr float kEjectSlideOutDur   = 0.28f;
inline constexpr float kEjectReturnDur     = 0.40f;
inline constexpr float kEjectFadeHomeDur   = 0.28f;
inline constexpr float kOverlayExitDur     = 0.34f;
inline constexpr float kInsertMoveDur      = 0.42f;
inline constexpr float kInsertSlideDur     = 0.34f;
inline constexpr float kInsertImpactDur    = 0.34f;
inline constexpr float kErrorRevertDur     = 0.28f;

// Canonical top-right slot geometry (matches QLaunchSlotRenderer.hpp 1:1),
// positioned in the top-right corner aligned with the top bar (avatar & centered status)
// and strictly clear above the HOME game icon row (kTileY = 192).
inline constexpr float kSlotX              = 1126.f;
inline constexpr float kSlotY              = 60.f;
inline constexpr float kSlotClipY          = kSlotY;
inline constexpr float kSlotCartScale      = 0.78f;
inline constexpr float kSlotHalfInsertedY  = kSlotY; // Exact 50% depth inside slot (bottom ~156 < 192)
inline constexpr float kSlotEmergedY       = 212.f;  // Fully clear just beneath the slot opening

inline float easeInOutCubic(float t) {
    t = arc::clamp01(t);
    return (t < 0.5f) ? (4.f * t * t * t)
                      : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

inline void configureEjectLanding(MountAnimState& st, int ejectInsertIdx, float returnD, bool shiftLeft) {
    st.ejectInsertIdx = ejectInsertIdx;
    st.ejectReturnD = returnD;
    st.ejectShiftLeft = shiftLeft;
    const float clampedD = std::clamp(returnD, -2.5f, 2.5f);
    const ArcPose landing = arc::evaluatePose(clampedD, 1.f, false, 1280.f, 720.f);
    st.ejectReturnX = landing.x;
    st.ejectReturnY = landing.y;
    st.ejectReturnRotZ = landing.rotZDeg;
    st.ejectReturnScale = landing.scale;
}

// Case A (hasPrevMounted=false) & Case B (hasPrevMounted=true)
inline void startMount(MountAnimState& st, int targetIndex, std::uint64_t targetGameId,
                       bool hasPrevMounted, std::uint64_t prevMountedGameId,
                       int ejectInsertIdx = 0, float ejectReturnD = 1.f, bool ejectShiftLeft = false) {
    st = MountAnimState{};
    st.mode = hasPrevMounted ? MountAnimMode::SwapEjectInsert : MountAnimMode::InsertOnly;
    st.phase = MountAnimPhase::ConfirmPulse;
    st.targetIndex = targetIndex;
    st.targetGameId = targetGameId;
    st.hasEjectCart = hasPrevMounted;
    st.ejectGameId = hasPrevMounted ? prevMountedGameId : 0;
    if (hasPrevMounted) {
        configureEjectLanding(st, ejectInsertIdx, ejectReturnD, ejectShiftLeft);
    }
}

// Case C: Y pressed while overlay is open -> eject from top-right slot, fade slot out, return cart into open carousel
inline void startEjectToOverlay(MountAnimState& st, std::uint64_t mountedGameId,
                                int ejectInsertIdx, float ejectReturnD, bool ejectShiftLeft) {
    st = MountAnimState{};
    st.mode = MountAnimMode::EjectToOverlay;
    st.phase = MountAnimPhase::EjectSlideOut;
    st.hasEjectCart = true;
    st.ejectGameId = mountedGameId;
    configureEjectLanding(st, ejectInsertIdx, ejectReturnD, ejectShiftLeft);
}

// Case D: Manual eject from base HOME (+ menu / Settings) when overlay is closed
inline void startEjectFromHome(MountAnimState& st, std::uint64_t mountedGameId) {
    st = MountAnimState{};
    st.mode = MountAnimMode::EjectFromHome;
    st.phase = MountAnimPhase::EjectSlideOut;
    st.hasEjectCart = true;
    st.ejectGameId = mountedGameId;
}

inline void reset(MountAnimState& st) {
    st = MountAnimState{};
}

// Evaluates current visual parameters from state (pure function, safe to call in render or host tests).
inline MountAnimFrame evaluate(const MountAnimState& st) {
    MountAnimFrame f{};
    f.slotX = kSlotX;
    f.slotY = kSlotY;
    if (!st.active()) return f;
    f.active = true;

    const bool isSwap = (st.mode == MountAnimMode::SwapEjectInsert);
    const bool isEjectOverlay = (st.mode == MountAnimMode::EjectToOverlay);
    const bool isEjectHome = (st.mode == MountAnimMode::EjectFromHome);

    switch (st.phase) {
        case MountAnimPhase::ConfirmPulse: {
            const float p = arc::clamp01(st.phaseTime / kConfirmPulseDur);
            const float bump = std::sin(p * arc::kPi);
            f.renderOverlayLayer = true;
            f.overlayChromeAlpha = 1.f;
            f.secondaryExitT = 0.f;

            // Selected center cartridge confirmation scale & glow pulse
            f.drawSelectedCart = true;
            f.cartX = 640.f;
            f.cartY = arc::kCenterY - 4.f * bump;
            f.cartScale = 1.00f + 0.05f * bump + 0.02f * arc::easeOutCubic(p);
            f.cartRotZ = 0.f;
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.55f + 0.45f * bump;

            if (isSwap) {
                // Previously inserted cartridge still resting half-inserted in top-right slot
                f.slotVis = 1.f;
                f.drawEjectCart = true;
                f.ejectX = kSlotX;
                f.ejectY = kSlotHalfInsertedY;
                f.ejectScale = kSlotCartScale;
                f.ejectRotZ = -180.f;
                f.ejectAlpha = 1.f;
                f.ejectUseTopClip = true;
                f.ejectClipTopY = kSlotClipY;
            }
            break;
        }
        case MountAnimPhase::EjectSlideOut: {
            const float p = arc::clamp01(st.phaseTime / kEjectSlideOutDur);
            const float e = arc::easeOutCubic(p);

            f.renderOverlayLayer = !isEjectHome;
            f.overlayChromeAlpha = isEjectHome ? 0.f : 1.f;
            f.secondaryExitT = 0.f;

            if (isSwap) {
                f.drawSelectedCart = true;
                f.cartX = 640.f;
                f.cartY = arc::kCenterY;
                f.cartScale = 1.02f;
                f.cartRotZ = 0.f;
                f.cartAlpha = 1.f;
                f.confirmGlow = 0.45f;
            }

            // Old cartridge slides straight DOWN out of the top-right slot (still vertical 180°, clipped at slot seam)
            f.slotVis = 1.f;
            f.slotGlow = 0.48f * (1.f - 0.3f * p);
            f.drawEjectCart = true;
            f.ejectX = kSlotX;
            f.ejectY = kSlotHalfInsertedY + (kSlotEmergedY - kSlotHalfInsertedY) * e;
            f.ejectScale = kSlotCartScale;
            f.ejectRotZ = -180.f;
            f.ejectAlpha = 1.f;
            f.ejectUseTopClip = true;
            f.ejectClipTopY = kSlotClipY;
            break;
        }
        case MountAnimPhase::EjectReturnToArc: {
            const float p = arc::clamp01(st.phaseTime / kEjectReturnDur);
            const float e = easeInOutCubic(p);

            f.renderOverlayLayer = true;
            f.overlayChromeAlpha = 1.f;
            f.secondaryExitT = 0.f;
            // Smoothly open space in the overlay carousel so the returning cartridge lands with zero overlap
            f.carouselGapOpen = e;

            if (isSwap) {
                f.drawSelectedCart = true;
                f.cartX = 640.f;
                f.cartY = arc::kCenterY;
                f.cartScale = 1.02f;
                f.cartRotZ = 0.f;
                f.cartAlpha = 1.f;
                f.confirmGlow = 0.45f;
                // Keep slot visible in Case B because the new cartridge is about to enter it!
                f.slotVis = 1.f;
                f.slotGlow = 0.32f * (1.f - p);
            } else if (isEjectOverlay) {
                // Case C: no cartridge remains mounted -> virtual slot smoothly fades out!
                f.slotVis = 1.f - arc::easeInCubic(arc::phase01(p, 0.08f, 0.72f));
                f.slotGlow = 0.25f * f.slotVis;
            }

            // Returning cartridge arcs gracefully from below top-right slot into its carousel position,
            // rotating smoothly from -180° back to upright normal orientation (ejectReturnRotZ, 0° at center)
            const float arcDrop = 34.f * std::sin(p * arc::kPi);
            f.drawEjectCart = true;
            f.ejectX = kSlotX + (st.ejectReturnX - kSlotX) * e;
            f.ejectY = kSlotEmergedY + (st.ejectReturnY - kSlotEmergedY) * e + arcDrop;
            f.ejectScale = kSlotCartScale + (st.ejectReturnScale - kSlotCartScale) * e;
            f.ejectRotZ = -180.f + (st.ejectReturnRotZ - (-180.f)) * e;
            f.ejectAlpha = (std::abs(st.ejectReturnD) > 2.6f) ? (1.f - arc::phase01(p, 0.65f, 1.0f)) : 1.f;
            f.ejectUseTopClip = false;
            break;
        }
        case MountAnimPhase::EjectFadeOutHome: {
            const float p = arc::clamp01(st.phaseTime / kEjectFadeHomeDur);
            const float e = easeInOutCubic(p);

            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.slotVis = 1.f - arc::easeInCubic(p);
            f.slotGlow = 0.22f * f.slotVis;

            f.drawEjectCart = true;
            f.ejectX = kSlotX + 18.f * e;
            f.ejectY = kSlotEmergedY + 76.f * e;
            f.ejectScale = kSlotCartScale * (1.f - 0.14f * e);
            f.ejectRotZ = -180.f + 180.f * e;
            f.ejectAlpha = 1.f - arc::easeInCubic(arc::phase01(p, 0.20f, 1.0f));
            f.ejectUseTopClip = false;
            break;
        }
        case MountAnimPhase::EjectWaitDone: {
            f.renderOverlayLayer = isEjectOverlay;
            f.overlayChromeAlpha = isEjectOverlay ? 1.f : 0.f;
            f.carouselGapOpen = isEjectOverlay ? 1.f : 0.f;
            f.slotVis = 0.f;
            f.waitingOp = true;
            if (isEjectOverlay) {
                f.drawEjectCart = (std::abs(st.ejectReturnD) <= 2.6f);
                f.ejectX = st.ejectReturnX;
                f.ejectY = st.ejectReturnY;
                f.ejectScale = st.ejectReturnScale;
                f.ejectRotZ = st.ejectReturnRotZ;
                f.ejectAlpha = 1.f;
            }
            break;
        }
        case MountAnimPhase::OverlayExit: {
            const float p = arc::clamp01(st.phaseTime / kOverlayExitDur);
            const float chromeFade = arc::easeOutCubic(arc::phase01(p, 0.00f, 0.85f));
            const float exitE = easeInOutCubic(p);

            f.renderOverlayLayer = true;
            f.overlayChromeAlpha = 1.f - chromeFade;
            f.secondaryExitT = exitE;
            f.carouselGapOpen = isSwap ? 1.f : 0.f;

            // Selected center cartridge stays poised prominently in foreground while overlay clears
            f.drawSelectedCart = true;
            f.cartX = 640.f;
            f.cartY = arc::kCenterY;
            f.cartScale = 1.02f + 0.015f * std::sin(p * arc::kPi);
            f.cartRotZ = 0.f;
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.48f * (1.f - 0.25f * p);

            // In Case B, the newly ejected cartridge exits smoothly along the U-arc with the other secondary carts!
            if (isSwap && std::abs(st.ejectReturnD) <= 3.6f) {
                const ArcPose exitPose = arc::evaluatePose(
                    st.ejectReturnD, arc::clamp01(1.f - exitE), /*isClosing=*/true, 1280.f, 720.f);
                if (exitPose.alpha > 0.01f) {
                    f.drawEjectCart = true;
                    f.ejectX = exitPose.x;
                    f.ejectY = exitPose.y;
                    f.ejectScale = exitPose.scale;
                    f.ejectRotZ = exitPose.rotZDeg;
                    f.ejectAlpha = exitPose.alpha;
                }
            }

            // Case A: fade virtual slot smoothly in during the second half of OverlayExit; Case B: stays visible
            f.slotVis = isSwap ? 1.f : arc::easeOutCubic(arc::phase01(p, 0.40f, 1.0f));
            f.slotGlow = 0.25f * f.slotVis;
            break;
        }
        case MountAnimPhase::InsertMoveToSlot: {
            const float p = arc::clamp01(st.phaseTime / kInsertMoveDur);
            const float e = easeInOutCubic(p);

            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;

            // Selected cartridge glides smoothly from center to right below the top-right slot,
            // rotating cleanly from 0° -> -180° (strictly vertical with bottom pointing UP)
            const float arcLift = -24.f * std::sin(p * arc::kPi);
            const float prepDip = 12.f * std::sin(arc::phase01(p, 0.72f, 1.0f) * arc::kPi);
            f.drawSelectedCart = true;
            f.cartX = 640.f + (kSlotX - 640.f) * e;
            f.cartY = arc::kCenterY + (kSlotEmergedY - arc::kCenterY) * e + arcLift + prepDip;
            f.cartScale = 1.02f + (kSlotCartScale - 1.02f) * e;
            f.cartRotZ = -180.f * e;
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.36f + 0.22f * e;

            f.slotVis = 1.f;
            f.slotGlow = 0.28f + 0.26f * e;
            break;
        }
        case MountAnimPhase::InsertSlide: {
            const float p = arc::clamp01(st.phaseTime / kInsertSlideDur);
            // Smooth firm upward seating push stopping EXACTLY at half-inserted depth (y = kSlotHalfInsertedY)
            const float e = easeInOutCubic(p);

            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;

            f.drawSelectedCart = true;
            f.cartX = kSlotX;
            f.cartY = kSlotEmergedY + (kSlotHalfInsertedY - kSlotEmergedY) * e;
            f.cartScale = kSlotCartScale;
            f.cartRotZ = -180.f; // Strictly vertical, upside-down (bottom edge going into slot)
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.54f * (1.f - 0.60f * p);
            f.useTopClip = true;
            f.clipTopY = kSlotClipY;

            f.slotVis = 1.f;
            f.slotGlow = 0.45f + 0.55f * arc::easeOutCubic(arc::phase01(p, 0.15f, 1.0f));
            break;
        }
        case MountAnimPhase::InsertWaitMount: {
            // Holds smoothly half-inserted inside the top-right slot while async mount finishes
            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;

            f.drawSelectedCart = true;
            f.cartX = kSlotX;
            f.cartY = kSlotHalfInsertedY;
            f.cartScale = kSlotCartScale;
            f.cartRotZ = -180.f;
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.18f;
            f.useTopClip = true;
            f.clipTopY = kSlotClipY;

            f.slotVis = 1.f;
            f.slotGlow = 0.55f + 0.35f * std::sin(st.phaseTime * 6.5f);
            f.waitingOp = true;
            break;
        }
        case MountAnimPhase::InsertImpact: {
            const float p = arc::clamp01(st.phaseTime / kInsertImpactDur);
            // Subtle 2.5px mechanical lock-in micro-seat settling cleanly back to exact kSlotHalfInsertedY
            const float seatMicro = -2.5f * std::sin(arc::phase01(p, 0.f, 0.45f) * arc::kPi);

            f.renderOverlayLayer = false;
            f.overlayChromeAlpha = 0.f;
            f.secondaryExitT = 1.f;

            // Cartridge remains visible and half-inserted at exact resting coordinates for zero-pop handoff!
            f.drawSelectedCart = true;
            f.cartX = kSlotX;
            f.cartY = kSlotHalfInsertedY + seatMicro;
            f.cartScale = kSlotCartScale;
            f.cartRotZ = -180.f;
            f.cartAlpha = 1.f;
            f.confirmGlow = 0.25f * (1.f - p);
            f.useTopClip = true;
            f.clipTopY = kSlotClipY;

            f.slotVis = 1.f; // Slot stays persistently visible!
            f.slotGlow = (1.f - p) * 0.80f;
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
            f.drawSelectedCart = (!st.isEjectOnly());
            f.cartX = st.revertStartX;
            f.cartY = st.revertStartY + 26.f * e;
            f.cartScale = st.revertStartScale * (1.f - 0.14f * e);
            f.cartRotZ = st.revertStartRotZ;
            f.cartAlpha = 1.f - e;
            f.slotVis = st.revertStartSlotVis * (1.f - e);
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

    // Early error bailout: if async mount/unmount already failed, revert cleanly & restore controls!
    if (st.opResultReady && !st.opSucceeded &&
        st.phase != MountAnimPhase::ErrorRevert &&
        st.phase != MountAnimPhase::InsertImpact) {
        const MountAnimFrame snap = evaluate(st);
        st.revertStartX = snap.drawSelectedCart ? snap.cartX : kSlotX;
        st.revertStartY = snap.drawSelectedCart ? snap.cartY : kSlotEmergedY;
        st.revertStartRotZ = snap.drawSelectedCart ? snap.cartRotZ : 0.f;
        st.revertStartScale = snap.drawSelectedCart ? snap.cartScale : kSlotCartScale;
        st.revertStartChrome = snap.overlayChromeAlpha;
        st.revertStartSlotVis = snap.slotVis;
        st.phase = MountAnimPhase::ErrorRevert;
        st.phaseTime = 0.f;
        ev.enteredErrorRevert = true;
        return ev;
    }

    switch (st.phase) {
        case MountAnimPhase::ConfirmPulse:
            if (st.phaseTime >= kConfirmPulseDur) {
                if (st.mode == MountAnimMode::SwapEjectInsert) {
                    st.phase = MountAnimPhase::EjectSlideOut;
                    st.phaseTime = 0.f;
                    ev.enteredEjectSlide = true;
                } else {
                    st.phase = MountAnimPhase::OverlayExit;
                    st.phaseTime = 0.f;
                    ev.enteredOverlayExit = true;
                }
            }
            break;

        case MountAnimPhase::EjectSlideOut:
            if (st.phaseTime >= kEjectSlideOutDur) {
                if (st.mode == MountAnimMode::EjectFromHome) {
                    st.phase = MountAnimPhase::EjectFadeOutHome;
                    st.phaseTime = 0.f;
                } else {
                    st.phase = MountAnimPhase::EjectReturnToArc;
                    st.phaseTime = 0.f;
                    ev.enteredEjectReturn = true;
                }
            }
            break;

        case MountAnimPhase::EjectReturnToArc:
            if (st.phaseTime >= kEjectReturnDur) {
                if (st.mode == MountAnimMode::SwapEjectInsert) {
                    st.phase = MountAnimPhase::OverlayExit;
                    st.phaseTime = 0.f;
                    ev.enteredOverlayExit = true;
                } else {
                    // EjectToOverlay: wait for async unmount if not finished yet, else complete cleanly
                    if (st.opResultReady) {
                        if (st.opSucceeded) {
                            reset(st);
                            ev.finishedSuccess = true;
                        } else {
                            st.revertStartX = kSlotX;
                            st.revertStartY = kSlotEmergedY;
                            st.revertStartChrome = 0.f;
                            st.revertStartSlotVis = 0.f;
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

        case MountAnimPhase::EjectFadeOutHome:
            if (st.phaseTime >= kEjectFadeHomeDur) {
                if (st.opResultReady) {
                    if (st.opSucceeded) {
                        reset(st);
                        ev.finishedSuccess = true;
                    } else {
                        st.revertStartX = kSlotX;
                        st.revertStartY = kSlotEmergedY;
                        st.revertStartChrome = 0.f;
                        st.revertStartSlotVis = 0.f;
                        st.phase = MountAnimPhase::ErrorRevert;
                        st.phaseTime = 0.f;
                        ev.enteredErrorRevert = true;
                    }
                } else {
                    st.phase = MountAnimPhase::EjectWaitDone;
                    st.phaseTime = 0.f;
                }
            }
            break;

        case MountAnimPhase::EjectWaitDone:
            if (st.opResultReady) {
                if (st.opSucceeded) {
                    reset(st);
                    ev.finishedSuccess = true;
                } else {
                    st.revertStartX = kSlotX;
                    st.revertStartY = kSlotEmergedY;
                    st.revertStartChrome = 0.f;
                    st.revertStartSlotVis = 0.f;
                    st.phase = MountAnimPhase::ErrorRevert;
                    st.phaseTime = 0.f;
                    ev.enteredErrorRevert = true;
                }
            }
            break;

        case MountAnimPhase::OverlayExit:
            if (st.phaseTime >= kOverlayExitDur) {
                st.phase = MountAnimPhase::InsertMoveToSlot;
                st.phaseTime = 0.f;
                ev.enteredInsertMove = true;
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
                        st.revertStartY = kSlotHalfInsertedY;
                        st.revertStartRotZ = -180.f;
                        st.revertStartScale = kSlotCartScale;
                        st.revertStartChrome = 0.f;
                        st.revertStartSlotVis = 1.f;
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
                    st.revertStartY = kSlotHalfInsertedY;
                    st.revertStartRotZ = -180.f;
                    st.revertStartScale = kSlotCartScale;
                    st.revertStartChrome = 0.f;
                    st.revertStartSlotVis = 1.f;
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
