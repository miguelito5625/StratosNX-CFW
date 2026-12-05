#include "VitaBubbleGrid.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace psvita {
namespace {

// Authentic PlayStation Vita 3-4-3 staggered bubble proportions (faithful to reference screenshot, logical 1280x720)
constexpr float kCenterX       = 640.f;
constexpr float kColStepRow02  = 292.f; // 3 bubbles: 348, 640, 932
constexpr float kColStepRow1   = 280.f; // 4 bubbles: 220, 500, 780, 1060
constexpr float kRowBaseY      = 162.f; // Row 0 center Y
constexpr float kRowStepY      = 196.f; // Row 0=162, Row 1=358, Row 2=554
constexpr float kBubbleRadius  = 74.f;  // 148px diameter at rest; ~170px with elastic focus spring
constexpr float kPageStrideY   = 678.f;

// Left edge vertical page dots (matching PS Vita reference screenshot)
constexpr float kLeftDotsX       = 30.f;
constexpr float kLeftDotsCenterY = 360.f;
constexpr float kLeftDotsStepY   = 22.f;

// Right edge glossy directional arrow (matching PS Vita reference screenshot)
constexpr float kRightArrowX     = 1234.f;
constexpr float kRightArrowY     = 374.f;

// Wraps a bubble title cleanly into 1 or 2 crisp centered lines like real PS Vita ("Espace de / bienvenue")
std::pair<std::string, std::string> wrapTwoLines(const std::string& raw, nxui::Font* font,
                                                 float scale, float maxWidth) {
    if (!font || raw.empty()) return {{}, {}};
    if (font->measure(raw).x * scale <= maxWidth) return {raw, {}};

    // Find best word split for line 1
    std::size_t bestSpace = std::string::npos;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == ' ') {
            const std::string candidate = raw.substr(0, i);
            if (font->measure(candidate).x * scale <= maxWidth) {
                bestSpace = i;
            } else {
                break;
            }
        }
    }

    auto truncate = [&](std::string s) {
        if (font->measure(s).x * scale <= maxWidth) return s;
        while (s.size() > 3) {
            s.pop_back();
            while (!s.empty() && (static_cast<unsigned char>(s.back()) & 0xC0) == 0x80) s.pop_back();
            if (font->measure(s + "...").x * scale <= maxWidth) return s + "...";
        }
        return s;
    };

    if (bestSpace != std::string::npos && bestSpace > 0 && bestSpace + 1 < raw.size()) {
        std::string line1 = raw.substr(0, bestSpace);
        std::string line2 = raw.substr(bestSpace + 1);
        while (!line2.empty() && line2.front() == ' ') line2.erase(line2.begin());
        return {line1, truncate(line2)};
    }
    return {truncate(raw), {}};
}

} // namespace

int VitaBubbleGrid::totalPages(int itemCount) {
    if (itemCount <= 0) return 1;
    return (itemCount + kPerPage - 1) / kPerPage;
}

int VitaBubbleGrid::pageOf(int index) {
    return (index <= 0) ? 0 : (index / kPerPage);
}

int VitaBubbleGrid::slotOf(int index) {
    if (index <= 0) return 0;
    return index % kPerPage;
}

int VitaBubbleGrid::rowOfSlot(int slot) {
    if (slot < 3) return 0;
    if (slot < 7) return 1;
    return 2;
}

int VitaBubbleGrid::colOfSlot(int slot) {
    if (slot < 3) return slot;
    if (slot < 7) return slot - 3;
    return slot - 7;
}

nxui::Vec2 VitaBubbleGrid::slotCenter(int slot, bool isTvMode) {
    const int row = rowOfSlot(slot);
    const int col = colOfSlot(slot);
    const float tvScale = isTvMode ? 0.95f : 1.0f;
    const float x = (row == 1)
        ? (kCenterX + (static_cast<float>(col) - 1.5f) * (kColStepRow1 * tvScale))
        : (kCenterX + (static_cast<float>(col) - 1.0f) * (kColStepRow02 * tvScale));
    const float y = kRowBaseY + static_cast<float>(row) * kRowStepY;
    return {x, y};
}

int VitaBubbleGrid::navigate(int currentIndex, int itemCount, int dx, int dy,
                             float& preferredX, bool& outPageChanged) {
    outPageChanged = false;
    if (itemCount <= 0) return 0;
    currentIndex = std::clamp(currentIndex, 0, itemCount - 1);
    const int curPage = pageOf(currentIndex);
    const int curSlot = slotOf(currentIndex);
    const int curRow  = rowOfSlot(curSlot);
    const int curCol  = colOfSlot(curSlot);

    if (preferredX <= 0.f) {
        preferredX = slotCenter(curSlot).x;
    }

    auto pickNearestInRow = [&](int page, int targetRow, float targetX) -> int {
        const int rowStart = (targetRow == 0) ? 0 : (targetRow == 1 ? 3 : 7);
        const int rowCount = (targetRow == 1) ? 4 : 3;
        int bestIdx = -1;
        float bestDist = 1e9f;
        for (int c = 0; c < rowCount; ++c) {
            const int idx = page * kPerPage + rowStart + c;
            if (idx >= itemCount) break;
            const float d = std::abs(slotCenter(rowStart + c).x - targetX);
            if (d < bestDist) {
                bestDist = d;
                bestIdx = idx;
            }
        }
        return bestIdx;
    };

    if (dx != 0) {
        const int rowStart = (curRow == 0) ? 0 : (curRow == 1 ? 3 : 7);
        const int rowCount = (curRow == 1) ? 4 : 3;
        const int nextCol = curCol + dx;
        if (nextCol >= 0 && nextCol < rowCount) {
            const int cand = curPage * kPerPage + rowStart + nextCol;
            if (cand < itemCount) {
                preferredX = slotCenter(rowStart + nextCol).x;
                return cand;
            }
        }
        const int linear = std::clamp(currentIndex + dx, 0, itemCount - 1);
        if (linear != currentIndex) {
            outPageChanged = (pageOf(linear) != curPage);
            preferredX = slotCenter(slotOf(linear)).x;
            return linear;
        }
        return currentIndex;
    }

    if (dy != 0) {
        int nextRow = curRow + dy;
        int nextPage = curPage;
        if (nextRow > 2) {
            if (curPage + 1 < totalPages(itemCount)) {
                nextPage = curPage + 1;
                nextRow = 0;
            } else {
                return currentIndex;
            }
        } else if (nextRow < 0) {
            if (curPage > 0) {
                nextPage = curPage - 1;
                nextRow = 2;
            } else {
                return currentIndex;
            }
        }

        while (nextRow > 0 && pickNearestInRow(nextPage, nextRow, preferredX) < 0) {
            --nextRow;
        }
        const int cand = pickNearestInRow(nextPage, nextRow, preferredX);
        if (cand >= 0 && cand != currentIndex) {
            outPageChanged = (nextPage != curPage);
            return cand;
        }
    }

    return currentIndex;
}

void VitaBubbleGrid::notifySelectionChanged(std::uint64_t newItemId) {
    m_rippleItemId = newItemId;
    m_rippleProgress = 0.f;
    if (newItemId != 0) {
        // Give the newly selected bubble a crisp upward elastic impulse for tactile PS Vita pop!
        auto& sp = m_focusSprings[newItemId];
        sp.vel = std::max(sp.vel, 5.2f);
    }
}

void VitaBubbleGrid::update(float dt, int focusIndex, const std::vector<cards::Game>& items) {
    const std::uint64_t focusedId =
        (!items.empty() && focusIndex >= 0 && focusIndex < static_cast<int>(items.size()))
            ? items[static_cast<std::size_t>(focusIndex)].id
            : 0;

    if (m_rippleProgress < 1.f) {
        m_rippleProgress = std::min(1.f, m_rippleProgress + dt / 0.36f);
    }

    if (focusedId != 0) {
        // Ensure entry exists for focused bubble
        (void)m_focusSprings[focusedId];
    }

    // Underdamped harmonic spring physics (gives authentic elastic PS Vita bubble overshoot & settle!)
    constexpr float kStiffness = 285.f;
    constexpr float kDamping   = 18.5f;

    for (auto it = m_focusSprings.begin(); it != m_focusSprings.end();) {
        const float target = (it->first == focusedId) ? 1.f : 0.f;
        const float force = (target - it->second.value) * kStiffness - it->second.vel * kDamping;
        it->second.vel += force * dt;
        it->second.value += it->second.vel * dt;

        if (target == 0.f && std::abs(it->second.value) < 0.002f && std::abs(it->second.vel) < 0.01f) {
            it = m_focusSprings.erase(it);
        } else {
            ++it;
        }
    }
}

void VitaBubbleGrid::drawPage(nxui::Renderer& r,
                              const std::vector<cards::Game>& items,
                              int pageIdx,
                              float pageOffsetY,
                              float pageAlpha,
                              VitaArtCache& art,
                              nxui::Font* labelFont,
                              nxui::Font* badgeFont,
                              const RenderParams& params) {
    if (pageAlpha <= 0.01f) return;
    const int start = pageIdx * kPerPage;
    const int end = std::min(static_cast<int>(items.size()), start + kPerPage);
    if (start >= end) return;

    const nxui::Texture* domeTex = art.glassDomeTexture();
    const nxui::Texture* shadowTex = art.softShadowTexture();

    // Depth recession when LiveArea film peels down over the Home screen (scales grid inward 1.0 -> 0.89)
    const float depthScale = 1.f - 0.11f * params.liveAreaProgress;
    const float depthDim   = 1.f - 0.45f * params.liveAreaProgress;

    // Focused bubble center on this page (for gentle neighbor repulsion depth effect)
    const bool focusOnThisPage = (params.focusIndex >= start && params.focusIndex < end);
    const nxui::Vec2 focusBase = focusOnThisPage
        ? slotCenter(params.focusIndex - start, params.isTvMode)
        : nxui::Vec2{-9999.f, -9999.f};

    for (int pass = 0; pass < 2; ++pass) {
        for (int idx = start; idx < end; ++idx) {
            const bool isFocused = (idx == params.focusIndex);
            if ((pass == 0 && isFocused) || (pass == 1 && !isFocused)) continue;

            const cards::Game& g = items[static_cast<std::size_t>(idx)];
            const int slot = idx - start;
            const nxui::Vec2 base = slotCenter(slot, params.isTvMode);

            const auto fit = m_focusSprings.find(g.id);
            const float springVal = (fit != m_focusSprings.end()) ? fit->second.value : (isFocused ? 1.f : 0.f);
            const float focusClamped = std::clamp(springVal, 0.f, 1.35f);

            // Subtle neighbor repulsion: nearby bubbles yield slightly (~6px) as the focused bubble expands
            float repelX = 0.f, repelY = 0.f, neighborScale = 1.f;
            if (!isFocused && focusOnThisPage) {
                const float dx = base.x - focusBase.x;
                const float dy = base.y - focusBase.y;
                const float dist = std::sqrt(dx * dx + dy * dy);
                if (dist > 1.f && dist < 340.f) {
                    const float push = (1.f - dist / 340.f) * 7.5f;
                    repelX = (dx / dist) * push;
                    repelY = (dy / dist) * push;
                    neighborScale = 1.f - (1.f - dist / 340.f) * 0.035f;
                }
            }

            // Organic PlayStation Vita buoyant idle float
            const float phase = static_cast<float>(slot) * 0.84f + static_cast<float>(pageIdx) * 1.3f;
            const float bobY = std::sin(params.nowSec * 1.48f + phase) * (2.6f + 1.5f * std::max(0.f, focusClamped));
            const float bobX = std::cos(params.nowSec * 0.92f + phase * 0.7f) * 1.2f;

            // Apply 3D depth recession around screen center (640, 368)
            const float rawX = base.x + repelX + bobX;
            const float rawY = base.y + pageOffsetY + params.edgeBounceY + repelY + bobY - 5.5f * focusClamped;
            const float cx = 640.f + (rawX - 640.f) * depthScale;
            const float cy = 368.f + (rawY - 368.f) * depthScale;

            // Elastic spring scale (1.0 -> ~1.14 with natural overshoot peak ~1.18)
            const float bubbleScale = (neighborScale + 0.135f * springVal) * depthScale;
            const float radius = std::max(10.f, kBubbleRadius * bubbleScale);

            if (cy + radius + 54.f < 36.f || cy - radius > 732.f) continue;

            const float a = pageAlpha * params.alpha * depthDim;
            if (a <= 0.01f) continue;

            // 1. Grounded 3D contact shadow offset slightly down-right (makes spheres float in 3D space!)
            if (shadowTex) {
                const float shR = radius * (1.22f + 0.12f * std::max(0.f, focusClamped));
                const float shX = cx + (5.f + 3.f * std::max(0.f, focusClamped)) * depthScale;
                const float shY = cy + (13.f + 7.f * std::max(0.f, focusClamped)) * depthScale;
                r.drawTexture(shadowTex,
                              {shX - shR, shY - shR * 0.84f, shR * 2.f, shR * 1.68f},
                              nxui::Color(1.f, 1.f, 1.f, (0.72f + 0.20f * std::max(0.f, focusClamped)) * a));
            }

            const bool isMounted = (idx == params.mountedIndex);
            const bool isRunning = (idx == params.runningIndex);

            // 2. Signature PlayStation Vita concentric cyan holographic selection aura (modeled on reference screenshot!)
            if (focusClamped > 0.02f) {
                const float fA = std::clamp(focusClamped, 0.f, 1.f);
                const float breath = 0.85f + 0.15f * std::sin(params.nowSec * 4.0f);

                // Soft glowing cyan ambient outer halo (slightly offset up-left like the screenshot's Messages bubble!)
                const float haloX = cx - 4.f * depthScale;
                const float haloY = cy - 3.f * depthScale;
                r.drawCircle({haloX, haloY}, radius + 18.f * depthScale,
                             nxui::Color(0.18f, 0.78f, 1.f, 0.24f * fA * breath * a), 48);
                r.drawCircle({haloX, haloY}, radius + 11.f * depthScale,
                             nxui::Color(0.32f, 0.88f, 1.f, 0.22f * fA * breath * a), 48);

                // Outer translucent glowing ring
                const float ring1R = radius + (10.5f + 2.5f * breath) * depthScale;
                r.drawRoundedRectOutline(
                    {haloX - ring1R, haloY - ring1R, ring1R * 2.f, ring1R * 2.f},
                    nxui::Color(0.45f, 0.92f, 1.f, 0.62f * fA * breath * a),
                    ring1R, 3.2f * depthScale);

                // Crisp inner cyan highlight ring embracing the sphere
                const float ring2R = radius + 3.0f * depthScale;
                r.drawRoundedRectOutline(
                    {cx - ring2R, cy - ring2R, ring2R * 2.f, ring2R * 2.f},
                    nxui::Color(0.72f, 0.96f, 1.f, (0.76f + 0.20f * breath) * fA * a),
                    ring2R, 2.8f * depthScale);

                // Expanding selection water-ripple wave on fresh focus landing
                if (g.id == m_rippleItemId && m_rippleProgress < 1.f) {
                    const float rp = m_rippleProgress;
                    const float ripR = radius * (1.02f + 0.44f * rp);
                    const float ripA = (1.f - rp) * (1.f - rp) * 0.65f * a;
                    r.drawRoundedRectOutline(
                        {cx - ripR, cy - ripR, ripR * 2.f, ripR * 2.f},
                        nxui::Color(0.62f, 0.95f, 1.f, ripA),
                        ripR, (3.6f - 2.0f * rp) * depthScale);
                }
            } else if (isRunning || isMounted) {
                const float pulse = 0.62f + 0.38f * std::sin(params.nowSec * 3.1f);
                const nxui::Color ringCol = isRunning
                    ? nxui::Color(0.28f, 0.96f, 0.62f, (0.55f + 0.32f * pulse) * a)
                    : nxui::Color(0.28f, 0.86f, 1.f, (0.55f + 0.32f * pulse) * a);
                const float ringR = radius + 3.5f * depthScale;
                r.drawRoundedRectOutline(
                    {cx - ringR, cy - ringR, ringR * 2.f, ringR * 2.f},
                    ringCol, ringR, 2.6f * depthScale);
            }

            // 3. Circular 3D Bubble texture (GPU SDF anti-aliased perfect circle, no harsh flat border)
            const nxui::Rect bubbleRect{cx - radius, cy - radius, radius * 2.f, radius * 2.f};
            float texFade = 0.f;
            const nxui::Texture* iconTex = art.find(g.id, params.nowSec, texFade);

            if (iconTex) {
                if (texFade < 0.99f) {
                    r.drawCircle({cx, cy}, radius, nxui::Color(0.10f, 0.24f, 0.48f, 0.85f * a), 44);
                }
                r.drawTextureRounded(iconTex, bubbleRect, radius,
                                     nxui::Color(1.f, 1.f, 1.f, texFade * a));
            } else {
                r.drawCircle({cx, cy}, radius, nxui::Color(0.12f, 0.30f, 0.56f, 0.80f * a), 44);
            }

            // 4. Authentic PS Vita 3D spherical lighting & glass-dome shading overlay
            if (domeTex) {
                r.drawTexture(domeTex, bubbleRect, nxui::Color(1.f, 1.f, 1.f, 0.96f * a));
            }

            // 5. Tasteful micro-badges for Switch-specific states (Running, Mounted XCI, XCI/USB, NRO, Update)
            if (badgeFont) {
                if (isRunning) {
                    const float bw = 68.f * depthScale, bh = 20.f * depthScale;
                    const nxui::Rect br{cx - bw * 0.5f, cy + radius - bh * 0.72f, bw, bh};
                    r.drawRoundedRect(br, nxui::Color(0.06f, 0.62f, 0.36f, 0.95f * a), bh * 0.5f);
                    r.drawRoundedRectOutline(br, nxui::Color(0.60f, 1.f, 0.80f, 0.90f * a), bh * 0.5f, 1.2f);
                    const char* txt = "ABIERTO";
                    const float sc = 0.58f * depthScale;
                    const nxui::Vec2 tsz = badgeFont->measure(txt);
                    r.drawText(txt, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                     br.y + (br.height - tsz.y * sc) * 0.5f},
                               badgeFont, nxui::Color(1.f, 1.f, 1.f, a), sc);
                } else if (isMounted) {
                    const float bw = 74.f * depthScale, bh = 20.f * depthScale;
                    const nxui::Rect br{cx - bw * 0.5f, cy + radius - bh * 0.72f, bw, bh};
                    r.drawRoundedRect(br, nxui::Color(0.04f, 0.46f, 0.86f, 0.95f * a), bh * 0.5f);
                    r.drawRoundedRectOutline(br, nxui::Color(0.62f, 0.94f, 1.f, 0.95f * a), bh * 0.5f, 1.2f);
                    const char* txt = "MONTADO";
                    const float sc = 0.58f * depthScale;
                    const nxui::Vec2 tsz = badgeFont->measure(txt);
                    r.drawText(txt, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                     br.y + (br.height - tsz.y * sc) * 0.5f},
                               badgeFont, nxui::Color(1.f, 1.f, 1.f, a), sc);
                } else if (g.isXci()) {
                    const char* tag = g.xciIsUsb ? "USB" : "XCI";
                    const float bw = 38.f * depthScale, bh = 18.f * depthScale;
                    const nxui::Rect br{cx + radius * 0.36f, cy + radius * 0.52f, bw, bh};
                    const nxui::Color bg = g.xciIsUsb
                        ? nxui::Color(0.05f, 0.34f, 0.58f, 0.92f * a)
                        : nxui::Color(0.06f, 0.14f, 0.28f, 0.88f * a);
                    r.drawRoundedRect(br, bg, bh * 0.5f);
                    r.drawRoundedRectOutline(br, nxui::Color(0.58f, 0.88f, 1.f, 0.78f * a), bh * 0.5f, 1.1f);
                    const float sc = 0.56f * depthScale;
                    const nxui::Vec2 tsz = badgeFont->measure(tag);
                    r.drawText(tag, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                     br.y + (br.height - tsz.y * sc) * 0.5f},
                               badgeFont, nxui::Color(0.94f, 0.98f, 1.f, a), sc);
                } else if (!g.path.empty()) {
                    const char* tag = "NRO";
                    const float bw = 38.f * depthScale, bh = 18.f * depthScale;
                    const nxui::Rect br{cx + radius * 0.36f, cy + radius * 0.52f, bw, bh};
                    r.drawRoundedRect(br, nxui::Color(0.24f, 0.14f, 0.46f, 0.90f * a), bh * 0.5f);
                    r.drawRoundedRectOutline(br, nxui::Color(0.78f, 0.64f, 1.f, 0.78f * a), bh * 0.5f, 1.1f);
                    const float sc = 0.56f * depthScale;
                    const nxui::Vec2 tsz = badgeFont->measure(tag);
                    r.drawText(tag, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                     br.y + (br.height - tsz.y * sc) * 0.5f},
                               badgeFont, nxui::Color(0.96f, 0.94f, 1.f, a), sc);
                }

                if (g.xciHasAvailableUpdate && !g.xciLatestVersion.empty()) {
                    const nxui::Vec2 uc{cx + radius * 0.72f, cy - radius * 0.70f};
                    const float ur = 9.5f * depthScale;
                    r.drawCircle(uc, ur, nxui::Color(0.96f, 0.64f, 0.12f, 0.96f * a), 18);
                    r.drawRoundedRectOutline({uc.x - ur, uc.y - ur, ur * 2.f, ur * 2.f},
                                             nxui::Color(1.f, 0.95f, 0.82f, 0.92f * a), ur, 1.2f);
                    const char* up = "^";
                    const float sc = 0.62f * depthScale;
                    const nxui::Vec2 usz = badgeFont->measure(up);
                    r.drawText(up, {uc.x - usz.x * sc * 0.5f, uc.y - usz.y * sc * 0.45f},
                               badgeFont, nxui::Color(0.10f, 0.06f, 0.02f, a), sc);
                }
            }

            // 6. Pure PlayStation Vita centered crisp white label (up to 2 lines, soft drop shadow, NO dark pill box!)
            if (labelFont) {
                const float sc = (0.86f + 0.05f * std::max(0.f, focusClamped)) * depthScale;
                const float maxW = 216.f * depthScale;
                const auto [line1, line2] = wrapTwoLines(g.name, labelFont, sc, maxW);
                const float baseLabelY = cy + radius + 5.f * depthScale;

                auto drawShadowed = [&](const std::string& s, float yPos) {
                    if (s.empty()) return;
                    const nxui::Vec2 tsz = labelFont->measure(s);
                    const float tx = cx - tsz.x * sc * 0.5f;
                    // Tight soft dark shadow for crisp contrast against both deep blue and bright white wave crest
                    r.drawText(s, {tx + 1.4f, yPos + 1.8f}, labelFont,
                               nxui::Color(0.01f, 0.04f, 0.10f, 0.82f * a), sc);
                    r.drawText(s, {tx - 0.6f, yPos + 0.8f}, labelFont,
                               nxui::Color(0.01f, 0.04f, 0.10f, 0.42f * a), sc);
                    r.drawText(s, {tx, yPos}, labelFont,
                               nxui::Color(1.f, 1.f, 1.f, (0.94f + 0.06f * std::clamp(focusClamped, 0.f, 1.f)) * a), sc);
                };

                drawShadowed(line1, baseLabelY);
                if (!line2.empty()) {
                    drawShadowed(line2, baseLabelY + 20.f * depthScale);
                }
            }
        }
    }
}

// Authentic PlayStation Vita LEFT-edge glowing white vertical page indicator dots (modeled on reference screenshot!)
void VitaBubbleGrid::drawLeftPageIndicators(nxui::Renderer& r, int pageCount,
                                            float pageScroll, float alpha) const {
    if (pageCount <= 1 || alpha <= 0.01f) return;
    const int visible = std::min(pageCount, 12);
    const float totalH = (visible - 1) * kLeftDotsStepY;
    const float startY = kLeftDotsCenterY - totalH * 0.5f;

    for (int i = 0; i < visible; ++i) {
        const float cy = startY + i * kLeftDotsStepY;
        const float dist = std::abs(pageScroll - static_cast<float>(i));
        const float active = std::clamp(1.f - dist, 0.f, 1.f);
        const float rad = 3.8f + 2.8f * active;

        if (active > 0.04f) {
            // Luminous white/ice-blue soft glow around the active page dot (exact match to screenshot!)
            r.drawCircle({kLeftDotsX, cy}, rad + 10.f,
                         nxui::Color(0.76f, 0.92f, 1.f, 0.22f * active * alpha), 20);
            r.drawCircle({kLeftDotsX, cy}, rad + 5.f,
                         nxui::Color(0.92f, 0.98f, 1.f, 0.42f * active * alpha), 18);
        }
        r.drawCircle({kLeftDotsX, cy}, rad,
                     nxui::Color(1.f, 1.f, 1.f, (0.36f + 0.64f * active) * alpha), 18);
    }
}

// Authentic PlayStation Vita RIGHT-edge glossy silver-white directional triangle arrow (▸)
void VitaBubbleGrid::drawRightNavArrow(nxui::Renderer& r, float nowSec, float alpha) const {
    if (alpha <= 0.01f) return;
    const float pulse = std::sin(nowSec * 2.2f) * 2.2f;
    const float x = kRightArrowX + pulse;
    const float y = kRightArrowY;

    // Soft cast shadow behind arrow
    r.drawTriangle({x - 10.f, y - 20.f + 3.f}, {x + 17.f, y + 3.f}, {x - 10.f, y + 20.f + 3.f},
                   nxui::Color(0.01f, 0.04f, 0.12f, 0.45f * alpha));
    // Lower shaded half
    r.drawTriangle({x - 11.f, y}, {x + 16.f, y}, {x - 11.f, y + 19.f},
                   nxui::Color(0.72f, 0.80f, 0.90f, 0.86f * alpha));
    // Upper bright metallic specular half
    r.drawTriangle({x - 11.f, y - 19.f}, {x + 16.f, y}, {x - 11.f, y},
                   nxui::Color(0.97f, 0.99f, 1.f, 0.94f * alpha));
}

void VitaBubbleGrid::draw(nxui::Renderer& r,
                          const std::vector<cards::Game>& items,
                          VitaArtCache& art,
                          nxui::Font* labelFont,
                          nxui::Font* badgeFont,
                          const RenderParams& params) {
    if (items.empty()) return;

    const int pages = totalPages(static_cast<int>(items.size()));
    const int basePage = std::clamp(static_cast<int>(std::floor(params.pageScroll)), 0, pages - 1);

    r.pushClipRect({0.f, 42.f, 1280.f, 678.f});
    for (int p = std::max(0, basePage - 1); p <= std::min(pages - 1, basePage + 1); ++p) {
        const float rel = static_cast<float>(p) - params.pageScroll;
        if (std::abs(rel) > 1.05f) continue;
        const float offsetY = rel * kPageStrideY;
        const float fade = std::clamp(1.f - std::abs(rel) * 0.72f, 0.f, 1.f);
        drawPage(r, items, p, offsetY, fade, art, labelFont, badgeFont, params);
    }
    r.popClipRect();

    const float sideAlpha = params.alpha * (1.f - params.liveAreaProgress);
    drawLeftPageIndicators(r, pages, params.pageScroll, sideAlpha);
    drawRightNavArrow(r, params.nowSec, sideAlpha);
}

int VitaBubbleGrid::hitTestBubble(float x, float y, int itemCount, float pageScroll, bool isTvMode) {
    if (itemCount <= 0 || y < 44.f || y > 690.f) return -1;
    const int page = std::clamp(static_cast<int>(std::lround(pageScroll)), 0, totalPages(itemCount) - 1);
    const int start = page * kPerPage;
    const int end = std::min(itemCount, start + kPerPage);
    const float pageOffY = (static_cast<float>(page) - pageScroll) * kPageStrideY;

    constexpr float kHitRadius = kBubbleRadius * 1.15f;
    for (int idx = start; idx < end; ++idx) {
        const nxui::Vec2 c = slotCenter(idx - start, isTvMode);
        const float dx = x - c.x;
        const float dy = y - (c.y + pageOffY);
        if (dx * dx + dy * dy <= kHitRadius * kHitRadius) {
            return idx;
        }
    }
    return -1;
}

int VitaBubbleGrid::hitTestPageDot(float x, float y, int pageCount) {
    if (pageCount <= 1) return -1;
    if (std::abs(x - kLeftDotsX) > 28.f) return -1;
    const int visible = std::min(pageCount, 12);
    const float totalH = (visible - 1) * kLeftDotsStepY;
    const float startY = kLeftDotsCenterY - totalH * 0.5f;
    for (int i = 0; i < visible; ++i) {
        const float cy = startY + i * kLeftDotsStepY;
        if (std::abs(y - cy) <= kLeftDotsStepY * 0.55f) return i;
    }
    return -1;
}

bool VitaBubbleGrid::hitTestRightArrow(float x, float y) {
    return std::abs(x - kRightArrowX) <= 32.f && std::abs(y - kRightArrowY) <= 38.f;
}

} // namespace psvita
