#pragma once

#include "ArtStyle.hpp"

#include <memory>
#include <string>

namespace xciflow {

// Shared 3D camera & quad geometry constants used consistently across all cartridge layouts
// so any two layouts can smoothly interpolate in the exact same 3D coordinate space.
namespace layout_metrics {
inline constexpr float kPi             = 3.14159265358979323846f;
inline constexpr float kCamZ           = 1040.f;
inline constexpr float kFovYDeg        = 40.f;
inline constexpr float kBaseY          = -48.f;
inline constexpr float kCartHalfW      = 142.f;
inline constexpr float kCartHalfH      = 198.f;
inline constexpr float kBoxHalfW       = 122.f;
inline constexpr float kBoxHalfH       = 200.f;
inline constexpr float kBoxDepth       = 26.f;
inline constexpr float kIconHalf       = 142.f;
inline constexpr float kInsertScale    = 0.97f;
inline constexpr float kSubmergedRatio = 0.47f;
} // namespace layout_metrics

// Full 3D transform and visual styling for a single cartridge/icon in a layout.
struct LayoutPose {
    float x = 0.f;
    float y = 0.f;
    float z = 0.f;
    float rotXDeg = 0.f;
    float rotYDeg = 0.f;
    float rotZDeg = 0.f;
    float scale = 1.f;
    float shadeL = 1.f;
    float shadeR = 1.f;
    float alpha = 1.f;

    // Layout-driven visual accents (all continuous 0..1 so layout transitions never pop)
    float focusHighlight = 0.f;   // Glowing cyan selection frame around focused card
    float pointerStrength = 0.f;  // Downward selection pointer chevron beneath focused card
    float reflectionAlpha = 0.f;  // Floor reflection opacity beneath card
    float thicknessEdge = 1.f;    // 3D side backplate thickness when rotated in Y

    static LayoutPose lerp(const LayoutPose& a, const LayoutPose& b, float t);
};

// Layout-specific surrounding UI & environment presentation parameters.
// All fields are continuous scalars so transitioning between any two layouts
// smoothly morphs the backdrop, header alignment, slot, arrows, and touch gestures.
struct LayoutVisualStyle {
    float bannerOpacity = 0.f;        // 0 = pure black + ambient glow, 1 = full-screen game banner
    float ambientGlowOpacity = 1.f;   // 0..1 intensity of CoverFlow radial ambient glow
    float heroAlignT = 0.f;           // 0 = centered top metadata, 1 = left-aligned hero block + action pill
    float slotStrength = 1.f;         // 0..1 presence of recessed 3D virtual cartridge slot & scissor clip
    float slotCutY = 600.f;           // 720p logical Y of inner slot mouth clipping line
    float slotCartWidth = 262.f;      // 720p logical screen width of inserted cartridge for slot sizing
    float slotScale = 1.f;            // Proportional visual scale of slot depth, bevels & rim
    float arrowY = 405.f;             // Vertical center of left/right navigation arrows (720p logical space)
    float arrowMarginX = 32.f;        // Horizontal edge margin of navigation arrows (720p logical space)
    float chevronArrowMix = 0.f;      // 0 = CoverFlow hollow triangle, 1 = clean modern "<" / ">" chevron
    float dragPixelsPerItem = 220.f;  // Horizontal touch-drag pixels per carousel step
    float visibleHalfSpan = 4.6f;     // Max |index - scroll| drawn
    int   visibleRadius = 5;          // Index radius scanned around rounded scroll
    float impactOriginY = 600.f;      // Logical Y (720p) where cartridge seating particles originate
    float impactCartWidth = 264.f;    // Logical width (720p) across which particles burst
    float wiiChannelMix = 0.f;        // 0 = dark carousel layouts, 1 = light Wii Channels 4x3 grid mode

    static LayoutVisualStyle lerp(const LayoutVisualStyle& a, const LayoutVisualStyle& b, float t);
};

// Runtime context passed to layout evaluators (pure data, zero GPU dependencies).
struct LayoutContext {
    ArtStyle style = ArtStyle::Cartridge;
    float scroll = 0.f;
    int itemCount = 0;
    int focusIndex = 0;
    float insertDepth = 0.f;
    bool boxOpenActive = false;
    float openBoxRelD = 0.f;      // Signed carousel offset (mountedIdx - scroll) of opened box
    float descentDeltaY = 0.f;
    float nowSec = 0.f;
    float screenW = 1280.f;
    float screenH = 720.f;
};

// Modular strategy interface for cartridge/item layouts.
// To add a new layout in the future (e.g., Grid, Fan, Wheel, Vertical Shelf):
//   1. Subclass ICartridgeLayout and define its geometry, animations, visual style, and hit-testing.
//   2. Register it in LayoutManager::registerLayout(...).
// No rendering, navigation, mounting, or audio code needs to be duplicated or rewritten.
class ICartridgeLayout {
public:
    virtual ~ICartridgeLayout() = default;

    // Stable unique identifier persisted in xciflow_state.json (e.g. "coverflow", "bottom_row").
    virtual const char* id() const = 0;

    // Localized display name shown in brief UI feedback when cycling layouts.
    virtual const char* displayName() const = 0;

    // Preferred visual art style when displaying the Cartridges category.
    virtual ArtStyle cartridgeArtStyle() const { return ArtStyle::Cartridge; }

    // Computes item 3D pose & visual parameters at continuous relative offset d = (index - scroll).
    virtual LayoutPose computePose(float d, const LayoutContext& ctx, bool isSlotItem) const = 0;

    // Layout-specific USB connect/disconnect animations applied onto a computed pose.
    virtual void applyEnterAnimation(LayoutPose& pose, float enterProgress01) const = 0;
    virtual void applyExitAnimation(LayoutPose& pose, float exitProgress01) const = 0;

    // Visual environment parameters for this layout (banner, hero alignment, slot, arrows).
    virtual LayoutVisualStyle visualStyle(ArtStyle style) const = 0;

    // Touch hit-testing for items and navigation arrows in 1280x720 logical coordinates.
    virtual int hitTest(float x, float y, const LayoutContext& ctx) const = 0;
    virtual int hitTestArrow(float x, float y, ArtStyle style) const = 0;

    // Preferred transition duration (seconds) when transitioning into this layout.
    virtual float transitionDurationSec() const { return 0.42f; }
};

// Default layout: classic 3D CoverFlow / WiiFlow perspective fan with virtual recessed slot.
class CoverFlowLayout final : public ICartridgeLayout {
public:
    static constexpr const char* kId = "coverflow";

    const char* id() const override { return kId; }
    const char* displayName() const override { return "Cartuchos"; }
    ArtStyle cartridgeArtStyle() const override { return ArtStyle::Cartridge; }

    LayoutPose computePose(float d, const LayoutContext& ctx, bool isSlotItem) const override;
    void applyEnterAnimation(LayoutPose& pose, float enterProgress01) const override;
    void applyExitAnimation(LayoutPose& pose, float exitProgress01) const override;
    LayoutVisualStyle visualStyle(ArtStyle style) const override;
    int hitTest(float x, float y, const LayoutContext& ctx) const override;
    int hitTestArrow(float x, float y, ArtStyle style) const override;
};

// Box Flow layout: 3D CoverFlow carousel of official Nintendo Switch retail game cases.
// When a game is mounted/inserted, the center case opens smoothly to the sides while its
// cartridge exits the interior tray and seats into the luminous virtual slot below.
class BoxFlowLayout final : public ICartridgeLayout {
public:
    static constexpr const char* kId = "boxflow";

    const char* id() const override { return kId; }
    const char* displayName() const override { return "Cajas"; }
    ArtStyle cartridgeArtStyle() const override { return ArtStyle::BoxCase; }
    float transitionDurationSec() const override { return 0.36f; }

    LayoutPose computePose(float d, const LayoutContext& ctx, bool isSlotItem) const override;
    void applyEnterAnimation(LayoutPose& pose, float enterProgress01) const override;
    void applyExitAnimation(LayoutPose& pose, float exitProgress01) const override;
    LayoutVisualStyle visualStyle(ArtStyle style) const override;
    int hitTest(float x, float y, const LayoutContext& ctx) const override;
    int hitTestArrow(float x, float y, ArtStyle style) const override;
};

// Alternative layout: single horizontal row along the bottom with full-screen game banner backdrop.
class BottomRowLayout final : public ICartridgeLayout {
public:
    static constexpr const char* kId = "bottom_row";

    const char* id() const override { return kId; }
    const char* displayName() const override { return "Fila inferior"; }

    LayoutPose computePose(float d, const LayoutContext& ctx, bool isSlotItem) const override;
    void applyEnterAnimation(LayoutPose& pose, float enterProgress01) const override;
    void applyExitAnimation(LayoutPose& pose, float exitProgress01) const override;
    LayoutVisualStyle visualStyle(ArtStyle style) const override;
    int hitTest(float x, float y, const LayoutContext& ctx) const override;
    int hitTestArrow(float x, float y, ArtStyle style) const override;
};

// Wii Channels layout: light minimalist Wii Menu 4x3 channel grid + full-screen channel preview.
// During transitions between any dark carousel layout and Wii Channels, folds carousel items
// smoothly inward while wiiChannelMix cross-blends into WiiChannelView.
class WiiChannelsLayout final : public ICartridgeLayout {
public:
    static constexpr const char* kId = "wii_channels";

    const char* id() const override { return kId; }
    const char* displayName() const override { return "Canales Wii"; }
    ArtStyle cartridgeArtStyle() const override { return ArtStyle::WiiChannel; }
    float transitionDurationSec() const override { return 0.40f; }

    LayoutPose computePose(float d, const LayoutContext& ctx, bool isSlotItem) const override;
    void applyEnterAnimation(LayoutPose& pose, float enterProgress01) const override;
    void applyExitAnimation(LayoutPose& pose, float exitProgress01) const override;
    LayoutVisualStyle visualStyle(ArtStyle style) const override;
    int hitTest(float x, float y, const LayoutContext& ctx) const override;
    int hitTestArrow(float x, float y, ArtStyle style) const override;
};

} // namespace xciflow
