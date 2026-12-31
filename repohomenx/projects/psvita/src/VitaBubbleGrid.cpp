#include "VitaBubbleGrid.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <string>

namespace psvita {
namespace {

// Balanced PlayStation Vita 3-4-3 honeycomb proportions centered precisely in logical 1280x720
// (navigable area y=42..684 -> vertical center y=363, horizontal center x=640)
constexpr float kCenterX       = 640.f;
constexpr float kCenterY       = 363.f;
constexpr float kColStepRow02  = 292.f; // 3 bubbles: 348, 640, 932
constexpr float kColStepRow1   = 280.f; // 4 bubbles: 220, 500, 780, 1060
constexpr float kRowBaseY      = 166.f; // Row 0=166, Row 1=362, Row 2=558
constexpr float kRowStepY      = 196.f;
constexpr float kPageStrideY   = 678.f;

// Left edge vertical page dots
constexpr float kLeftDotsX       = 30.f;
constexpr float kLeftDotsCenterY = 363.f;
constexpr float kLeftDotsStepY   = 22.f;

// Right edge glossy directional arrow
constexpr float kRightArrowX     = 1236.f;
constexpr float kRightArrowY     = 363.f;

// Crisp elastic ease-out for sequential USB Zoom-In bubbles (0 -> 1.10 -> 1.0)
inline float easeOutBack(float t) {
    t = std::clamp(t, 0.f, 1.f);
    constexpr float c1 = 1.55f;
    constexpr float c3 = c1 + 1.f;
    const float u = t - 1.f;
    return 1.f + c3 * u * u * u + c1 * u * u;
}

std::string toLowerKey(const std::string& s) {
    std::string out = s;
    for (char& ch : out) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return out;
}

std::pair<std::string, std::string> wrapTwoLines(const std::string& raw, nxui::Font* font,
                                                 float scale, float maxWidth) {
    if (!font || raw.empty()) return {{}, {}};
    if (font->measure(raw).x * scale <= maxWidth) return {raw, {}};

    std::size_t bestSpace = std::string::npos;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == ' ') {
            const std::string candidate = raw.substr(0, i);
            if (font->measure(candidate).x * scale <= maxWidth) bestSpace = i;
            else break;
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

void VitaBubbleGrid::queryBubblePose(int itemIndex, std::uint64_t itemId, float pageScroll,
                                     float edgeBounceY, float nowSec, bool isTvMode,
                                     nxui::Vec2& outCenter, float& outRadius) const {
    const int page = pageOf(itemIndex);
    const int slot = slotOf(itemIndex);
    const nxui::Vec2 base = slotCenter(slot, isTvMode);
    const auto it = m_focusSprings.find(itemId);
    const float springVal = (it != m_focusSprings.end()) ? it->second.value : 1.f;
    const float focusClamped = std::clamp(springVal, 0.f, 1.35f);
    const float phase = static_cast<float>(slot) * 0.84f + static_cast<float>(page) * 1.3f;
    const float bobY = std::sin(nowSec * 1.48f + phase) * (2.6f + 1.4f * std::max(0.f, focusClamped));
    const float pageOffY = (static_cast<float>(page) - pageScroll) * kPageStrideY;

    outCenter = {base.x, base.y + pageOffY + edgeBounceY + bobY - 4.5f * focusClamped};
    outRadius = std::max(10.f, kRestRadius * (1.f + 0.135f * springVal));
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
        (void)m_focusSprings[focusedId];
    }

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

    // Radial dispersion matching HTML disperseOtherBubbles() & restoreOtherBubbles()
    const float scatter = params.scatterProgress;
    const float scatterAbs = std::abs(scatter);
    if (params.scatterAlpha <= 0.005f) return;

    const bool focusOnThisPage = (params.focusIndex >= start && params.focusIndex < end);
    const nxui::Vec2 focusBase = focusOnThisPage
        ? slotCenter(params.focusIndex - start, params.isTvMode)
        : nxui::Vec2{-9999.f, -9999.f};

    for (int pass = 0; pass < 2; ++pass) {
        for (int idx = start; idx < end; ++idx) {
            const bool isFocused = (idx == params.focusIndex);
            if ((pass == 0 && isFocused) || (pass == 1 && !isFocused)) continue;

            const cards::Game& g = items[static_cast<std::size_t>(idx)];

            // Selected bubble hands off seamlessly to VitaLiveAreaCard::drawTransitionSphere3D (HTML .launching-hidden)
            if (params.hideSelectedBubble && g.id == params.transitionItemId) {
                continue;
            }

            // USB sequential randomized Zoom-In progress (1.0 for microSD & already-present items)
            float usbScaleMul = 1.f;
            float usbAlphaMul = 1.f;
            if (params.usbEnterProgress && g.xciIsUsb && !g.xciPath.empty()) {
                const auto uit = params.usbEnterProgress->find(toLowerKey(g.xciPath));
                if (uit != params.usbEnterProgress->end()) {
                    const float p = std::clamp(uit->second, 0.f, 1.f);
                    if (p <= 0.001f) continue; // waiting for its sequential staggered slot
                    usbScaleMul = std::max(0.01f, easeOutBack(p));
                    usbAlphaMul = std::clamp(p * 1.45f, 0.f, 1.f);
                }
            }

            const int slot = idx - start;
            const nxui::Vec2 base = slotCenter(slot, params.isTvMode);

            const auto fit = m_focusSprings.find(g.id);
            const float springVal = (fit != m_focusSprings.end()) ? fit->second.value : (isFocused ? 1.f : 0.f);
            const float focusClamped = std::clamp(springVal, 0.f, 1.35f);

            // Subtle neighbor repulsion away from focused bubble
            float repelX = 0.f, repelY = 0.f, neighborScale = 1.f;
            if (!isFocused && focusOnThisPage && scatterAbs < 0.05f) {
                const float dx = base.x - focusBase.x;
                const float dy = base.y - focusBase.y;
                const float dist = std::sqrt(dx * dx + dy * dy);
                if (dist > 1.f && dist < 340.f) {
                    const float push = (1.f - dist / 340.f) * 7.0f * (1.f - scatterAbs * 20.f);
                    repelX = (dx / dist) * push;
                    repelY = (dy / dist) * push;
                    neighborScale = 1.f - (1.f - dist / 340.f) * 0.032f;
                }
            }

            // Radial dispersion matching HTML disperseOtherBubbles():
            // Combines direction from tapped bubble (65%) and screen center (35%), dist = 210..320px, ty*0.85, scale 1->0.72
            float scatterX = 0.f, scatterY = 0.f, dirX = 0.f, dirY = 1.f;
            if (scatterAbs > 0.001f) {
                const float ox = params.scatterOrigin.x * 0.65f + kCenterX * 0.35f;
                const float oy = params.scatterOrigin.y * 0.65f + kCenterY * 0.35f;
                const float dx = base.x - ox;
                const float dy = (base.y + pageOffsetY) - oy;
                const float len = std::sqrt(dx * dx + dy * dy);
                if (len > 4.f) {
                    dirX = dx / len;
                    dirY = dy / len;
                } else {
                    dirX = (slot % 2 == 0) ? -1.f : 1.f;
                    dirY = (slot < 5) ? -0.6f : 0.6f;
                }
                const float dist = 235.f + std::min(120.f, len * 0.25f);
                scatterX = dirX * dist * scatter;
                scatterY = dirY * dist * 0.85f * scatter;
            }

            // Organic buoyant float (pure vertical while focused so selector stays 100% horizontally centered!)
            const float phase = static_cast<float>(slot) * 0.84f + static_cast<float>(pageIdx) * 1.3f;
            const float bobY = std::sin(params.nowSec * 1.48f + phase) * (2.6f + 1.4f * std::max(0.f, focusClamped));
            const float bobX = isFocused ? 0.f : (std::cos(params.nowSec * 0.92f + phase * 0.7f) * 1.0f);

            const float cx = base.x + repelX + bobX + scatterX;
            const float cy = base.y + pageOffsetY + params.edgeBounceY + repelY + bobY + scatterY - 4.5f * focusClamped;

            const float scatterScale = std::clamp(1.f - 0.28f * scatter, 0.55f, 1.12f); // HTML scale(0.72) when dispersed
            const float bubbleScale = (neighborScale + 0.135f * springVal) * scatterScale * usbScaleMul;
            const float radius = std::max(8.f, kRestRadius * bubbleScale);

            if (cy + radius + 56.f < 28.f || cy - radius > 740.f || cx + radius < -40.f || cx - radius > 1320.f) {
                continue;
            }

            const float a = pageAlpha * params.alpha * params.scatterAlpha * usbAlphaMul;
            if (a <= 0.01f) continue;

            // 1. Grounded 3D contact shadow offset slightly down-right
            if (shadowTex) {
                const float shR = radius * (1.22f + 0.12f * std::max(0.f, focusClamped));
                const float shX = cx + (5.f + 3.f * std::max(0.f, focusClamped));
                const float shY = cy + (13.f + 7.f * std::max(0.f, focusClamped));
                r.drawTexture(shadowTex,
                              {shX - shR, shY - shR * 0.84f, shR * 2.f, shR * 1.68f},
                              nxui::Color(1.f, 1.f, 1.f, (0.72f + 0.20f * std::max(0.f, focusClamped)) * a));
            }

            const bool isMounted = (idx == params.mountedIndex);
            const bool isRunning = (idx == params.runningIndex);

            // 2. EXACTLY CONCENTRIC PlayStation Vita cyan selection halo & rings centered on (cx, cy)!
            if (focusClamped > 0.02f && scatterAbs < 0.05f && !params.hideSelectedBubble) {
                const float fA = std::clamp(focusClamped, 0.f, 1.f) * (1.f - scatterAbs * 20.f);
                const float breath = 0.85f + 0.15f * std::sin(params.nowSec * 4.0f);

                // Concentric luminous cyan ambient aura
                r.drawCircle({cx, cy}, radius + 17.f,
                             nxui::Color(0.20f, 0.80f, 1.f, 0.22f * fA * breath * a), 48);
                r.drawCircle({cx, cy}, radius + 10.f,
                             nxui::Color(0.36f, 0.90f, 1.f, 0.20f * fA * breath * a), 48);

                // Outer glowing cyan ring (perfectly centered on cx, cy)
                const float ring1R = radius + 9.5f + 2.2f * breath;
                r.drawRoundedRectOutline(
                    {cx - ring1R, cy - ring1R, ring1R * 2.f, ring1R * 2.f},
                    nxui::Color(0.46f, 0.92f, 1.f, 0.60f * fA * breath * a),
                    ring1R, 3.0f);

                // Crisp inner cyan ring embracing the 3D sphere concentrically
                const float ring2R = radius + 3.0f;
                r.drawRoundedRectOutline(
                    {cx - ring2R, cy - ring2R, ring2R * 2.f, ring2R * 2.f},
                    nxui::Color(0.76f, 0.97f, 1.f, (0.78f + 0.20f * breath) * fA * a),
                    ring2R, 2.8f);

                // Expanding concentric water-ripple wave on focus change
                if (g.id == m_rippleItemId && m_rippleProgress < 1.f) {
                    const float rp = m_rippleProgress;
                    const float ripR = radius * (1.02f + 0.44f * rp);
                    const float ripA = (1.f - rp) * (1.f - rp) * 0.65f * a;
                    r.drawRoundedRectOutline(
                        {cx - ripR, cy - ripR, ripR * 2.f, ripR * 2.f},
                        nxui::Color(0.62f, 0.95f, 1.f, ripA),
                        ripR, 3.6f - 2.0f * rp);
                }
            } else if ((isRunning || isMounted) && scatter < 0.15f) {
                const float pulse = 0.62f + 0.38f * std::sin(params.nowSec * 3.1f);
                const nxui::Color ringCol = isRunning
                    ? nxui::Color(0.28f, 0.96f, 0.62f, (0.55f + 0.32f * pulse) * a)
                    : nxui::Color(0.28f, 0.86f, 1.f, (0.55f + 0.32f * pulse) * a);
                const float ringR = radius + 3.5f;
                r.drawRoundedRectOutline(
                    {cx - ringR, cy - ringR, ringR * 2.f, ringR * 2.f},
                    ringCol, ringR, 2.6f);
            }

            // 3. 3D Spherical Bubble texture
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

            // 4. Pure-white dynamic glass glint overlay
            if (domeTex) {
                r.drawTexture(domeTex, bubbleRect, nxui::Color(1.f, 1.f, 1.f, 0.92f * a));
            }

            // 5. Micro-badges: XCI bubbles display crisp USB or microSD ICONS (no "USB"/"XCI" text!)
            if (scatterAbs < 0.28f && usbScaleMul > 0.65f) {
                const float ba = a * std::clamp(1.f - scatterAbs * 3.6f, 0.f, 1.f);

                // Storage source icon badge for all XCI bubbles (USB trident vs microSD card icon)
                if (g.isXci()) {
                    const nxui::Texture* srcIcon = g.xciIsUsb ? art.usbBadgeTexture() : art.sdBadgeTexture();
                    if (srcIcon) {
                        const float iconSz = std::clamp(radius * 0.46f, 30.f, 40.f);
                        const float ix = cx + radius * 0.65f;
                        const float iy = cy + radius * 0.65f;
                        // Subtle drop shadow behind the glossy icon badge
                        r.drawCircle({ix + 1.5f, iy + 2.5f}, iconSz * 0.52f,
                                     nxui::Color(0.0f, 0.03f, 0.08f, 0.58f * ba), 20);
                        r.drawTexture(srcIcon,
                                      {ix - iconSz * 0.5f, iy - iconSz * 0.5f, iconSz, iconSz},
                                      nxui::Color(1.f, 1.f, 1.f, ba));
                    }
                }

                if (badgeFont) {
                    if (isRunning) {
                        const float bw = 68.f, bh = 20.f;
                        const nxui::Rect br{cx - bw * 0.5f, cy + radius - bh * 0.72f, bw, bh};
                        r.drawRoundedRect(br, nxui::Color(0.06f, 0.62f, 0.36f, 0.95f * ba), bh * 0.5f);
                        r.drawRoundedRectOutline(br, nxui::Color(0.60f, 1.f, 0.80f, 0.90f * ba), bh * 0.5f, 1.2f);
                        const char* txt = "ABIERTO";
                        const float sc = 0.58f;
                        const nxui::Vec2 tsz = badgeFont->measure(txt);
                        r.drawText(txt, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                         br.y + (br.height - tsz.y * sc) * 0.5f},
                                   badgeFont, nxui::Color(1.f, 1.f, 1.f, ba), sc);
                    } else if (isMounted) {
                        const float bw = 74.f, bh = 20.f;
                        const nxui::Rect br{cx - bw * 0.5f, cy + radius - bh * 0.72f, bw, bh};
                        r.drawRoundedRect(br, nxui::Color(0.04f, 0.46f, 0.86f, 0.95f * ba), bh * 0.5f);
                        r.drawRoundedRectOutline(br, nxui::Color(0.62f, 0.94f, 1.f, 0.95f * ba), bh * 0.5f, 1.2f);
                        const char* txt = "MONTADO";
                        const float sc = 0.58f;
                        const nxui::Vec2 tsz = badgeFont->measure(txt);
                        r.drawText(txt, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                         br.y + (br.height - tsz.y * sc) * 0.5f},
                                   badgeFont, nxui::Color(1.f, 1.f, 1.f, ba), sc);
                    } else if (!g.isXci() && !g.path.empty()) {
                        const char* tag = "NRO";
                        const float bw = 38.f, bh = 18.f;
                        const nxui::Rect br{cx + radius * 0.36f, cy + radius * 0.52f, bw, bh};
                        r.drawRoundedRect(br, nxui::Color(0.24f, 0.14f, 0.46f, 0.90f * ba), bh * 0.5f);
                        r.drawRoundedRectOutline(br, nxui::Color(0.78f, 0.64f, 1.f, 0.78f * ba), bh * 0.5f, 1.1f);
                        const float sc = 0.56f;
                        const nxui::Vec2 tsz = badgeFont->measure(tag);
                        r.drawText(tag, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                         br.y + (br.height - tsz.y * sc) * 0.5f},
                                   badgeFont, nxui::Color(0.96f, 0.94f, 1.f, ba), sc);
                    }

                    if (g.xciHasAvailableUpdate && !g.xciLatestVersion.empty()) {
                        const nxui::Vec2 uc{cx + radius * 0.72f, cy - radius * 0.70f};
                        const float ur = 9.5f;
                        r.drawCircle(uc, ur, nxui::Color(0.96f, 0.64f, 0.12f, 0.96f * ba), 18);
                        r.drawRoundedRectOutline({uc.x - ur, uc.y - ur, ur * 2.f, ur * 2.f},
                                                 nxui::Color(1.f, 0.95f, 0.82f, 0.92f * ba), ur, 1.2f);
                        const char* up = "^";
                        const float sc = 0.62f;
                        const nxui::Vec2 usz = badgeFont->measure(up);
                        r.drawText(up, {uc.x - usz.x * sc * 0.5f, uc.y - usz.y * sc * 0.45f},
                                   badgeFont, nxui::Color(0.10f, 0.06f, 0.02f, ba), sc);
                    }

                    // Discrete OpenPak + Pando dual-network pill (top rim of bubble, always showing both networks even when 0)
                    if (params.nextendoPlayers && !params.nextendoPlayers->empty()) {
                        const std::uint64_t nxTid = cards::nextendoTitleId(g);
                        if (nxTid != 0) {
                            cards::OnlineTitleCounts oc{};
                            cards::findOnlineCounts(*params.nextendoPlayers, nxTid, oc);
                            const int opCnt = oc.openpakCount();
                            const int pnCnt = oc.pandoCount();
                            const std::string opTxt = (opCnt > 999) ? "OP 999+" : ("OP " + std::to_string(opCnt));
                            const std::string pnTxt = (pnCnt > 999) ? "PN 999+" : ("PN " + std::to_string(pnCnt));
                            const float sc = 0.50f;
                            const nxui::Vec2 opSz = badgeFont->measure(opTxt);
                            const nxui::Vec2 pnSz = badgeFont->measure(pnTxt);
                            const float bh = 18.f;
                            const float bw = 7.f + 7.f + 3.5f + opSz.x * sc + 8.f + 7.f + 3.5f + pnSz.x * sc + 7.f;
                            const nxui::Rect np{cx - bw * 0.5f, cy - radius - 4.f, bw, bh};
                            const bool anyActive = (opCnt > 0 || pnCnt > 0);
                            r.drawRoundedRect({np.x + 1.0f, np.y + 1.8f, np.width, np.height},
                                              nxui::Color(0.0f, 0.03f, 0.08f, 0.45f * ba), bh * 0.5f);
                            r.drawRoundedRect(np, anyActive ? nxui::Color(0.03f, 0.14f, 0.15f, 0.92f * ba)
                                                            : nxui::Color(0.05f, 0.10f, 0.16f, 0.80f * ba), bh * 0.5f);
                            r.drawRoundedRectOutline(np, anyActive ? nxui::Color(0.36f, 0.96f, 0.66f, 0.80f * ba)
                                                                   : nxui::Color(0.48f, 0.64f, 0.78f, 0.52f * ba), bh * 0.5f, 1.1f);
                            const float breathe = 0.5f + 0.5f * std::sin(params.nowSec * 3.0f);
                            float dx = np.x + 9.5f;
                            const float dy = np.y + bh * 0.5f;
                            if (opCnt > 0) {
                                r.drawCircle({dx, dy}, 2.8f + 1.6f * breathe,
                                             nxui::Color(0.22f, 0.96f, 0.56f, 0.28f * (1.f - breathe) * ba), 14);
                                r.drawCircle({dx, dy}, 2.8f, nxui::Color(0.24f, 0.98f, 0.58f, ba), 14);
                            } else {
                                r.drawCircle({dx, dy}, 2.5f, nxui::Color(0.50f, 0.62f, 0.74f, 0.82f * ba), 12);
                            }
                            dx += 6.f;
                            r.drawText(opTxt, {dx, np.y + (bh - opSz.y * sc) * 0.5f - 0.5f},
                                       badgeFont, nxui::Color(0.96f, 1.f, 0.98f, (opCnt > 0 ? 1.f : 0.78f) * ba), sc);
                            dx += opSz.x * sc + 8.5f;
                            if (pnCnt > 0) {
                                r.drawCircle({dx, dy}, 2.8f + 1.6f * breathe,
                                             nxui::Color(0.24f, 0.82f, 1.f, 0.28f * (1.f - breathe) * ba), 14);
                                r.drawCircle({dx, dy}, 2.8f, nxui::Color(0.26f, 0.84f, 1.f, ba), 14);
                            } else {
                                r.drawCircle({dx, dy}, 2.5f, nxui::Color(0.50f, 0.62f, 0.74f, 0.82f * ba), 12);
                            }
                            dx += 6.f;
                            r.drawText(pnTxt, {dx, np.y + (bh - pnSz.y * sc) * 0.5f - 0.5f},
                                       badgeFont, nxui::Color(0.96f, 1.f, 0.98f, (pnCnt > 0 ? 1.f : 0.78f) * ba), sc);
                        }
                    }
                }
            }

            // 6. Clean white PS Vita label (1-2 centered lines, tight shadow)
            if (labelFont && usbScaleMul > 0.45f) {
                const float la = a * std::clamp(1.f - scatterAbs * 1.4f, 0.f, 1.f);
                if (la > 0.02f) {
                    const float sc = 0.86f + 0.05f * std::max(0.f, focusClamped);
                    const auto [line1, line2] = wrapTwoLines(g.name, labelFont, sc, 216.f);
                    const float baseLabelY = cy + radius + 5.f;
                    auto drawShadowed = [&](const std::string& s, float yPos) {
                        if (s.empty()) return;
                        const nxui::Vec2 tsz = labelFont->measure(s);
                        const float tx = cx - tsz.x * sc * 0.5f;
                        r.drawText(s, {tx + 1.4f, yPos + 1.8f}, labelFont,
                                   nxui::Color(0.01f, 0.04f, 0.10f, 0.82f * la), sc);
                        r.drawText(s, {tx - 0.6f, yPos + 0.8f}, labelFont,
                                   nxui::Color(0.01f, 0.04f, 0.10f, 0.42f * la), sc);
                        r.drawText(s, {tx, yPos}, labelFont,
                                   nxui::Color(1.f, 1.f, 1.f, la), sc);
                    };
                    drawShadowed(line1, baseLabelY);
                    if (!line2.empty()) drawShadowed(line2, baseLabelY + 20.f);
                }
            }
        }
    }

    // 7. Sequential randomized USB Zoom-Out exiting bubbles on this page
    if (params.usbExiting && !params.usbExiting->empty() && scatterAbs < 0.5f) {
        for (const auto& ex : *params.usbExiting) {
            if (ex.pageIdx != pageIdx) continue;
            const float localT = (ex.elapsed - ex.delay) / std::max(0.01f, ex.duration);
            if (localT >= 1.f) continue;

            // Before its sequential turn starts, bubble remains visible at full size; once its turn begins, Zoom-Out!
            const float p = std::clamp(localT, 0.f, 1.f);
            const float zoom = (localT <= 0.f) ? 1.f : (1.f - p * p);
            const float exAlpha = pageAlpha * params.alpha * params.scatterAlpha * std::clamp(1.f - p * 1.15f, 0.f, 1.f);
            if (exAlpha <= 0.01f || zoom <= 0.02f) continue;

            const nxui::Vec2 base = slotCenter(ex.slotIdx, params.isTvMode);
            const float cx = base.x;
            const float cy = base.y + pageOffsetY + params.edgeBounceY;
            const float radius = kRestRadius * zoom;
            const nxui::Rect br{cx - radius, cy - radius, radius * 2.f, radius * 2.f};

            if (shadowTex) {
                const float shR = radius * 1.20f;
                r.drawTexture(shadowTex, {cx + 5.f - shR, cy + 12.f - shR * 0.84f, shR * 2.f, shR * 1.68f},
                              nxui::Color(1.f, 1.f, 1.f, 0.65f * exAlpha));
            }
            float texFade = 0.f;
            if (const nxui::Texture* tex = art.find(ex.id, params.nowSec, texFade)) {
                r.drawTextureRounded(tex, br, radius, nxui::Color(1.f, 1.f, 1.f, exAlpha));
            } else {
                r.drawCircle({cx, cy}, radius, nxui::Color(0.14f, 0.32f, 0.60f, 0.85f * exAlpha), 36);
            }
            if (domeTex) {
                r.drawTexture(domeTex, br, nxui::Color(1.f, 1.f, 1.f, 0.85f * exAlpha));
            }
            if (labelFont && zoom > 0.45f) {
                const float sc = 0.84f * zoom;
                const auto [l1, l2] = wrapTwoLines(ex.name, labelFont, sc, 210.f);
                const nxui::Vec2 s1 = labelFont->measure(l1);
                r.drawText(l1, {cx - s1.x * sc * 0.5f, cy + radius + 5.f}, labelFont,
                           nxui::Color(1.f, 1.f, 1.f, exAlpha), sc);
            }
        }
    }
}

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
            r.drawCircle({kLeftDotsX, cy}, rad + 10.f,
                         nxui::Color(0.76f, 0.92f, 1.f, 0.22f * active * alpha), 20);
            r.drawCircle({kLeftDotsX, cy}, rad + 5.f,
                         nxui::Color(0.92f, 0.98f, 1.f, 0.42f * active * alpha), 18);
        }
        r.drawCircle({kLeftDotsX, cy}, rad,
                     nxui::Color(1.f, 1.f, 1.f, (0.36f + 0.64f * active) * alpha), 18);
    }
}

void VitaBubbleGrid::drawRightNavArrow(nxui::Renderer& r, float nowSec, float alpha) const {
    if (alpha <= 0.01f) return;
    const float pulse = std::sin(nowSec * 2.2f) * 2.2f;
    const float x = kRightArrowX + pulse;
    const float y = kRightArrowY;

    r.drawTriangle({x - 10.f, y - 20.f + 3.f}, {x + 17.f, y + 3.f}, {x - 10.f, y + 20.f + 3.f},
                   nxui::Color(0.01f, 0.04f, 0.12f, 0.45f * alpha));
    r.drawTriangle({x - 11.f, y}, {x + 16.f, y}, {x - 11.f, y + 19.f},
                   nxui::Color(0.72f, 0.80f, 0.90f, 0.86f * alpha));
    r.drawTriangle({x - 11.f, y - 19.f}, {x + 16.f, y}, {x - 11.f, y},
                   nxui::Color(0.97f, 0.99f, 1.f, 0.94f * alpha));
}

void VitaBubbleGrid::draw(nxui::Renderer& r,
                          const std::vector<cards::Game>& items,
                          VitaArtCache& art,
                          nxui::Font* labelFont,
                          nxui::Font* badgeFont,
                          const RenderParams& params) {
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

    const float sideAlpha = params.alpha * std::clamp(1.f - params.liveAreaTransition * 2.5f, 0.f, 1.f);
    drawLeftPageIndicators(r, pages, params.pageScroll, sideAlpha);
    drawRightNavArrow(r, params.nowSec, sideAlpha);
}

int VitaBubbleGrid::hitTestBubble(float x, float y, int itemCount, float pageScroll, bool isTvMode) {
    if (itemCount <= 0 || y < 44.f || y > 690.f) return -1;
    const int page = std::clamp(static_cast<int>(std::lround(pageScroll)), 0, totalPages(itemCount) - 1);
    const int start = page * kPerPage;
    const int end = std::min(itemCount, start + kPerPage);
    const float pageOffY = (static_cast<float>(page) - pageScroll) * kPageStrideY;

    constexpr float kHitRadius = kRestRadius * 1.15f;
    for (int idx = start; idx < end; ++idx) {
        const nxui::Vec2 c = slotCenter(idx - start, isTvMode);
        const float dx = x - c.x;
        const float dy = y - (c.y + pageOffY);
        if (dx * dx + dy * dy <= kHitRadius * kHitRadius) return idx;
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
