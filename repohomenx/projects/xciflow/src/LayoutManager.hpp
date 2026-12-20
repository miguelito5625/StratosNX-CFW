#pragma once

#include "CartridgeLayout.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

namespace xciflow {

// Central coordinator for registered cartridge layouts and animated transitions.
// Uses mathematically continuous multi-layer weight blending so switching layouts
// (even rapidly mid-transition across 2, 3, or N layouts) never jumps, snaps, or flickers.
class LayoutManager {
public:
    LayoutManager();
    ~LayoutManager() = default;

    // Registers a new modular layout without modifying any existing layout.
    // Ignores null pointers or duplicate IDs.
    bool registerLayout(std::unique_ptr<ICartridgeLayout> layout);

    std::size_t count() const { return m_layouts.size(); }
    std::size_t activeIndex() const { return m_activeIndex; }
    const ICartridgeLayout& activeLayout() const;
    const ICartridgeLayout* layoutAt(std::size_t idx) const;
    // Smooth visual morph applied during transitions that swap cartridge art (e.g. Cartridge <-> BoxCase):
    // outgoing art scales back (1.0 -> 0.90), fades out, and flips horizontally; incoming art flips in.
    struct ArtSwapEffect {
        float flipRotYDeg = 0.f;
        float scaleMul = 1.f;
        float alphaMul = 1.f;
        bool active = false;
    };

    const char* activeId() const;
    const char* activeDisplayName() const;
    ArtStyle activeCartridgeArtStyle() const;
    ArtStyle renderCartridgeArtStyle() const;
    ArtSwapEffect evaluateArtSwapEffect(bool isCartridgeCategory) const;

    // Switches to a target layout by index or stable ID.
    // Preserves external selection/scroll state (LayoutManager owns only layout geometry).
    bool setActiveByIndex(std::size_t idx, bool animate = true);
    bool setActiveById(const std::string& id, bool animate = true);

    // Cycles cleanly to the next registered layout (bound to button X).
    bool cycleNext(bool animate = true);

    // Advances layout transition animation. Returns true while still animating.
    bool update(float dt);
    bool isTransitioning() const { return m_transitioning; }
    float transitionProgress() const { return m_transitionT; }

    // Evaluates smoothly blended pose, enter/exit animations, visual style, and hit-testing.
    LayoutPose evaluatePose(float d, const LayoutContext& ctx, bool isSlotItem) const;
    void applyEnterAnimation(LayoutPose& pose, float enterProgress01) const;
    void applyExitAnimation(LayoutPose& pose, float exitProgress01) const;
    LayoutVisualStyle evaluateVisualStyle(ArtStyle style) const;
    int hitTest(float x, float y, const LayoutContext& ctx) const;
    int hitTestArrow(float x, float y, ArtStyle style) const;

private:
    struct BlendLayer {
        std::size_t index = 0;
        float startWeight = 0.f;
    };

    struct EffectiveWeight {
        std::size_t index = 0;
        float weight = 0.f;
    };

    static float easeInOutCubic(float t);
    void computeCurrentWeights(std::vector<EffectiveWeight>& out) const;

    std::vector<std::unique_ptr<ICartridgeLayout>> m_layouts;
    std::size_t m_activeIndex = 0;

    // Multi-layer transition state: at rest, m_layers is empty and active layout has weight 1.0.
    // During transition, effective weight of active target ramps smoothly from its start weight to 1.0,
    // while every prior layer scales smoothly down to 0.0 (sum of all weights is always exactly 1.0).
    std::vector<BlendLayer> m_layers;
    bool m_transitioning = false;
    float m_transitionT = 1.f;
    float m_transitionDur = 0.42f;
    ArtStyle m_fromArtStyle = ArtStyle::Cartridge;
    bool m_artSwitching = false;
};

} // namespace xciflow
