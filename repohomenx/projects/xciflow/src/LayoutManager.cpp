#include "LayoutManager.hpp"

#include <algorithm>
#include <cmath>

namespace xciflow {

LayoutManager::LayoutManager() {
    // Register default layout first (index 0 = classic 3D CoverFlow), followed by Bottom Row.
    registerLayout(std::make_unique<CoverFlowLayout>());
    registerLayout(std::make_unique<BottomRowLayout>());
    m_activeIndex = 0;
}

bool LayoutManager::registerLayout(std::unique_ptr<ICartridgeLayout> layout) {
    if (!layout || !layout->id() || layout->id()[0] == '\0') return false;
    const std::string newId = layout->id();
    for (const auto& existing : m_layouts) {
        if (existing && newId == existing->id()) return false;
    }
    m_layouts.push_back(std::move(layout));
    return true;
}

const ICartridgeLayout& LayoutManager::activeLayout() const {
    return *m_layouts[m_activeIndex];
}

const ICartridgeLayout* LayoutManager::layoutAt(std::size_t idx) const {
    if (idx >= m_layouts.size()) return nullptr;
    return m_layouts[idx].get();
}

const char* LayoutManager::activeId() const {
    if (m_layouts.empty()) return "";
    return m_layouts[m_activeIndex]->id();
}

const char* LayoutManager::activeDisplayName() const {
    if (m_layouts.empty()) return "";
    return m_layouts[m_activeIndex]->displayName();
}

float LayoutManager::easeInOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    return (t < 0.5f)
        ? (4.f * t * t * t)
        : (1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f);
}

void LayoutManager::computeCurrentWeights(std::vector<EffectiveWeight>& out) const {
    out.clear();
    if (m_layouts.empty()) return;

    if (!m_transitioning || m_layers.empty()) {
        out.push_back({m_activeIndex, 1.f});
        return;
    }

    const float e = easeInOutCubic(m_transitionT);
    const float invE = 1.f - e;
    float targetStart = 0.f;

    out.reserve(m_layers.size() + 1);
    for (const auto& layer : m_layers) {
        if (layer.index == m_activeIndex) {
            targetStart += layer.startWeight;
        } else {
            const float w = layer.startWeight * invE;
            if (w > 1e-5f) out.push_back({layer.index, w});
        }
    }

    const float activeW = targetStart + (1.f - targetStart) * e;
    if (activeW > 1e-5f) {
        out.push_back({m_activeIndex, activeW});
    }

    // Normalize to guarantee exact partition of unity against floating-point drift
    float sum = 0.f;
    for (const auto& ew : out) sum += ew.weight;
    if (sum > 1e-6f) {
        const float invSum = 1.f / sum;
        for (auto& ew : out) ew.weight *= invSum;
    } else {
        out.clear();
        out.push_back({m_activeIndex, 1.f});
    }
}

bool LayoutManager::setActiveByIndex(std::size_t idx, bool animate) {
    if (idx >= m_layouts.size()) return false;
    if (idx == m_activeIndex && !m_transitioning) return false;

    if (!animate) {
        m_activeIndex = idx;
        m_layers.clear();
        m_transitioning = false;
        m_transitionT = 1.f;
        return true;
    }

    // Snapshot current effective layer weights so interrupting any transition mid-flight
    // produces 100% C0-continuous motion with zero snap or jump.
    std::vector<EffectiveWeight> curWeights;
    computeCurrentWeights(curWeights);

    m_layers.clear();
    m_layers.reserve(curWeights.size());
    float alreadyAtTarget = 0.f;
    for (const auto& ew : curWeights) {
        if (ew.weight <= 1e-4f) continue;
        m_layers.push_back(BlendLayer{ew.index, ew.weight});
        if (ew.index == idx) alreadyAtTarget += ew.weight;
    }

    m_activeIndex = idx;
    if (alreadyAtTarget >= 0.999f) {
        m_layers.clear();
        m_transitioning = false;
        m_transitionT = 1.f;
        return true;
    }

    const float baseDur = std::max(0.12f, m_layouts[m_activeIndex]->transitionDurationSec());
    // Scale remaining duration proportionally when reversing mid-transition so speed feels natural
    const float remainingFrac = std::clamp(1.f - alreadyAtTarget, 0.25f, 1.f);
    m_transitionDur = std::max(0.14f, baseDur * remainingFrac);
    m_transitionT = 0.f;
    m_transitioning = true;
    return true;
}

bool LayoutManager::setActiveById(const std::string& id, bool animate) {
    for (std::size_t i = 0; i < m_layouts.size(); ++i) {
        if (m_layouts[i] && id == m_layouts[i]->id()) {
            return setActiveByIndex(i, animate);
        }
    }
    return false;
}

bool LayoutManager::cycleNext(bool animate) {
    if (m_layouts.size() <= 1) return false;
    const std::size_t next = (m_activeIndex + 1) % m_layouts.size();
    return setActiveByIndex(next, animate);
}

bool LayoutManager::update(float dt) {
    if (!m_transitioning) return false;
    if (dt <= 0.f) return true;

    const float clampedDt = std::min(dt, 0.05f);
    m_transitionT = std::min(1.f, m_transitionT + clampedDt / std::max(0.05f, m_transitionDur));
    if (m_transitionT >= 1.f) {
        m_transitionT = 1.f;
        m_transitioning = false;
        m_layers.clear();
        return false;
    }
    return true;
}

LayoutPose LayoutManager::evaluatePose(float d, const LayoutContext& ctx, bool isSlotItem) const {
    if (m_layouts.empty()) return LayoutPose{};
    if (!m_transitioning || m_layers.empty()) {
        return m_layouts[m_activeIndex]->computePose(d, ctx, isSlotItem);
    }

    std::vector<EffectiveWeight> weights;
    computeCurrentWeights(weights);

    LayoutPose acc{};
    acc.scale = 0.f;
    acc.shadeL = 0.f;
    acc.shadeR = 0.f;
    acc.alpha = 0.f;
    acc.thicknessEdge = 0.f;

    for (const auto& ew : weights) {
        const LayoutPose p = m_layouts[ew.index]->computePose(d, ctx, isSlotItem);
        const float w = ew.weight;
        acc.x               += p.x * w;
        acc.y               += p.y * w;
        acc.z               += p.z * w;
        acc.rotXDeg         += p.rotXDeg * w;
        acc.rotYDeg         += p.rotYDeg * w;
        acc.rotZDeg         += p.rotZDeg * w;
        acc.scale           += p.scale * w;
        acc.shadeL          += p.shadeL * w;
        acc.shadeR          += p.shadeR * w;
        acc.alpha           += p.alpha * w;
        acc.focusHighlight  += p.focusHighlight * w;
        acc.pointerStrength += p.pointerStrength * w;
        acc.reflectionAlpha += p.reflectionAlpha * w;
        acc.thicknessEdge   += p.thicknessEdge * w;
    }
    return acc;
}

void LayoutManager::applyEnterAnimation(LayoutPose& pose, float enterProgress01) const {
    if (m_layouts.empty()) return;
    m_layouts[m_activeIndex]->applyEnterAnimation(pose, enterProgress01);
}

void LayoutManager::applyExitAnimation(LayoutPose& pose, float exitProgress01) const {
    if (m_layouts.empty()) return;
    m_layouts[m_activeIndex]->applyExitAnimation(pose, exitProgress01);
}

LayoutVisualStyle LayoutManager::evaluateVisualStyle(ArtStyle style) const {
    if (m_layouts.empty()) return LayoutVisualStyle{};
    if (!m_transitioning || m_layers.empty()) {
        return m_layouts[m_activeIndex]->visualStyle(style);
    }

    std::vector<EffectiveWeight> weights;
    computeCurrentWeights(weights);

    LayoutVisualStyle acc{};
    acc.bannerOpacity = 0.f;
    acc.ambientGlowOpacity = 0.f;
    acc.heroAlignT = 0.f;
    acc.slotStrength = 0.f;
    acc.arrowY = 0.f;
    acc.arrowMarginX = 0.f;
    acc.chevronArrowMix = 0.f;
    acc.dragPixelsPerItem = 0.f;
    acc.visibleHalfSpan = 0.f;
    acc.visibleRadius = 0;
    acc.impactOriginY = 0.f;
    acc.impactCartWidth = 0.f;

    for (const auto& ew : weights) {
        const LayoutVisualStyle s = m_layouts[ew.index]->visualStyle(style);
        const float w = ew.weight;
        acc.bannerOpacity      += s.bannerOpacity * w;
        acc.ambientGlowOpacity += s.ambientGlowOpacity * w;
        acc.heroAlignT         += s.heroAlignT * w;
        acc.slotStrength       += s.slotStrength * w;
        acc.arrowY             += s.arrowY * w;
        acc.arrowMarginX       += s.arrowMarginX * w;
        acc.chevronArrowMix    += s.chevronArrowMix * w;
        acc.dragPixelsPerItem  += s.dragPixelsPerItem * w;
        acc.visibleHalfSpan     = std::max(acc.visibleHalfSpan, s.visibleHalfSpan);
        acc.visibleRadius       = std::max(acc.visibleRadius, s.visibleRadius);
        acc.impactOriginY      += s.impactOriginY * w;
        acc.impactCartWidth    += s.impactCartWidth * w;
    }
    return acc;
}

int LayoutManager::hitTest(float x, float y, const LayoutContext& ctx) const {
    if (m_layouts.empty()) return -1;
    return m_layouts[m_activeIndex]->hitTest(x, y, ctx);
}

int LayoutManager::hitTestArrow(float x, float y, ArtStyle style) const {
    if (m_layouts.empty()) return 0;
    return m_layouts[m_activeIndex]->hitTestArrow(x, y, style);
}

} // namespace xciflow
