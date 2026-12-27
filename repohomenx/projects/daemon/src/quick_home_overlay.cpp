#include "quick_home_overlay.hpp"
#include "quick_home_font.hpp"
#include <switchu/file_log.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>

extern "C" {
extern u64 __nx_vi_layer_id;
}

namespace switchu::daemon {
namespace {

constexpr int kCanvasW = 640;
constexpr int kCanvasH = 420;
constexpr int kCardPad = 6;
constexpr int kCardX   = kCardPad;
constexpr int kCardY   = kCardPad;
constexpr int kCardW   = kCanvasW - kCardPad * 2;
constexpr int kCardH   = kCanvasH - kCardPad * 2;

constexpr int kItemCount = 5;
constexpr int kItemX     = 26;
constexpr int kItemW     = kCanvasW - 52;
constexpr int kItemH     = 40;
constexpr int kItemGap   = 6;
constexpr int kItemY0    = 136;

constexpr const char* kItemTitles[kItemCount] = {
    "Reanudar aplicación",
    "Cerrar app y abrir Full Launcher Mod",
    "Modo de espera (Reposo)",
    "Reiniciar consola",
    "Apagar consola",
};

constexpr const char* kItemBadges[kItemCount] = {
    "[A] / [HOME]",
    "[X]",
    "[Y]",
    "",
    "",
};

Result viAddToLayerStack(ViLayer* layer, ViLayerStack stack) {
    const struct {
        u32 stack;
        u32 pad;
        u64 layer_id;
    } in = { static_cast<u32>(stack), 0, layer->layer_id };
    return serviceDispatchIn(viGetSession_IManagerDisplayService(), 6000, in);
}

inline uint8_t mulAlpha(uint8_t a, uint8_t b) {
    return static_cast<uint8_t>((static_cast<uint32_t>(a) * static_cast<uint32_t>(b) + 127u) / 255u);
}

inline void blendPixel(uint16_t* fb, uint32_t stridePx, int x, int y,
                       uint8_t sr, uint8_t sg, uint8_t sb, uint8_t sa) {
    if (x < 0 || x >= kCanvasW || y < 0 || y >= kCanvasH || sa == 0)
        return;

    uint16_t* dstPtr = &fb[static_cast<uint32_t>(y) * stridePx + static_cast<uint32_t>(x)];
    if (sa >= 250) {
        *dstPtr = RGBA4_FROM_RGBA8(sr, sg, sb, 255);
        return;
    }

    const uint16_t d = *dstPtr;
    const uint32_t dr = ((d >> 0)  & 0xFu) * 17u;
    const uint32_t dg = ((d >> 4)  & 0xFu) * 17u;
    const uint32_t db = ((d >> 8)  & 0xFu) * 17u;
    const uint32_t da = ((d >> 12) & 0xFu) * 17u;

    const uint32_t invA = 255u - sa;
    const uint32_t daScaled = (da * invA + 127u) / 255u;
    const uint32_t outA = sa + daScaled;
    if (outA == 0) {
        *dstPtr = 0;
        return;
    }

    uint32_t outR = (sr * sa + dr * daScaled + outA / 2u) / outA;
    uint32_t outG = (sg * sa + dg * daScaled + outA / 2u) / outA;
    uint32_t outB = (sb * sa + db * daScaled + outA / 2u) / outA;
    if (outR > 255u) outR = 255u;
    if (outG > 255u) outG = 255u;
    if (outB > 255u) outB = 255u;
    const uint32_t clampedA = outA > 255u ? 255u : outA;

    const uint32_t qr = (outR * 15u + 127u) / 255u;
    const uint32_t qg = (outG * 15u + 127u) / 255u;
    const uint32_t qb = (outB * 15u + 127u) / 255u;
    const uint32_t qa = (clampedA * 15u + 127u) / 255u;
    *dstPtr = static_cast<uint16_t>((qa << 12) | (qb << 8) | (qg << 4) | qr);
}

uint32_t isqrt32(uint32_t v) {
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return res;
}

void fillRect(uint16_t* fb, uint32_t stridePx, int x0, int y0, int w, int h,
              uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    if (w <= 0 || h <= 0 || a == 0) return;
    int x1 = x0 + w;
    int y1 = y0 + h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > kCanvasW) x1 = kCanvasW;
    if (y1 > kCanvasH) y1 = kCanvasH;
    for (int y = y0; y < y1; ++y) {
        for (int x = x0; x < x1; ++x) {
            blendPixel(fb, stridePx, x, y, r, g, b, a);
        }
    }
}

void fillCircleAA(uint16_t* fb, uint32_t stridePx, int cx, int cy, int r,
                  uint8_t cr, uint8_t cg, uint8_t cb, uint8_t ca) {
    if (r <= 0 || ca == 0) return;
    const int rFp = r * 16;
    for (int y = cy - r - 1; y <= cy + r + 1; ++y) {
        if (y < 0 || y >= kCanvasH) continue;
        const int dy = y - cy;
        for (int x = cx - r - 1; x <= cx + r + 1; ++x) {
            if (x < 0 || x >= kCanvasW) continue;
            const int dx = x - cx;
            const int distFp = static_cast<int>(isqrt32(static_cast<uint32_t>(dx * dx + dy * dy) * 256u));
            if (distFp > rFp + 16) continue;
            const uint8_t cov = (distFp <= rFp)
                ? 255u
                : static_cast<uint8_t>(((rFp + 16 - distFp) * 255) / 16);
            blendPixel(fb, stridePx, x, y, cr, cg, cb, mulAlpha(ca, cov));
        }
    }
}

void drawRoundedBox(uint16_t* fb, uint32_t stridePx,
                    int x0, int y0, int w, int h, int radius,
                    uint8_t bgR, uint8_t bgG, uint8_t bgB, uint8_t bgA,
                    uint8_t brdR, uint8_t brdG, uint8_t brdB, uint8_t brdA,
                    int borderPx = 1) {
    if (w <= 0 || h <= 0) return;
    if (radius > w / 2) radius = w / 2;
    if (radius > h / 2) radius = h / 2;

    const int cxL = x0 + radius;
    const int cxR = x0 + w - 1 - radius;
    const int cyT = y0 + radius;
    const int cyB = y0 + h - 1 - radius;
    const int rFp = radius * 16;
    const int brdFp = std::max(1, borderPx) * 16;

    const int sy0 = std::max(0, y0);
    const int sy1 = std::min(kCanvasH, y0 + h);
    const int sx0 = std::max(0, x0);
    const int sx1 = std::min(kCanvasW, x0 + w);

    for (int y = sy0; y < sy1; ++y) {
        int dy = 0;
        if (y < cyT) dy = cyT - y;
        else if (y > cyB) dy = y - cyB;

        for (int x = sx0; x < sx1; ++x) {
            int dx = 0;
            if (x < cxL) dx = cxL - x;
            else if (x > cxR) dx = x - cxR;

            if (dx == 0 && dy == 0) {
                int edge = x - x0;
                edge = std::min(edge, (x0 + w - 1) - x);
                edge = std::min(edge, y - y0);
                edge = std::min(edge, (y0 + h - 1) - y);
                if (brdA > 0 && edge < borderPx) {
                    blendPixel(fb, stridePx, x, y, brdR, brdG, brdB, brdA);
                } else {
                    blendPixel(fb, stridePx, x, y, bgR, bgG, bgB, bgA);
                }
                continue;
            }

            int distFp = 0;
            if (dx == 0) distFp = dy * 16;
            else if (dy == 0) distFp = dx * 16;
            else distFp = static_cast<int>(isqrt32(static_cast<uint32_t>(dx * dx + dy * dy) * 256u));

            const int diff = distFp - rFp;
            if (diff > 16) continue;

            if (diff > 0) {
                const uint8_t cov = static_cast<uint8_t>(((16 - diff) * 255) / 16);
                if (brdA > 0)
                    blendPixel(fb, stridePx, x, y, brdR, brdG, brdB, mulAlpha(brdA, cov));
                else
                    blendPixel(fb, stridePx, x, y, bgR, bgG, bgB, mulAlpha(bgA, cov));
            } else if (brdA > 0 && diff >= -brdFp) {
                blendPixel(fb, stridePx, x, y, brdR, brdG, brdB, brdA);
            } else {
                blendPixel(fb, stridePx, x, y, bgR, bgG, bgB, bgA);
            }
        }
    }
}

uint16_t decodeUtf8(const char** s) {
    const unsigned char* p = reinterpret_cast<const unsigned char*>(*s);
    uint16_t cp = '?';
    if (p[0] < 0x80u) {
        cp = p[0];
        *s += 1;
    } else if ((p[0] & 0xE0u) == 0xC0u && p[1]) {
        cp = static_cast<uint16_t>(((p[0] & 0x1Fu) << 6) | (p[1] & 0x3Fu));
        *s += 2;
    } else if ((p[0] & 0xF0u) == 0xE0u && p[1] && p[2]) {
        cp = static_cast<uint16_t>(((p[0] & 0x0Fu) << 12) | ((p[1] & 0x3Fu) << 6) | (p[2] & 0x3Fu));
        *s += 3;
    } else {
        *s += 1;
    }
    return cp;
}

const OsdFontGlyph* findGlyph(const OsdFontAtlas* font, uint16_t cp) {
    if (!font || !font->glyphs || font->glyph_count == 0)
        return nullptr;
    int lo = 0;
    int hi = static_cast<int>(font->glyph_count) - 1;
    while (lo <= hi) {
        const int mid = (lo + hi) >> 1;
        const uint16_t gcp = font->glyphs[mid].codepoint;
        if (gcp == cp) return &font->glyphs[mid];
        if (gcp < cp) lo = mid + 1;
        else hi = mid - 1;
    }
    return (cp != '?') ? findGlyph(font, '?') : nullptr;
}

int measureText(const OsdFontAtlas* font, const char* text) {
    if (!font || !text) return 0;
    int w = 0;
    const char* p = text;
    while (*p) {
        const uint16_t cp = decodeUtf8(&p);
        const OsdFontGlyph* g = findGlyph(font, cp);
        if (g) w += g->xadvance;
    }
    return w;
}

void drawGlyph(uint16_t* fb, uint32_t stridePx, const OsdFontAtlas* font,
               const OsdFontGlyph* g, int penX, int baselineY,
               uint8_t r, uint8_t gcol, uint8_t b, uint8_t alpha) {
    if (!font || !g || g->w == 0 || g->h == 0 || alpha == 0)
        return;
    const uint8_t* bmp = font->bitmap + g->offset;
    const int gx0 = penX + g->xoff;
    const int gy0 = baselineY + g->yoff;
    for (int row = 0; row < g->h; ++row) {
        const int py = gy0 + row;
        if (py < 0 || py >= kCanvasH) continue;
        const uint8_t* srcRow = bmp + row * g->w;
        for (int col = 0; col < g->w; ++col) {
            const uint8_t cov = srcRow[col];
            if (cov < 12) continue;
            blendPixel(fb, stridePx, gx0 + col, py, r, gcol, b, mulAlpha(cov, alpha));
        }
    }
}

void drawTextTrunc(uint16_t* fb, uint32_t stridePx, const OsdFontAtlas* font,
                   int x, int baselineY, int maxW, const char* text,
                   uint8_t r, uint8_t gcol, uint8_t b, uint8_t alpha = 255) {
    if (!font || !text || !text[0] || maxW <= 0 || alpha == 0)
        return;
    const int totalW = measureText(font, text);
    const bool needEllipsis = (totalW > maxW);
    const OsdFontGlyph* ell = findGlyph(font, 0x2026u);
    const int ellW = ell ? ell->xadvance : 10;
    const int limit = needEllipsis ? (maxW - ellW) : maxW;

    int penX = x;
    const char* p = text;
    while (*p) {
        const uint16_t cp = decodeUtf8(&p);
        const OsdFontGlyph* g = findGlyph(font, cp);
        if (!g) continue;
        if (penX - x + g->xadvance > limit) {
            if (needEllipsis && ell)
                drawGlyph(fb, stridePx, font, ell, penX, baselineY, r, gcol, b, alpha);
            break;
        }
        drawGlyph(fb, stridePx, font, g, penX, baselineY, r, gcol, b, alpha);
        penX += g->xadvance;
    }
}

void drawTextRight(uint16_t* fb, uint32_t stridePx, const OsdFontAtlas* font,
                   int rightX, int baselineY, const char* text,
                   uint8_t r, uint8_t gcol, uint8_t b, uint8_t alpha = 255) {
    if (!font || !text || !text[0]) return;
    const int w = measureText(font, text);
    drawTextTrunc(fb, stridePx, font, rightX - w, baselineY, w + 4, text, r, gcol, b, alpha);
}

void formatClock(char* out, size_t outSize) {
    std::time_t now = std::time(nullptr);
    std::tm tmBuf{};
    if (localtime_r(&now, &tmBuf) != nullptr && tmBuf.tm_year + 1900 >= 2020) {
        std::snprintf(out, outSize, "%02d:%02d", tmBuf.tm_hour, tmBuf.tm_min);
    } else {
        std::snprintf(out, outSize, "--:--");
    }
}

void renderFrame(uint16_t* buf, uint32_t stridePx,
                 const QuickHomeContext& ctx,
                 int selectedIdx,
                 const char* clockStr,
                 uint8_t batteryPct,
                 bool charging,
                 const char* busyBanner) {
    // Clear transparent background
    for (int y = 0; y < kCanvasH; ++y) {
        std::memset(buf + static_cast<uint32_t>(y) * stridePx, 0, kCanvasW * sizeof(uint16_t));
    }

    const bool dark = ctx.darkTheme;
    // Soft outer halo/shadow
    drawRoundedBox(buf, stridePx, kCardX - 3, kCardY - 2, kCardW + 6, kCardH + 6, 22,
                   0, 0, 0, dark ? 110 : 64, 0, 0, 0, 0, 0);

    // Main floating glass card
    const uint8_t bgR  = dark ? 22 : 244;
    const uint8_t bgG  = dark ? 26 : 247;
    const uint8_t bgB  = dark ? 35 : 252;
    const uint8_t bgA  = dark ? 248 : 250;
    const uint8_t brdR = dark ? 44 : 186;
    const uint8_t brdG = dark ? 175 : 200;
    const uint8_t brdB = dark ? 220 : 218;
    const uint8_t brdA = dark ? 235 : 230;
    drawRoundedBox(buf, stridePx, kCardX, kCardY, kCardW, kCardH, 18,
                   bgR, bgG, bgB, bgA, brdR, brdG, brdB, brdA, 2);

    // Subtle top cyan accent stripe inside header
    fillRect(buf, stridePx, kCardX + 20, kCardY + 3, kCardW - 40, 3,
             16, 195, 240, dark ? 220 : 200);

    const uint8_t titleR = dark ? 255 : 22;
    const uint8_t titleG = dark ? 255 : 28;
    const uint8_t titleB = dark ? 255 : 38;
    const uint8_t subR   = dark ? 168 : 88;
    const uint8_t subG   = dark ? 180 : 98;
    const uint8_t subB   = dark ? 198 : 114;

    // Header: cyan dot + title + clock/battery
    fillCircleAA(buf, stridePx, 32, 34, 7, 16, 196, 240, 255);
    drawTextTrunc(buf, stridePx, &g_osd_font_title, 48, 41, 380,
                  "Full Launcher Mod  \xE2\x80\xA2  HOME Seguro",
                  titleR, titleG, titleB, 255);

    char statusRight[48] = {};
    std::snprintf(statusRight, sizeof(statusRight), "%s  \xE2\x80\xA2  %u%%%s",
                  clockStr, static_cast<unsigned>(batteryPct), charging ? "+" : "");
    drawTextRight(buf, stridePx, &g_osd_font_body, kCanvasW - 26, 39,
                  statusRight, subR, subG, subB, 245);

    // Header separator
    fillRect(buf, stridePx, 24, 58, kCanvasW - 48, 1,
             dark ? 58 : 208, dark ? 68 : 216, dark ? 84 : 228, 220);

    // Paused App Banner
    const uint8_t boxR = dark ? 32 : 230;
    const uint8_t boxG = dark ? 39 : 236;
    const uint8_t boxB = dark ? 52 : 246;
    drawRoundedBox(buf, stridePx, 26, 68, kCanvasW - 52, 56, 12,
                   boxR, boxG, boxB, 245,
                   dark ? 66 : 196, dark ? 78 : 208, dark ? 98 : 224, 210, 1);

    // Green PAUSADA pill
    drawRoundedBox(buf, stridePx, 38, 80, 90, 28, 8,
                   16, 185, 112, 235, 38, 220, 146, 220, 1);
    drawTextTrunc(buf, stridePx, &g_osd_font_body, 50, 99, 74, "PAUSADA",
                  255, 255, 255, 255);

    const char* appLabel = ctx.appName.empty() ? "Aplicación Homebrew / NRO" : ctx.appName.c_str();
    drawTextTrunc(buf, stridePx, &g_osd_font_title, 140, 92, kCanvasW - 180, appLabel,
                  titleR, titleG, titleB, 255);

    char appSub[128] = {};
    const char* modeTag = ctx.isBorrowedHost ? "Modo Homebrew"
                        : (ctx.isHblOverride ? "HBL / NRO (R)" : "Forwarder Homebrew");
    std::snprintf(appSub, sizeof(appSub), "%016lX  \xE2\x80\xA2  %s  \xE2\x80\xA2  microSD protegida",
                  static_cast<unsigned long>(ctx.titleId), modeTag);
    drawTextTrunc(buf, stridePx, &g_osd_font_body, 140, 114, kCanvasW - 180, appSub,
                  subR, subG, subB, 240);

    if (busyBanner && busyBanner[0]) {
        // Busy modal feedback while cleanly closing the suspended app
        drawRoundedBox(buf, stridePx, 38, 178, kCanvasW - 76, 128, 14,
                       dark ? 34 : 232, dark ? 44 : 240, dark ? 60 : 250, 250,
                       16, 195, 240, 235, 2);
        drawTextTrunc(buf, stridePx, &g_osd_font_title, 64, 232, kCanvasW - 128,
                      busyBanner, titleR, titleG, titleB, 255);
        drawTextTrunc(buf, stridePx, &g_osd_font_body, 64, 264, kCanvasW - 128,
                      "Liberando sesiones microSD antes de abrir Full Launcher Mod...",
                      subR, subG, subB, 240);
    } else {
        // 5 interactive menu rows
        for (int i = 0; i < kItemCount; ++i) {
            const int iy = kItemY0 + i * (kItemH + kItemGap);
            const bool sel = (i == selectedIdx);

            uint8_t rBgR = dark ? 34 : 234;
            uint8_t rBgG = dark ? 40 : 239;
            uint8_t rBgB = dark ? 52 : 247;
            uint8_t rBgA = 235;
            uint8_t rBrR = dark ? 58 : 204;
            uint8_t rBrG = dark ? 68 : 212;
            uint8_t rBrB = dark ? 84 : 224;
            uint8_t rBrA = 190;
            uint8_t txtR = dark ? 232 : 30;
            uint8_t txtG = dark ? 238 : 36;
            uint8_t txtB = dark ? 246 : 48;
            uint8_t accR = 16, accG = 190, accB = 236;

            if (i == 1) {
                accR = 238; accG = 122; accB = 56; // Warm orange for Close -> Full Home
            } else if (i == 2) {
                accR = 124; accG = 148; accB = 242; // Soft indigo for Sleep
            } else if (i >= 3) {
                accR = 228; accG = 72; accB = 82; // Red for Reboot/Shutdown
            }

            if (sel) {
                if (i == 0) {
                    rBgR = 14; rBgG = 132; rBgB = 182;
                } else if (i == 1) {
                    rBgR = 196; rBgG = 92; rBgB = 38;
                } else if (i == 2) {
                    rBgR = 76; rBgG = 96; rBgB = 178;
                } else {
                    rBgR = 178; rBgG = 48; rBgB = 58;
                }
                rBgA = 250;
                rBrR = 255; rBrG = 255; rBrB = 255; rBrA = 220;
                txtR = 255; txtG = 255; txtB = 255;
            }

            drawRoundedBox(buf, stridePx, kItemX, iy, kItemW, kItemH, 10,
                           rBgR, rBgG, rBgB, rBgA, rBrR, rBrG, rBrB, rBrA, sel ? 2 : 1);

            // Left accent indicator dot/bar
            fillRect(buf, stridePx, kItemX + 10, iy + 10, 4, kItemH - 20,
                     sel ? 255 : accR, sel ? 255 : accG, sel ? 255 : accB, 255);

            drawTextTrunc(buf, stridePx, &g_osd_font_title, kItemX + 26, iy + 27,
                          kItemW - 165, kItemTitles[i], txtR, txtG, txtB, 255);

            if (kItemBadges[i][0]) {
                const uint8_t bR = sel ? 245 : subR;
                const uint8_t bG = sel ? 248 : subG;
                const uint8_t bB = sel ? 255 : subB;
                drawTextRight(buf, stridePx, &g_osd_font_body, kItemX + kItemW - 14, iy + 25,
                              kItemBadges[i], bR, bG, bB, sel ? 255 : 225);
            }
        }
    }

    // Footer separator + key legend
    fillRect(buf, stridePx, 24, 372, kCanvasW - 48, 1,
             dark ? 54 : 208, dark ? 64 : 216, dark ? 80 : 228, 200);
    drawTextTrunc(buf, stridePx, &g_osd_font_body, 28, 396, kCanvasW - 56,
                  "[A] Aceptar   \xE2\x80\xA2   [HOME]/[B] Reanudar   \xE2\x80\xA2   [X] Cerrar e ir a HOME",
                  subR, subG, subB, 235);
}

QuickHomeAction indexToAction(int idx) {
    switch (idx) {
        case 0: return QuickHomeAction::ResumeApp;
        case 1: return QuickHomeAction::CloseAndOpenFullHome;
        case 2: return QuickHomeAction::Sleep;
        case 3: return QuickHomeAction::Reboot;
        case 4: return QuickHomeAction::Shutdown;
        default: return QuickHomeAction::ResumeApp;
    }
}

void waitFrame(Event* vsyncEvent, bool hasVsync) {
    if (hasVsync) {
        if (R_SUCCEEDED(eventWait(vsyncEvent, 25'000'000ULL)))
            return;
    }
    svcSleepThread(16'666'667ULL);
}

} // namespace

QuickHomeAction QuickHomeOverlay::run(const QuickHomeContext& ctx,
                                      const QuickHomeCallbacks& callbacks,
                                      bool& outPresented) {
    outPresented = false;

    ViDisplay display{};
    ViLayer layer{};
    NWindow win{};
    Framebuffer fb{};
    Event vsyncEvent{};
    bool hasDisplay = false;
    bool hasVsync = false;
    bool hasManagedLayer = false;
    bool hasAppletLayer = false;
    bool hasWindow = false;
    bool hasFb = false;

    auto cleanup = [&]() {
        if (hasFb) {
            framebufferClose(&fb);
            hasFb = false;
        }
        if (hasWindow) {
            nwindowClose(&win);
            hasWindow = false;
        }
        if (hasManagedLayer) {
            viDestroyManagedLayer(&layer);
            __nx_vi_layer_id = 0;
            hasManagedLayer = false;
        } else if (hasAppletLayer) {
            viCloseLayer(&layer);
            __nx_vi_layer_id = 0;
            hasAppletLayer = false;
        }
        if (hasVsync) {
            eventClose(&vsyncEvent);
            hasVsync = false;
        }
        if (hasDisplay) {
            viCloseDisplay(&display);
            hasDisplay = false;
        }
    };

    Result rc = viOpenDefaultDisplay(&display);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[quick-home] viOpenDefaultDisplay FAIL: 0x%X", rc);
        return QuickHomeAction::ResumeApp;
    }
    hasDisplay = true;

    hasVsync = R_SUCCEEDED(viGetDisplayVsyncEvent(&display, &vsyncEvent));

    s32 dispW = 1280;
    s32 dispH = 720;
    if (R_FAILED(viGetDisplayLogicalResolution(&display, &dispW, &dispH)) ||
        dispW < kCanvasW || dispH < kCanvasH) {
        dispW = 1280;
        dispH = 720;
    }

    // In AppletType_SystemApplet (daemon 0100000000001000), libnx viCreateLayer()
    // opens __nx_vi_layer_id with appletGetAppletResourceUserId(). Passing aruid=0
    // to viCreateManagedLayer caused 0x272 (VI InvalidValue / ARUID mismatch).
    const u64 aruid = appletGetAppletResourceUserId();
    __nx_vi_layer_id = 0;
    Result mgdRc = viCreateManagedLayer(&display, static_cast<ViLayerFlags>(0), aruid, &__nx_vi_layer_id);
    if (R_SUCCEEDED(mgdRc)) {
        rc = viCreateLayer(&display, &layer);
        if (R_SUCCEEDED(rc)) {
            hasManagedLayer = true;
        } else {
            switchu::FileLog::log("[quick-home] viCreateLayer(managed aruid=0x%lX lid=%lu) FAIL: 0x%X; trying applet layer",
                                  static_cast<unsigned long>(aruid),
                                  static_cast<unsigned long>(__nx_vi_layer_id), rc);
            layer.layer_id = __nx_vi_layer_id;
            viDestroyManagedLayer(&layer);
            layer = {};
            __nx_vi_layer_id = 0;
        }
    } else {
        switchu::FileLog::log("[quick-home] viCreateManagedLayer(aruid=0x%lX) FAIL: 0x%X; trying applet layer",
                              static_cast<unsigned long>(aruid), mgdRc);
    }

    // Fallback: official qlaunch layer via appletCreateManagedDisplayLayer inside viCreateLayer().
    if (!hasManagedLayer) {
        __nx_vi_layer_id = 0;
        rc = viCreateLayer(&display, &layer);
        if (R_FAILED(rc)) {
            switchu::FileLog::log("[quick-home] viCreateLayer(applet fallback) FAIL: 0x%X", rc);
            cleanup();
            return QuickHomeAction::ResumeApp;
        }
        hasAppletLayer = true;
    }

    viSetLayerScalingMode(&layer, ViScalingMode_FitToLayer);

    s32 layerW = dispW;
    s32 layerH = dispH;
    if (hasManagedLayer) {
        s32 maxZ = 0;
        if (R_SUCCEEDED(viGetZOrderCountMax(&display, &maxZ)) && maxZ > 1) {
            viSetLayerZ(&layer, maxZ - 1);
        } else {
            viSetLayerZ(&layer, 99);
        }

        const ViLayerStack stacks[] = {
            ViLayerStack_Default,
            ViLayerStack_Screenshot,
            ViLayerStack_Recording,
            ViLayerStack_Arbitrary,
            ViLayerStack_LastFrame,
            ViLayerStack_Null,
            ViLayerStack_ApplicationForDebug,
            ViLayerStack_Lcd,
        };
        for (ViLayerStack st : stacks) {
            viAddToLayerStack(&layer, st);
        }

        layerW = (dispW * kCanvasW) / 1280;
        layerH = (dispH * kCanvasH) / 720;
        const float posX = static_cast<float>((dispW - layerW) / 2);
        const float posY = static_cast<float>((dispH - layerH) / 2);
        viSetLayerSize(&layer, layerW, layerH);
        viSetLayerPosition(&layer, posX, posY);
    }

    rc = nwindowCreateFromLayer(&win, &layer);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[quick-home] nwindowCreateFromLayer FAIL: 0x%X", rc);
        cleanup();
        return QuickHomeAction::ResumeApp;
    }
    hasWindow = true;

    rc = framebufferCreate(&fb, &win, kCanvasW, kCanvasH, PIXEL_FORMAT_RGBA_4444, 2);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[quick-home] framebufferCreate(2) FAIL: 0x%X; retrying single buffer", rc);
        rc = framebufferCreate(&fb, &win, kCanvasW, kCanvasH, PIXEL_FORMAT_RGBA_4444, 1);
    }
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[quick-home] framebufferCreate FAIL: 0x%X", rc);
        cleanup();
        return QuickHomeAction::ResumeApp;
    }
    hasFb = true;

    rc = framebufferMakeLinear(&fb);
    if (R_FAILED(rc)) {
        switchu::FileLog::log("[quick-home] framebufferMakeLinear FAIL: 0x%X", rc);
        cleanup();
        return QuickHomeAction::ResumeApp;
    }

    static bool s_inputConfigured = false;
    static PadState s_pad{};
    if (!s_inputConfigured) {
        padConfigureInput(8, HidNpadStyleSet_NpadStandard);
        padInitializeAny(&s_pad);
        hidInitializeTouchScreen();
        s_inputConfigured = true;
    }
    // Drain any pre-existing button edge so holding buttons across HOME doesn't misfire.
    padUpdate(&s_pad);

    int selectedIdx = 0;
    uint8_t batteryPct = ctx.batteryPercent;
    bool charging = ctx.charging;
    char clockStr[16] = {};
    formatClock(clockStr, sizeof(clockStr));

    auto present = [&](const char* busyBanner, bool bothBuffers) {
        const int passes = bothBuffers ? 2 : 1;
        for (int p = 0; p < passes; ++p) {
            u32 strideBytes = 0;
            uint16_t* buf = static_cast<uint16_t*>(framebufferBegin(&fb, &strideBytes));
            if (buf) {
                renderFrame(buf, strideBytes / sizeof(uint16_t),
                            ctx, selectedIdx, clockStr, batteryPct, charging, busyBanner);
                framebufferEnd(&fb);
            }
        }
    };

    // Draw initial crisp frame to both buffers immediately.
    present(nullptr, true);
    outPresented = true;

    switchu::FileLog::log("[quick-home] opened (%s lid=%lu aruid=0x%lX) for 0x%016lX (%s) disp=%dx%d layer=%dx%d",
                          hasManagedLayer ? "managed" : "applet",
                          static_cast<unsigned long>(layer.layer_id),
                          static_cast<unsigned long>(aruid),
                          static_cast<unsigned long>(ctx.titleId),
                          ctx.appName.c_str(),
                          static_cast<int>(dispW), static_cast<int>(dispH),
                          static_cast<int>(layerW), static_cast<int>(layerH));

    // Ignore stray touches/presses during the first 120 ms after HOME.
    const uint64_t openedTick = armGetSystemTick();
    uint64_t lastStatusTick = openedTick;
    bool prevTouched = false;
    s32 touchDownX = 0;
    s32 touchDownY = 0;
    QuickHomeAction result = QuickHomeAction::ResumeApp;

    for (;;) {
        waitFrame(&vsyncEvent, hasVsync);

        // 1. Check if the paused application exited on its own.
        if (callbacks.checkAppFinished && callbacks.checkAppFinished()) {
            result = QuickHomeAction::AppExited;
            break;
        }

        // 2. Pump AM/SAMS events (HOME press resumes app; Sleep/Power exits cleanly).
        const uint64_t nowTick = armGetSystemTick();
        if (callbacks.pumpMessages) {
            bool homePressed = false;
            QuickHomeAction powerAct = QuickHomeAction::ResumeApp;
            callbacks.pumpMessages(homePressed, powerAct);
            if (powerAct == QuickHomeAction::Sleep ||
                powerAct == QuickHomeAction::Reboot ||
                powerAct == QuickHomeAction::Shutdown) {
                result = powerAct;
                break;
            }
            if (homePressed && armTicksToNs(nowTick - openedTick) >= 180'000'000ULL) {
                result = QuickHomeAction::ResumeApp;
                break;
            }
        }

        // 3. Periodic clock & battery refresh (every 2 s, 0 SD I/O).
        bool dirty = false;
        if (armTicksToNs(nowTick - lastStatusTick) >= 2'000'000'000ULL) {
            lastStatusTick = nowTick;
            char newClock[16] = {};
            formatClock(newClock, sizeof(newClock));
            if (std::strcmp(newClock, clockStr) != 0) {
                std::strncpy(clockStr, newClock, sizeof(clockStr) - 1);
                clockStr[sizeof(clockStr) - 1] = '\0';
                dirty = true;
            }
            if (callbacks.queryBattery) {
                uint8_t newPct = batteryPct;
                bool newChg = charging;
                callbacks.queryBattery(newPct, newChg);
                if (newPct != batteryPct || newChg != charging) {
                    batteryPct = newPct;
                    charging = newChg;
                    dirty = true;
                }
            }
        }

        // 4. Gamepad + touchscreen input (after 120 ms debounce).
        padUpdate(&s_pad);
        const bool inputReady = armTicksToNs(nowTick - openedTick) >= 120'000'000ULL;
        if (inputReady) {
            const u64 kDown = padGetButtonsDown(&s_pad);
            if (kDown & HidNpadButton_AnyUp) {
                selectedIdx = (selectedIdx + kItemCount - 1) % kItemCount;
                dirty = true;
            } else if (kDown & HidNpadButton_AnyDown) {
                selectedIdx = (selectedIdx + 1) % kItemCount;
                dirty = true;
            } else if (kDown & HidNpadButton_B) {
                result = QuickHomeAction::ResumeApp;
                break;
            } else if (kDown & HidNpadButton_X) {
                result = QuickHomeAction::CloseAndOpenFullHome;
                break;
            } else if (kDown & HidNpadButton_Y) {
                result = QuickHomeAction::Sleep;
                break;
            } else if (kDown & HidNpadButton_A) {
                result = indexToAction(selectedIdx);
                break;
            }

            // Touchscreen tap support (handheld logical 1280x720 coordinates).
            auto mapTouchToCanvas = [&](s32 tx, s32 ty, int& outCx, int& outCy) {
                if (hasManagedLayer) {
                    outCx = tx - ((1280 - kCanvasW) / 2);
                    outCy = ty - ((720 - kCanvasH) / 2);
                } else {
                    outCx = (tx * kCanvasW) / 1280;
                    outCy = (ty * kCanvasH) / 720;
                }
            };
            HidTouchScreenState touch{};
            if (hidGetTouchScreenStates(&touch, 1) > 0 && touch.count > 0) {
                const s32 tx = static_cast<s32>(touch.touches[0].x);
                const s32 ty = static_cast<s32>(touch.touches[0].y);
                touchDownX = tx;
                touchDownY = ty;
                prevTouched = true;
                int cx = 0, cy = 0;
                mapTouchToCanvas(tx, ty, cx, cy);
                if (cx >= kItemX && cx <= kItemX + kItemW) {
                    for (int i = 0; i < kItemCount; ++i) {
                        const int iy = kItemY0 + i * (kItemH + kItemGap);
                        if (cy >= iy && cy < iy + kItemH) {
                            if (selectedIdx != i) {
                                selectedIdx = i;
                                dirty = true;
                            }
                            break;
                        }
                    }
                }
            } else if (prevTouched) {
                prevTouched = false;
                int cx = 0, cy = 0;
                mapTouchToCanvas(touchDownX, touchDownY, cx, cy);
                if (cx >= kItemX && cx <= kItemX + kItemW) {
                    int tapped = -1;
                    for (int i = 0; i < kItemCount; ++i) {
                        const int iy = kItemY0 + i * (kItemH + kItemGap);
                        if (cy >= iy && cy < iy + kItemH) {
                            tapped = i;
                            break;
                        }
                    }
                    if (tapped >= 0) {
                        result = indexToAction(tapped);
                        break;
                    }
                }
            }
        }

        if (dirty) {
            present(nullptr, false);
        }
    }

    if (result == QuickHomeAction::CloseAndOpenFullHome && callbacks.performAppClose) {
        present("Cerrando aplicación de forma segura...", true);
        callbacks.performAppClose();
    }

    cleanup();
    switchu::FileLog::log("[quick-home] closed action=%d", static_cast<int>(result));
    return result;
}

} // namespace switchu::daemon
