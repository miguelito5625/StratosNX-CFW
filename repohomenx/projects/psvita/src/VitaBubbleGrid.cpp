#include "VitaBubbleGrid.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace psvita {
namespace {

// Authentic PlayStation Vita 3-4-3 staggered bubble layout geometry (logical 1280x720)
constexpr float kCenterX       = 632.f;
constexpr float kColStep       = 232.f;
constexpr float kRowBaseY      = 156.f;
constexpr float kRowStepY      = 182.f;
constexpr float kBubbleRadius  = 60.f;  // 120px diameter at rest; ~140px when focused
constexpr float kPageStrideY   = 650.f;

constexpr float kDotsX         = 1236.f;
constexpr float kDotsCenterY   = 368.f;
constexpr float kDotsStepY     = 22.f;

std::string fitBubbleLabel(const std::string& raw, nxui::Font* font, float scale, float maxWidth) {
    if (!font || raw.empty()) return {};
    if (font->measure(raw).x * scale <= maxWidth) return raw;
    // UTF-8 safe truncation with ellipsis
    std::string out = raw;
    while (out.size() > 3) {
        out.pop_back();
        while (!out.empty() && (static_cast<unsigned char>(out.back()) & 0xC0) == 0x80) {
            out.pop_back();
        }
        std::string cand = out + "...";
        if (font->measure(cand).x * scale <= maxWidth) return cand;
    }
    return out;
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
    const float colScale = isTvMode ? 0.96f : 1.0f; // slight TV overscan-safe compaction
    const float stepX = kColStep * colScale;
    const float x = (row == 1)
        ? (kCenterX + (static_cast<float>(col) - 1.5f) * stepX)
        : (kCenterX + (static_cast<float>(col) - 1.0f) * stepX);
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
        // Linear fallback across rows on the same page (or adjacent page) so edge items never feel stuck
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

        // If target row on nextPage doesn't have enough items (partial last page), clamp to highest populated row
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

void VitaBubbleGrid::update(float dt, int focusIndex, const std::vector<cards::Game>& items) {
    const std::uint64_t focusedId =
        (!items.empty() && focusIndex >= 0 && focusIndex < static_cast<int>(items.size()))
            ? items[static_cast<std::size_t>(focusIndex)].id
            : 0;

    if (focusedId != 0) {
        auto& v = m_focusAnim[focusedId];
        const float k = 1.f - std::exp(-15.5f * dt);
        v += (1.f - v) * k;
        if (v > 0.998f) v = 1.f;
    }

    for (auto it = m_focusAnim.begin(); it != m_focusAnim.end();) {
        if (it->first == focusedId) {
            ++it;
            continue;
        }
        const float k = 1.f - std::exp(-13.0f * dt);
        it->second *= (1.f - k);
        if (it->second < 0.002f) {
            it = m_focusAnim.erase(it);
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

    // Draw unfocused bubbles first, then the focused bubble last so its zoom & halo sit cleanly on top
    for (int pass = 0; pass < 2; ++pass) {
        for (int idx = start; idx < end; ++idx) {
            const bool isFocused = (idx == params.focusIndex);
            if ((pass == 0 && isFocused) || (pass == 1 && !isFocused)) continue;

            const cards::Game& g = items[static_cast<std::size_t>(idx)];
            const int slot = idx - start;
            const nxui::Vec2 base = slotCenter(slot, params.isTvMode);

            const auto fit = m_focusAnim.find(g.id);
            const float focusT = (fit != m_focusAnim.end()) ? fit->second : (isFocused ? 1.f : 0.f);

            // Subtle PS Vita organic floating breath (each bubble has a unique phase)
            const float phase = static_cast<float>(slot) * 0.78f + static_cast<float>(pageIdx) * 1.4f;
            const float bobY = std::sin(params.nowSec * 1.45f + phase) * (2.2f + 1.4f * focusT);

            // Spring zoom + gentle lift on selection
            const float scale = 1.0f + 0.165f * focusT;
            const float radius = kBubbleRadius * scale;
            const float liftY = -6.5f * focusT;
            const float cx = base.x;
            const float cy = base.y + pageOffsetY + bobY + liftY;

            // Clip out off-screen bubbles during fast page slides
            if (cy + radius + 44.f < 36.f || cy - radius > 728.f) continue;

            const float dimByCard = 1.f - params.cardOpenProgress * (isFocused ? 0.18f : 0.48f);
            const float a = pageAlpha * params.alpha * dimByCard;
            if (a <= 0.01f) continue;

            // 1. Soft radial drop shadow beneath the floating sphere
            if (shadowTex) {
                const float shR = radius * (1.24f + 0.10f * focusT);
                const float shY = cy + 12.f + 5.f * focusT;
                r.drawTexture(shadowTex,
                              {cx - shR, shY - shR * 0.86f, shR * 2.f, shR * 1.72f},
                              nxui::Color(1.f, 1.f, 1.f, (0.68f + 0.18f * focusT) * a));
            }

            // 2. Iconic PS Vita luminous selection ring + ambient halo when focused
            const bool isMounted = (idx == params.mountedIndex);
            const bool isRunning = (idx == params.runningIndex);

            if (focusT > 0.01f) {
                const float pulse = 0.82f + 0.18f * std::sin(params.nowSec * 4.2f);
                const float outerR = radius + 11.f + 3.f * pulse;
                r.drawCircle({cx, cy}, outerR,
                             nxui::Color(0.32f, 0.82f, 1.f, 0.22f * focusT * pulse * a), 48);
                const float ringR = radius + 4.5f;
                r.drawRoundedRectOutline(
                    {cx - ringR, cy - ringR, ringR * 2.f, ringR * 2.f},
                    nxui::Color(0.76f, 0.96f, 1.f, (0.78f + 0.22f * pulse) * focusT * a),
                    ringR, 3.2f);
            } else if (isRunning || isMounted) {
                const float pulse = 0.65f + 0.35f * std::sin(params.nowSec * 3.2f);
                const nxui::Color ringCol = isRunning
                    ? nxui::Color(0.24f, 0.94f, 0.62f, (0.58f + 0.30f * pulse) * a)
                    : nxui::Color(0.24f, 0.82f, 1.f, (0.58f + 0.30f * pulse) * a);
                const float ringR = radius + 3.5f;
                r.drawRoundedRectOutline(
                    {cx - ringR, cy - ringR, ringR * 2.f, ringR * 2.f},
                    ringCol, ringR, 2.6f);
            }

            // 3. Circular bubble base & game/app texture (GPU SDF anti-aliased perfect circle!)
            const nxui::Rect bubbleRect{cx - radius, cy - radius, radius * 2.f, radius * 2.f};
            float texFade = 0.f;
            const nxui::Texture* iconTex = art.find(g.id, params.nowSec, texFade);

            if (iconTex) {
                // Dark backing sphere while texture fades in
                if (texFade < 0.99f) {
                    r.drawCircle({cx, cy}, radius, nxui::Color(0.08f, 0.18f, 0.32f, 0.85f * a), 44);
                }
                r.drawTextureRounded(iconTex, bubbleRect, radius,
                                     nxui::Color(1.f, 1.f, 1.f, texFade * a));
            } else {
                // Smooth translucent glass orb placeholder while worker decodes icon
                r.drawCircle({cx, cy}, radius, nxui::Color(0.10f, 0.26f, 0.48f, 0.78f * a), 44);
            }

            // 4. Glossy PS Vita 3D glass-dome specular overlay
            if (domeTex) {
                r.drawTexture(domeTex, bubbleRect, nxui::Color(1.f, 1.f, 1.f, 0.96f * a));
            }

            // Subtle crisp white/glass bevel outline around every bubble
            r.drawRoundedRectOutline(bubbleRect,
                                     nxui::Color(0.92f, 0.97f, 1.f, (0.34f + 0.38f * focusT) * a),
                                     radius, 1.6f);

            // 5. Micro-badges (Mounted XCI, Running, XCI USB/SD, Update available)
            if (badgeFont) {
                if (isRunning) {
                    const float bw = 64.f, bh = 19.f;
                    const nxui::Rect br{cx - bw * 0.5f, cy + radius - bh * 0.65f, bw, bh};
                    r.drawRoundedRect(br, nxui::Color(0.06f, 0.62f, 0.38f, 0.96f * a), 9.5f);
                    r.drawRoundedRectOutline(br, nxui::Color(0.55f, 1.f, 0.80f, 0.90f * a), 9.5f, 1.2f);
                    const char* txt = "ABIERTO";
                    const float sc = 0.58f;
                    const nxui::Vec2 tsz = badgeFont->measure(txt);
                    r.drawText(txt, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                     br.y + (br.height - tsz.y * sc) * 0.5f},
                               badgeFont, nxui::Color(1.f, 1.f, 1.f, a), sc);
                } else if (isMounted) {
                    const float bw = 72.f, bh = 19.f;
                    const nxui::Rect br{cx - bw * 0.5f, cy + radius - bh * 0.65f, bw, bh};
                    r.drawRoundedRect(br, nxui::Color(0.04f, 0.48f, 0.86f, 0.96f * a), 9.5f);
                    r.drawRoundedRectOutline(br, nxui::Color(0.58f, 0.92f, 1.f, 0.95f * a), 9.5f, 1.2f);
                    const char* txt = "MONTADO";
                    const float sc = 0.58f;
                    const nxui::Vec2 tsz = badgeFont->measure(txt);
                    r.drawText(txt, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                     br.y + (br.height - tsz.y * sc) * 0.5f},
                               badgeFont, nxui::Color(1.f, 1.f, 1.f, a), sc);
                } else if (g.isXci()) {
                    const char* tag = g.xciIsUsb ? "USB" : "XCI";
                    const float bw = 36.f, bh = 18.f;
                    const nxui::Rect br{cx + radius * 0.34f, cy + radius * 0.50f, bw, bh};
                    const nxui::Color bg = g.xciIsUsb
                        ? nxui::Color(0.06f, 0.34f, 0.54f, 0.92f * a)
                        : nxui::Color(0.08f, 0.14f, 0.26f, 0.88f * a);
                    r.drawRoundedRect(br, bg, 9.f);
                    r.drawRoundedRectOutline(br, nxui::Color(0.54f, 0.86f, 1.f, 0.78f * a), 9.f, 1.1f);
                    const float sc = 0.56f;
                    const nxui::Vec2 tsz = badgeFont->measure(tag);
                    r.drawText(tag, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                     br.y + (br.height - tsz.y * sc) * 0.5f},
                               badgeFont, nxui::Color(0.92f, 0.98f, 1.f, a), sc);
                } else if (!g.path.empty()) {
                    const char* tag = "NRO";
                    const float bw = 36.f, bh = 18.f;
                    const nxui::Rect br{cx + radius * 0.34f, cy + radius * 0.50f, bw, bh};
                    r.drawRoundedRect(br, nxui::Color(0.24f, 0.14f, 0.44f, 0.90f * a), 9.f);
                    r.drawRoundedRectOutline(br, nxui::Color(0.76f, 0.62f, 1.f, 0.78f * a), 9.f, 1.1f);
                    const float sc = 0.56f;
                    const nxui::Vec2 tsz = badgeFont->measure(tag);
                    r.drawText(tag, {br.x + (br.width - tsz.x * sc) * 0.5f,
                                     br.y + (br.height - tsz.y * sc) * 0.5f},
                               badgeFont, nxui::Color(0.96f, 0.94f, 1.f, a), sc);
                }

                // Tiny amber dot at top-right if an update is available in versions_db.tsv
                if (g.xciHasAvailableUpdate && !g.xciLatestVersion.empty()) {
                    const nxui::Vec2 uc{cx + radius * 0.72f, cy - radius * 0.70f};
                    r.drawCircle(uc, 9.5f, nxui::Color(0.96f, 0.64f, 0.12f, 0.96f * a), 18);
                    r.drawRoundedRectOutline({uc.x - 9.5f, uc.y - 9.5f, 19.f, 19.f},
                                             nxui::Color(1.f, 0.95f, 0.80f, 0.90f * a), 9.5f, 1.2f);
                    const char* up = "^";
                    const float sc = 0.62f;
                    const nxui::Vec2 usz = badgeFont->measure(up);
                    r.drawText(up, {uc.x - usz.x * sc * 0.5f, uc.y - usz.y * sc * 0.45f},
                               badgeFont, nxui::Color(0.10f, 0.06f, 0.02f, a), sc);
                }
            }

            // 6. Crisp PlayStation Vita centered label below bubble (with soft shadow for legibility)
            if (labelFont) {
                const float sc = 0.76f + 0.06f * focusT;
                const float maxW = 198.f + 20.f * focusT;
                const std::string text = fitBubbleLabel(g.name, labelFont, sc, maxW);
                const nxui::Vec2 tsz = labelFont->measure(text);
                const float tx = cx - tsz.x * sc * 0.5f;
                const float ty = cy + radius + 9.f;

                // Subtle translucent pill behind focused label for crisp contrast over bright crests
                if (focusT > 0.05f) {
                    const float pw = tsz.x * sc + 18.f;
                    const float ph = tsz.y * sc + 6.f;
                    r.drawRoundedRect({cx - pw * 0.5f, ty - 3.f, pw, ph},
                                      nxui::Color(0.02f, 0.07f, 0.16f, 0.58f * focusT * a), ph * 0.5f);
                }
                // Drop shadow + foreground text
                r.drawText(text, {tx + 1.2f, ty + 1.4f}, labelFont,
                           nxui::Color(0.01f, 0.03f, 0.08f, 0.78f * a), sc);
                r.drawText(text, {tx, ty}, labelFont,
                           nxui::Color(0.95f + 0.05f * focusT, 0.98f + 0.02f * focusT, 1.f,
                                       (0.90f + 0.10f * focusT) * a), sc);
            }
        }
    }
}

void VitaBubbleGrid::drawPageIndicators(nxui::Renderer& r, int pageCount,
                                        float pageScroll, float alpha) const {
    if (pageCount <= 1 || alpha <= 0.01f) return;
    const int visible = std::min(pageCount, 12);
    const float totalH = (visible - 1) * kDotsStepY;
    const float startY = kDotsCenterY - totalH * 0.5f;

    // Subtle glass vertical pill track behind dots
    r.drawRoundedRect({kDotsX - 11.f, startY - 16.f, 22.f, totalH + 32.f},
                      nxui::Color(0.02f, 0.06f, 0.14f, 0.34f * alpha), 11.f);

    for (int i = 0; i < visible; ++i) {
        const float cy = startY + i * kDotsStepY;
        const float dist = std::abs(pageScroll - static_cast<float>(i));
        const float active = std::clamp(1.f - dist, 0.f, 1.f);
        const float rad = 3.8f + 2.6f * active;
        if (active > 0.05f) {
            r.drawCircle({kDotsX, cy}, rad + 3.5f,
                         nxui::Color(0.40f, 0.88f, 1.f, 0.34f * active * alpha), 18);
        }
        r.drawCircle({kDotsX, cy}, rad,
                     nxui::Color(0.82f + 0.18f * active, 0.94f + 0.06f * active, 1.f,
                                 (0.40f + 0.60f * active) * alpha), 18);
    }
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

    // Render outgoing & incoming pages simultaneously during smooth vertical PS Vita scroll
    r.pushClipRect({0.f, 42.f, 1280.f, 678.f});
    for (int p = std::max(0, basePage - 1); p <= std::min(pages - 1, basePage + 1); ++p) {
        const float rel = static_cast<float>(p) - params.pageScroll;
        if (std::abs(rel) > 1.05f) continue;
        const float offsetY = rel * kPageStrideY;
        const float fade = std::clamp(1.f - std::abs(rel) * 0.72f, 0.f, 1.f);
        drawPage(r, items, p, offsetY, fade, art, labelFont, badgeFont, params);
    }
    r.popClipRect();

    drawPageIndicators(r, pages, params.pageScroll, params.alpha * (1.f - params.cardOpenProgress * 0.6f));
}

int VitaBubbleGrid::hitTestBubble(float x, float y, int itemCount, float pageScroll, bool isTvMode) {
    if (itemCount <= 0 || y < 44.f || y > 684.f) return -1;
    const int page = std::clamp(static_cast<int>(std::lround(pageScroll)), 0, totalPages(itemCount) - 1);
    const int start = page * kPerPage;
    const int end = std::min(itemCount, start + kPerPage);
    const float pageOffY = (static_cast<float>(page) - pageScroll) * kPageStrideY;

    constexpr float kHitRadius = kBubbleRadius * 1.18f;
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
    if (std::abs(x - kDotsX) > 26.f) return -1;
    const int visible = std::min(pageCount, 12);
    const float totalH = (visible - 1) * kDotsStepY;
    const float startY = kDotsCenterY - totalH * 0.5f;
    for (int i = 0; i < visible; ++i) {
        const float cy = startY + i * kDotsStepY;
        if (std::abs(y - cy) <= kDotsStepY * 0.5f) return i;
    }
    return -1;
}

} // namespace psvita
