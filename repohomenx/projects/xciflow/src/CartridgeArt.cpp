#include "CartridgeArt.hpp"
#include "BoxArtDownloader.hpp"
#include <nxui/core/ImageDecode.hpp>
#include <switchu/control_cache.hpp>
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <strings.h>

namespace xciflow {
namespace {

inline std::uint8_t clampU8(int v) {
    return static_cast<std::uint8_t>(std::clamp(v, 0, 255));
}

inline void blendPixel(std::uint8_t* dst, std::uint8_t sr, std::uint8_t sg,
                       std::uint8_t sb, std::uint8_t sa) {
    if (sa == 0) return;
    if (sa == 255) {
        dst[0] = sr;
        dst[1] = sg;
        dst[2] = sb;
        dst[3] = 255;
        return;
    }
    const int a = sa;
    const int inv = 255 - a;
    const int outA = a + (dst[3] * inv + 127) / 255;
    if (outA <= 0) return;
    dst[0] = clampU8((sr * a + dst[0] * inv + 127) / 255);
    dst[1] = clampU8((sg * a + dst[1] * inv + 127) / 255);
    dst[2] = clampU8((sb * a + dst[2] * inv + 127) / 255);
    dst[3] = clampU8(outA);
}

inline float sdRoundedBox(float px, float py, float hx, float hy, float r) {
    const float rr = std::min(r, std::min(hx, hy));
    const float qx = std::abs(px) - (hx - rr);
    const float qy = std::abs(py) - (hy - rr);
    const float ox = std::max(qx, 0.f);
    const float oy = std::max(qy, 0.f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - rr;
}

void fillRoundedRect(std::uint8_t* buf, int W, int H,
                     float x, float y, float w, float h, float r,
                     std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const float cx = x + w * 0.5f;
    const float cy = y + h * 0.5f;
    const float hx = w * 0.5f;
    const float hy = h * 0.5f;
    const int x0 = std::max(0, static_cast<int>(std::floor(x - 1.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(y - 1.f)));
    const int x1 = std::min(W - 1, static_cast<int>(std::ceil(x + w + 1.f)));
    const int y1 = std::min(H - 1, static_cast<int>(std::ceil(y + h + 1.f)));
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float d = sdRoundedBox(px + 0.5f - cx, py + 0.5f - cy, hx, hy, r);
            if (d > 0.75f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            const std::uint8_t a = static_cast<std::uint8_t>(std::lround(ca * cov));
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4, cr, cg, cb, a);
        }
    }
}

void strokeRoundedRect(std::uint8_t* buf, int W, int H,
                       float x, float y, float w, float h, float r, float thick,
                       std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const float cx = x + w * 0.5f;
    const float cy = y + h * 0.5f;
    const float hx = w * 0.5f;
    const float hy = h * 0.5f;
    const float halfT = thick * 0.5f;
    const int x0 = std::max(0, static_cast<int>(std::floor(x - 2.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(y - 2.f)));
    const int x1 = std::min(W - 1, static_cast<int>(std::ceil(x + w + 2.f)));
    const int y1 = std::min(H - 1, static_cast<int>(std::ceil(y + h + 2.f)));
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float d = sdRoundedBox(px + 0.5f - cx, py + 0.5f - cy, hx, hy, r);
            const float sd = std::abs(d + halfT) - halfT;
            if (sd > 0.75f) continue;
            const float cov = std::clamp(0.5f - sd, 0.f, 1.f);
            const std::uint8_t a = static_cast<std::uint8_t>(std::lround(ca * cov));
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4, cr, cg, cb, a);
        }
    }
}

void fillCircle(std::uint8_t* buf, int W, int H, float cx, float cy, float r,
                std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - r - 1.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - r - 1.f)));
    const int x1 = std::min(W - 1, static_cast<int>(std::ceil(cx + r + 1.f)));
    const int y1 = std::min(H - 1, static_cast<int>(std::ceil(cy + r + 1.f)));
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float dx = px + 0.5f - cx;
            const float dy = py + 0.5f - cy;
            const float d = std::sqrt(dx * dx + dy * dy) - r;
            if (d > 0.75f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4,
                       cr, cg, cb, static_cast<std::uint8_t>(std::lround(ca * cov)));
        }
    }
}

void drawLineCapsule(std::uint8_t* buf, int W, int H,
                     float x0, float y0, float x1, float y1, float radius,
                     std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const float dx = x1 - x0;
    const float dy = y1 - y0;
    const float lenSq = dx * dx + dy * dy;
    const int minX = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - radius - 1.f)));
    const int maxX = std::min(W - 1, static_cast<int>(std::ceil(std::max(x0, x1) + radius + 1.f)));
    const int minY = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - radius - 1.f)));
    const int maxY = std::min(H - 1, static_cast<int>(std::ceil(std::max(y0, y1) + radius + 1.f)));
    for (int py = minY; py <= maxY; ++py) {
        for (int px = minX; px <= maxX; ++px) {
            const float cx = px + 0.5f;
            const float cy = py + 0.5f;
            const float t = (lenSq > 1e-6f)
                ? std::clamp(((cx - x0) * dx + (cy - y0) * dy) / lenSq, 0.f, 1.f)
                : 0.f;
            const float qx = cx - (x0 + dx * t);
            const float qy = cy - (y0 + dy * t);
            const float d = std::sqrt(qx * qx + qy * qy) - radius;
            if (d > 0.75f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4,
                       cr, cg, cb, static_cast<std::uint8_t>(std::lround(ca * cov)));
        }
    }
}

void fillTriangle(std::uint8_t* buf, int W, int H,
                  float x0, float y0, float x1, float y1, float x2, float y2,
                  std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const int minX = std::max(0, static_cast<int>(std::floor(std::min({x0, x1, x2}) - 1.f)));
    const int maxX = std::min(W - 1, static_cast<int>(std::ceil(std::max({x0, x1, x2}) + 1.f)));
    const int minY = std::max(0, static_cast<int>(std::floor(std::min({y0, y1, y2}) - 1.f)));
    const int maxY = std::min(H - 1, static_cast<int>(std::ceil(std::max({y0, y1, y2}) + 1.f)));
    auto edgeDist = [](float ax, float ay, float bx, float by, float px, float py) -> float {
        const float ex = bx - ax;
        const float ey = by - ay;
        const float len = std::sqrt(ex * ex + ey * ey);
        if (len < 1e-6f) return 0.f;
        return ((px - ax) * ey - (py - ay) * ex) / len;
    };
    const float sign = (edgeDist(x0, y0, x1, y1, x2, y2) >= 0.f) ? 1.f : -1.f;
    for (int py = minY; py <= maxY; ++py) {
        for (int px = minX; px <= maxX; ++px) {
            const float cx = px + 0.5f;
            const float cy = py + 0.5f;
            const float d0 = sign * edgeDist(x0, y0, x1, y1, cx, cy);
            const float d1 = sign * edgeDist(x1, y1, x2, y2, cx, cy);
            const float d2 = sign * edgeDist(x2, y2, x0, y0, cx, cy);
            const float sd = -std::min({d0, d1, d2});
            if (sd > 0.75f) continue;
            const float cov = std::clamp(0.5f - sd, 0.f, 1.f);
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4,
                       cr, cg, cb, static_cast<std::uint8_t>(std::lround(ca * cov)));
        }
    }
}

void drawStorageBadge(std::uint8_t* buf, int W, int H, float bx, float by, bool isUsb) {
    constexpr float bw = 26.f;
    constexpr float bh = 24.f;
    constexpr float br = 7.f;

    fillRoundedRect(buf, W, H, bx, by, bw, bh, br, 14, 18, 28, 220);
    strokeRoundedRect(buf, W, H, bx, by, bw, bh, br, 1.2f,
                      isUsb ? 80 : 195, isUsb ? 205 : 215, isUsb ? 255 : 230, 215);

    const float cx = bx + bw * 0.5f;
    const float cy = by + bh * 0.5f;

    if (isUsb) {
        // Minimalist USB trident icon (cyan-white)
        const std::uint8_t r = 130, g = 226, b = 255, a = 255;
        fillCircle(buf, W, H, cx, cy + 5.6f, 2.0f, r, g, b, a);
        drawLineCapsule(buf, W, H, cx, cy + 4.8f, cx, cy - 4.6f, 0.85f, r, g, b, a);
        fillTriangle(buf, W, H, cx, cy - 8.2f, cx - 2.6f, cy - 4.2f, cx + 2.6f, cy - 4.2f, r, g, b, a);
        // Left branch + circle
        drawLineCapsule(buf, W, H, cx, cy + 2.2f, cx - 4.2f, cy - 0.5f, 0.75f, r, g, b, a);
        drawLineCapsule(buf, W, H, cx - 4.2f, cy - 0.5f, cx - 4.2f, cy - 3.0f, 0.75f, r, g, b, a);
        fillCircle(buf, W, H, cx - 4.2f, cy - 3.6f, 1.45f, r, g, b, a);
        // Right branch + square
        drawLineCapsule(buf, W, H, cx, cy + 0.9f, cx + 4.2f, cy - 1.8f, 0.75f, r, g, b, a);
        drawLineCapsule(buf, W, H, cx + 4.2f, cy - 1.8f, cx + 4.2f, cy - 4.0f, 0.75f, r, g, b, a);
        fillRoundedRect(buf, W, H, cx + 2.8f, cy - 6.0f, 2.8f, 2.8f, 0.5f, r, g, b, a);
    } else {
        // Minimalist microSD card icon (clean white)
        constexpr float mw = 11.f;
        constexpr float mh = 14.f;
        const float x0 = cx - mw * 0.5f;
        const float y0 = cy - mh * 0.5f;
        fillRoundedRect(buf, W, H, x0, y0, mw, mh, 1.8f, 240, 246, 255, 255);
        // Top-right clipped corner cutout
        fillTriangle(buf, W, H, x0 + mw - 3.6f, y0 - 0.4f, x0 + mw + 0.4f, y0 - 0.4f,
                     x0 + mw + 0.4f, y0 + 3.6f, 14, 18, 28, 255);
        // Right-edge side notch cutout
        fillRoundedRect(buf, W, H, x0 + mw - 1.6f, y0 + 6.2f, 2.0f, 2.4f, 0.4f, 14, 18, 28, 255);
        // Three tiny top contact slits
        for (int i = 0; i < 3; ++i) {
            fillRoundedRect(buf, W, H, x0 + 1.8f + i * 2.1f, y0 + 1.7f, 1.1f, 3.2f, 0.3f, 14, 18, 28, 255);
        }
    }
}

void rgbToHsv(float r, float g, float b, float& hDeg, float& s, float& v) {
    const float maxC = std::max({r, g, b});
    const float minC = std::min({r, g, b});
    const float delta = maxC - minC;
    v = maxC;
    s = (maxC > 1e-5f) ? (delta / maxC) : 0.f;
    if (delta < 1e-5f) {
        hDeg = 0.f;
        return;
    }
    if (maxC == r) {
        hDeg = 60.f * std::fmod((g - b) / delta, 6.f);
    } else if (maxC == g) {
        hDeg = 60.f * ((b - r) / delta + 2.f);
    } else {
        hDeg = 60.f * ((r - g) / delta + 4.f);
    }
    if (hDeg < 0.f) hDeg += 360.f;
}

nxui::Color hsvToColor(float hDeg, float s, float v) {
    const float c = v * s;
    const float hh = std::fmod(std::max(0.f, hDeg), 360.f) / 60.f;
    const float x = c * (1.f - std::abs(std::fmod(hh, 2.f) - 1.f));
    const float m = v - c;
    float r = 0.f, g = 0.f, b = 0.f;
    if (hh < 1.f)      { r = c; g = x; }
    else if (hh < 2.f) { r = x; g = c; }
    else if (hh < 3.f) { g = c; b = x; }
    else if (hh < 4.f) { g = x; b = c; }
    else if (hh < 5.f) { r = x; b = c; }
    else               { r = c; b = x; }
    return nxui::Color(r + m, g + m, b + m, 1.f);
}

nxui::Color extractDominantAccentColor(const std::uint8_t* rgba, int w, int h) {
    const nxui::Color fallback(0.18f, 0.58f, 0.90f, 1.f);
    if (!rgba || w <= 0 || h <= 0) return fallback;

    constexpr int kBins = 24;
    double binWeight[kBins]{};
    double binR[kBins]{};
    double binG[kBins]{};
    double binB[kBins]{};
    double totalWeight = 0.0;

    const int step = std::max(1, std::min(w, h) / 64);
    for (int py = 0; py < h; py += step) {
        for (int px = 0; px < w; px += step) {
            const std::uint8_t* p = rgba + (static_cast<std::size_t>(py) * w + px) * 4;
            if (p[3] < 128) continue;
            const float r = static_cast<float>(p[0]) / 255.f;
            const float g = static_cast<float>(p[1]) / 255.f;
            const float b = static_cast<float>(p[2]) / 255.f;
            float hue = 0.f, sat = 0.f, val = 0.f;
            rgbToHsv(r, g, b, hue, sat, val);

            const float lumWeight = (val > 0.14f && val < 0.96f) ? 1.0f : 0.25f;
            const float wgt = (sat * sat + 0.06f) * lumWeight;
            const int bin = std::clamp(static_cast<int>(hue / 15.f), 0, kBins - 1);
            binWeight[bin] += wgt;
            binR[bin] += r * wgt;
            binG[bin] += g * wgt;
            binB[bin] += b * wgt;
            totalWeight += wgt;
        }
    }

    if (totalWeight < 1e-4) return fallback;

    int bestBin = 0;
    for (int i = 1; i < kBins; ++i) {
        if (binWeight[i] > binWeight[bestBin]) bestBin = i;
    }

    const int prevBin = (bestBin - 1 + kBins) % kBins;
    const int nextBin = (bestBin + 1) % kBins;
    const double sumW = binWeight[prevBin] * 0.55 + binWeight[bestBin] + binWeight[nextBin] * 0.55;
    if (sumW < 1e-5) return fallback;

    const float avgR = static_cast<float>((binR[prevBin] * 0.55 + binR[bestBin] + binR[nextBin] * 0.55) / sumW);
    const float avgG = static_cast<float>((binG[prevBin] * 0.55 + binG[bestBin] + binG[nextBin] * 0.55) / sumW);
    const float avgB = static_cast<float>((binB[prevBin] * 0.55 + binB[bestBin] + binB[nextBin] * 0.55) / sumW);

    float outH = 0.f, outS = 0.f, outV = 0.f;
    rgbToHsv(avgR, avgG, avgB, outH, outS, outV);
    if (outS < 0.06f) return fallback;
    outS = std::clamp(std::max(outS, 0.58f), 0.f, 0.95f);
    outV = std::clamp(std::max(outV, 0.78f), 0.78f, 0.98f);
    return hsvToColor(outH, outS, outV);
}

// Draws the iconic Nintendo Switch twin Joy-Con mark in white on the red header.
void drawSwitchLogo(std::uint8_t* buf, int W, int H, float x, float y, float size) {
    const float halfW = size * 0.44f;
    const float gap = size * 0.10f;
    const float rad = size * 0.22f;
    const float leftX = x;
    const float rightX = x + halfW + gap;

    // Left Joy-Con: white outline with red interior + white top stick
    fillRoundedRect(buf, W, H, leftX, y, halfW, size, rad, 255, 255, 255, 255);
    fillRoundedRect(buf, W, H, leftX + size * 0.10f, y + size * 0.10f,
                    halfW - size * 0.20f, size - size * 0.20f, rad * 0.55f, 224, 16, 28, 255);
    fillCircle(buf, W, H, leftX + halfW * 0.50f, y + size * 0.34f, size * 0.10f, 255, 255, 255, 255);

    // Right Joy-Con: solid white body + red bottom stick
    fillRoundedRect(buf, W, H, rightX, y, halfW, size, rad, 255, 255, 255, 255);
    fillCircle(buf, W, H, rightX + halfW * 0.50f, y + size * 0.62f, size * 0.11f, 224, 16, 28, 255);
}

// Blits UTF-8 text using an exclusive worker TTF_Font* into an RGBA buffer.
void drawTextRgba(std::uint8_t* buf, int W, int H, TTF_Font* font,
                  const std::string& text, float centerX, float centerY,
                  std::uint8_t r, std::uint8_t g, std::uint8_t b, std::uint8_t a = 255,
                  bool leftAlign = false) {
    if (!font || text.empty()) return;
    SDL_Color col{r, g, b, a};
    SDL_Surface* raw = TTF_RenderUTF8_Blended(font, text.c_str(), col);
    if (!raw) return;
    SDL_Surface* surf = SDL_ConvertSurfaceFormat(raw, SDL_PIXELFORMAT_RGBA32, 0);
    SDL_FreeSurface(raw);
    if (!surf) return;

    const int sw = surf->w;
    const int sh = surf->h;
    const int dstX0 = leftAlign ? static_cast<int>(std::lround(centerX))
                                : static_cast<int>(std::lround(centerX - sw * 0.5f));
    const int dstY0 = static_cast<int>(std::lround(centerY - sh * 0.5f));
    const auto* srcBytes = static_cast<const std::uint8_t*>(surf->pixels);

    for (int sy = 0; sy < sh; ++sy) {
        const int dy = dstY0 + sy;
        if (dy < 0 || dy >= H) continue;
        const std::uint8_t* row = srcBytes + sy * surf->pitch;
        for (int sx = 0; sx < sw; ++sx) {
            const int dx = dstX0 + sx;
            if (dx < 0 || dx >= W) continue;
            const std::uint8_t sa = static_cast<std::uint8_t>((row[sx * 4 + 3] * a) / 255);
            if (sa == 0) continue;
            blendPixel(buf + (static_cast<std::size_t>(dy) * W + dx) * 4,
                       row[sx * 4 + 0], row[sx * 4 + 1], row[sx * 4 + 2], sa);
        }
    }
    SDL_FreeSurface(surf);
}

// Bilinear blit of an RGBA source image into destination rect with rounded mask clipping.
void blitScaledRounded(std::uint8_t* dst, int dstW, int dstH,
                       const std::uint8_t* src, int srcW, int srcH,
                       float rx, float ry, float rw, float rh,
                       float clipX, float clipY, float clipW, float clipH, float clipR) {
    if (!src || srcW <= 0 || srcH <= 0) return;
    const float ccx = clipX + clipW * 0.5f;
    const float ccy = clipY + clipH * 0.5f;
    const float chx = clipW * 0.5f;
    const float chy = clipH * 0.5f;

    const int x0 = std::max(0, static_cast<int>(std::floor(rx)));
    const int y0 = std::max(0, static_cast<int>(std::floor(ry)));
    const int x1 = std::min(dstW - 1, static_cast<int>(std::ceil(rx + rw)));
    const int y1 = std::min(dstH - 1, static_cast<int>(std::ceil(ry + rh)));

    for (int py = y0; py <= y1; ++py) {
        const float v = (py + 0.5f - ry) / rh;
        if (v < 0.f || v > 1.f) continue;
        const float sy = std::clamp(v * (srcH - 1), 0.f, static_cast<float>(srcH - 1));
        const int iy0 = static_cast<int>(sy);
        const int iy1 = std::min(srcH - 1, iy0 + 1);
        const float fy = sy - iy0;

        for (int px = x0; px <= x1; ++px) {
            const float u = (px + 0.5f - rx) / rw;
            if (u < 0.f || u > 1.f) continue;

            const float d = sdRoundedBox(px + 0.5f - ccx, py + 0.5f - ccy, chx, chy, clipR);
            if (d > 0.75f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);

            const float sx = std::clamp(u * (srcW - 1), 0.f, static_cast<float>(srcW - 1));
            const int ix0 = static_cast<int>(sx);
            const int ix1 = std::min(srcW - 1, ix0 + 1);
            const float fx = sx - ix0;

            const std::uint8_t* p00 = src + (static_cast<std::size_t>(iy0) * srcW + ix0) * 4;
            const std::uint8_t* p10 = src + (static_cast<std::size_t>(iy0) * srcW + ix1) * 4;
            const std::uint8_t* p01 = src + (static_cast<std::size_t>(iy1) * srcW + ix0) * 4;
            const std::uint8_t* p11 = src + (static_cast<std::size_t>(iy1) * srcW + ix1) * 4;

            auto sample = [&](int c) -> std::uint8_t {
                const float top = p00[c] * (1.f - fx) + p10[c] * fx;
                const float bot = p01[c] * (1.f - fx) + p11[c] * fx;
                return clampU8(static_cast<int>(std::lround(top * (1.f - fy) + bot * fy)));
            };

            const std::uint8_t sr = sample(0);
            const std::uint8_t sg = sample(1);
            const std::uint8_t sb = sample(2);
            const std::uint8_t sa = static_cast<std::uint8_t>(std::lround(sample(3) * cov));
            blendPixel(dst + (static_cast<std::size_t>(py) * dstW + px) * 4, sr, sg, sb, sa);
        }
    }
}

std::string buildCartCode(const cards::Game& g) {
    if (!g.xciCartCode.empty()) return g.xciCartCode;
    char buf[32]{};
    const std::uint32_t mid = static_cast<std::uint32_t>((g.xciTitleId >> 12) & 0xFFFFu);
    std::snprintf(buf, sizeof(buf), "LA-H-%04X-0000", mid ? mid : static_cast<std::uint32_t>(g.id & 0xFFFFu));
    return buf;
}

std::vector<std::uint8_t> bakeCartridgeTexture(const cards::Game& g,
                                               const std::vector<std::uint8_t>& coverRgba,
                                               int coverW, int coverH,
                                               TTF_Font* fontSmall,
                                               TTF_Font* fontSwitch,
                                               TTF_Font* fontCode,
                                               TTF_Font* fontFallback) {
    constexpr int W = CartridgeArtCache::kCartW;
    constexpr int H = CartridgeArtCache::kCartH;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(W) * H * 4, 0);

    // 1. Physical cartridge dark matte shell
    fillRoundedRect(out.data(), W, H, 2.f, 2.f, W - 4.f, H - 4.f, 24.f, 30, 32, 37, 255);
    // Subtle vertical lighting gradient across plastic shell
    for (int py = 4; py < H - 4; ++py) {
        const float t = static_cast<float>(py) / static_cast<float>(H);
        const int delta = static_cast<int>(std::lround((0.5f - t) * 14.f));
        for (int px = 4; px < W - 4; ++px) {
            std::uint8_t* p = out.data() + (static_cast<std::size_t>(py) * W + px) * 4;
            if (p[3] < 200) continue;
            p[0] = clampU8(p[0] + delta);
            p[1] = clampU8(p[1] + delta);
            p[2] = clampU8(p[2] + delta);
        }
    }
    strokeRoundedRect(out.data(), W, H, 2.5f, 2.5f, W - 5.f, H - 5.f, 23.f, 2.0f, 68, 73, 84, 200);

    // Subtle molded top ridge
    fillRoundedRect(out.data(), W, H, 26.f, 9.f, W - 52.f, 6.f, 3.f, 22, 24, 28, 255);

    // 2. Inner recessed label well (matches Nintendo Switch cartridge proportions)
    constexpr float lblX = 18.f;
    constexpr float lblY = 24.f;
    constexpr float lblW = W - 36.f;  // 284
    constexpr float lblH = 374.f;
    constexpr float lblR = 14.f;
    fillRoundedRect(out.data(), W, H, lblX - 2.f, lblY - 2.f, lblW + 4.f, lblH + 4.f, lblR + 2.f, 14, 15, 18, 255);
    fillRoundedRect(out.data(), W, H, lblX, lblY, lblW, lblH, lblR, 18, 20, 24, 255);

    // 3. Red Nintendo Switch header band (top 82 px of label)
    constexpr float headerH = 82.f;
    for (int py = static_cast<int>(lblY); py < static_cast<int>(lblY + headerH); ++py) {
        for (int px = static_cast<int>(lblX); px < static_cast<int>(lblX + lblW); ++px) {
            const float d = sdRoundedBox(px + 0.5f - (lblX + lblW * 0.5f),
                                         py + 0.5f - (lblY + lblH * 0.5f),
                                         lblW * 0.5f, lblH * 0.5f, lblR);
            if (d > 0.75f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(out.data() + (static_cast<std::size_t>(py) * W + px) * 4,
                       228, 12, 24, static_cast<std::uint8_t>(std::lround(255.f * cov)));
        }
    }
    drawSwitchLogo(out.data(), W, H, lblX + 34.f, lblY + 17.f, 46.f);
    drawTextRgba(out.data(), W, H, fontSmall, "N I N T E N D O", lblX + 94.f, lblY + 28.f, 255, 255, 255, 245, true);
    drawTextRgba(out.data(), W, H, fontSwitch, "SWITCH", lblX + 92.f, lblY + 54.f, 255, 255, 255, 255, true);

    // Minimalist microSD / USB icon badge on bottom-right of red header (leaves top-right clear for Nextendo badge)
    drawStorageBadge(out.data(), W, H, lblX + lblW - 32.f, lblY + headerH - 29.f, g.xciIsUsb);

    // 4. Central game artwork area (square-ish 284x256 under red band)
    constexpr float artY = lblY + headerH;
    constexpr float codeBarH = 36.f;
    constexpr float artH = lblH - headerH - codeBarH; // 256 px exact!
    if (!coverRgba.empty() && coverW > 0 && coverH > 0) {
        // Fill width 284, crop/fit vertically cleanly (256x256 cover -> slightly zoomed to fill 284x256)
        const float scale = std::max(lblW / static_cast<float>(coverW), artH / static_cast<float>(coverH));
        const float drawW = coverW * scale;
        const float drawH = coverH * scale;
        const float drawX = lblX + (lblW - drawW) * 0.5f;
        const float drawY = artY + (artH - drawH) * 0.5f;
        blitScaledRounded(out.data(), W, H, coverRgba.data(), coverW, coverH,
                          drawX, drawY, drawW, drawH,
                          lblX, artY, lblW, artH, 0.f);
    } else {
        // Clean dark gradient fallback with title text
        for (int py = static_cast<int>(artY); py < static_cast<int>(artY + artH); ++py) {
            const float t = (py - artY) / artH;
            const std::uint8_t r = clampU8(static_cast<int>(26 + 18 * (1.f - t)));
            const std::uint8_t gg = clampU8(static_cast<int>(34 + 28 * (1.f - t)));
            const std::uint8_t b = clampU8(static_cast<int>(54 + 44 * (1.f - t)));
            for (int px = static_cast<int>(lblX); px < static_cast<int>(lblX + lblW); ++px) {
                std::uint8_t* p = out.data() + (static_cast<std::size_t>(py) * W + px) * 4;
                p[0] = r; p[1] = gg; p[2] = b; p[3] = 255;
            }
        }
        std::string label = g.name.empty() ? "Nintendo Switch" : g.name;
        if (label.size() > 22) label = label.substr(0, 20) + "..";
        drawTextRgba(out.data(), W, H, fontFallback, label, lblX + lblW * 0.5f, artY + artH * 0.5f, 235, 240, 250, 240);
    }

    // 5. Bottom black strip with cartridge code (LA-H-XXXX-0000)
    constexpr float codeY = artY + artH;
    for (int py = static_cast<int>(codeY); py < static_cast<int>(lblY + lblH); ++py) {
        for (int px = static_cast<int>(lblX); px < static_cast<int>(lblX + lblW); ++px) {
            const float d = sdRoundedBox(px + 0.5f - (lblX + lblW * 0.5f),
                                         py + 0.5f - (lblY + lblH * 0.5f),
                                         lblW * 0.5f, lblH * 0.5f, lblR);
            if (d > 0.75f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(out.data() + (static_cast<std::size_t>(py) * W + px) * 4,
                       14, 15, 18, static_cast<std::uint8_t>(std::lround(255.f * cov)));
        }
    }
    drawTextRgba(out.data(), W, H, fontCode, buildCartCode(g),
                 lblX + lblW * 0.5f, codeY + codeBarH * 0.5f, 236, 240, 246, 245);

    // 6. Molded inverted triangle indicator at bottom center of cartridge shell
    const float triTopY = lblY + lblH + 14.f;
    const float triH = 22.f;
    const float triHalfW = 24.f;
    const float triCx = W * 0.5f;
    for (int py = static_cast<int>(triTopY); py <= static_cast<int>(triTopY + triH); ++py) {
        const float frac = std::clamp((py - triTopY) / triH, 0.f, 1.f);
        const float halfSpan = triHalfW * (1.f - frac);
        const int x0 = std::max(0, static_cast<int>(std::floor(triCx - halfSpan)));
        const int x1 = std::min(W - 1, static_cast<int>(std::ceil(triCx + halfSpan)));
        for (int px = x0; px <= x1; ++px) {
            blendPixel(out.data() + (static_cast<std::size_t>(py) * W + px) * 4, 15, 16, 19, 220);
        }
    }

    return out;
}

// Composes an official Nintendo Switch retail box case (280x454, ~105:170 physical ratio)
// with a crisp frosted translucent polycarbonate shell, full-bleed cover sleeve, and the
// iconic small top-left red Nintendo Switch square logo when synthesizing from square icons.
std::vector<std::uint8_t> bakeBoxCaseTexture(const cards::Game& g,
                                             const std::vector<std::uint8_t>& coverRgba,
                                             int coverW, int coverH,
                                             bool isVerticalBoxArt,
                                             const nxui::Color& accent,
                                             TTF_Font* fontSmall,
                                             TTF_Font* /*fontSwitch*/,
                                             TTF_Font* fontCode,
                                             TTF_Font* fontFallback) {
    constexpr int W = CartridgeArtCache::kBoxW;
    constexpr int H = CartridgeArtCache::kBoxH;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(W) * H * 4, 0);

    // 1. Frosted clear-white translucent polycarbonate outer shell (official retail Switch case)
    fillRoundedRect(out.data(), W, H, 1.0f, 1.0f, W - 2.f, H - 2.f, 15.f, 214, 222, 234, 240);
    // Subtle vertical specular gradient across the clear plastic rim
    for (int py = 2; py < H - 2; ++py) {
        const float vt = static_cast<float>(py) / static_cast<float>(H);
        const int delta = static_cast<int>(std::lround((0.40f - vt) * 24.f));
        for (int px = 2; px < W - 2; ++px) {
            std::uint8_t* p = out.data() + (static_cast<std::size_t>(py) * W + px) * 4;
            if (p[3] < 160) continue;
            p[0] = clampU8(p[0] + delta);
            p[1] = clampU8(p[1] + delta);
            p[2] = clampU8(p[2] + delta + 3);
        }
    }
    // Crisp inner clear-plastic bevel recess around the printed paper insert
    fillRoundedRect(out.data(), W, H, 7.5f, 7.5f, W - 15.f, H - 15.f, 9.5f, 148, 158, 174, 230);

    // 2. Printed paper cover sleeve area
    constexpr float artX = 9.f;
    constexpr float artY = 9.f;
    constexpr float artW = W - 18.f;  // 262
    constexpr float artH = H - 18.f;  // 436
    constexpr float artR = 7.5f;

    if (isVerticalBoxArt && !coverRgba.empty() && coverW > 0 && coverH > 0) {
        const float scale = std::max(artW / static_cast<float>(coverW), artH / static_cast<float>(coverH));
        const float drawW = coverW * scale;
        const float drawH = coverH * scale;
        const float drawX = artX + (artW - drawW) * 0.5f;
        const float drawY = artY + (artH - drawH) * 0.5f;
        blitScaledRounded(out.data(), W, H, coverRgba.data(), coverW, coverH,
                          drawX, drawY, drawW, drawH,
                          artX, artY, artW, artH, artR);
    } else if (!coverRgba.empty() && coverW > 0 && coverH > 0) {
        // Synthesize a full-bleed retail Switch cover from square icon/cover art:
        //   - Full-height zoomed & softly darkened backdrop derived from the game's real artwork
        //   - Sharp full-width hero cover seamlessly blended across the vertical middle
        //   - Iconic small top-left red Nintendo Switch square corner logo
        const float bgScale = std::max(artW / static_cast<float>(coverW), artH / static_cast<float>(coverH)) * 1.08f;
        const float bgW = coverW * bgScale;
        const float bgH = coverH * bgScale;
        blitScaledRounded(out.data(), W, H, coverRgba.data(), coverW, coverH,
                          artX + (artW - bgW) * 0.5f, artY + (artH - bgH) * 0.5f, bgW, bgH,
                          artX, artY, artW, artH, artR);

        // Soft top/bottom vignette over the stretched background so the full-width artwork pops cleanly
        for (int py = static_cast<int>(artY); py < static_cast<int>(artY + artH); ++py) {
            const float vt = static_cast<float>(py - artY) / artH;
            const float edgeDark = (vt < 0.22f)
                ? (0.48f * (1.f - vt / 0.22f))
                : ((vt > 0.72f) ? (0.64f * ((vt - 0.72f) / 0.28f)) : 0.14f);
            const std::uint8_t darkA = static_cast<std::uint8_t>(std::lround(edgeDark * 255.f));
            for (int px = static_cast<int>(artX); px < static_cast<int>(artX + artW); ++px) {
                const float d = sdRoundedBox(px + 0.5f - (artX + artW * 0.5f),
                                             py + 0.5f - (artY + artH * 0.5f),
                                             artW * 0.5f, artH * 0.5f, artR);
                if (d > 0.5f) continue;
                blendPixel(out.data() + (static_cast<std::size_t>(py) * W + px) * 4, 8, 11, 18, darkA);
            }
        }

        // Sharp full-bleed center artwork with soft top/bottom feathered blend into the vertical backdrop
        const float fgScale = artW / static_cast<float>(coverW);
        const float fgW = artW;
        const float fgH = std::min(artH, coverH * fgScale);
        const float fgX = artX;
        const float fgY = artY + (artH - fgH) * 0.44f;
        const int y0 = std::max(static_cast<int>(artY), static_cast<int>(std::floor(fgY)));
        const int y1 = std::min(static_cast<int>(artY + artH) - 1, static_cast<int>(std::ceil(fgY + fgH)));
        const int x0 = static_cast<int>(artX);
        const int x1 = static_cast<int>(artX + artW) - 1;
        for (int py = y0; py <= y1; ++py) {
            const float v = (py + 0.5f - fgY) / std::max(1.f, fgH);
            if (v < 0.f || v > 1.f) continue;
            const float topFade = std::clamp(v / 0.12f, 0.f, 1.f);
            const float botFade = std::clamp((1.f - v) / 0.14f, 0.f, 1.f);
            const float feather = std::min(topFade, botFade);
            const float sy = std::clamp(v * (coverH - 1), 0.f, static_cast<float>(coverH - 1));
            const int iy0 = static_cast<int>(sy);
            const int iy1 = std::min(coverH - 1, iy0 + 1);
            const float fy = sy - iy0;
            for (int px = x0; px <= x1; ++px) {
                const float d = sdRoundedBox(px + 0.5f - (artX + artW * 0.5f),
                                             py + 0.5f - (artY + artH * 0.5f),
                                             artW * 0.5f, artH * 0.5f, artR);
                if (d > 0.75f) continue;
                const float cov = std::clamp(0.5f - d, 0.f, 1.f);
                const float u = (px + 0.5f - fgX) / std::max(1.f, fgW);
                const float sx = std::clamp(u * (coverW - 1), 0.f, static_cast<float>(coverW - 1));
                const int ix0 = static_cast<int>(sx);
                const int ix1 = std::min(coverW - 1, ix0 + 1);
                const float fx = sx - ix0;
                const std::uint8_t* p00 = coverRgba.data() + (static_cast<std::size_t>(iy0) * coverW + ix0) * 4;
                const std::uint8_t* p10 = coverRgba.data() + (static_cast<std::size_t>(iy0) * coverW + ix1) * 4;
                const std::uint8_t* p01 = coverRgba.data() + (static_cast<std::size_t>(iy1) * coverW + ix0) * 4;
                const std::uint8_t* p11 = coverRgba.data() + (static_cast<std::size_t>(iy1) * coverW + ix1) * 4;
                auto sample = [&](int c) -> std::uint8_t {
                    const float top = p00[c] * (1.f - fx) + p10[c] * fx;
                    const float bot = p01[c] * (1.f - fx) + p11[c] * fx;
                    return clampU8(static_cast<int>(std::lround(top * (1.f - fy) + bot * fy)));
                };
                const std::uint8_t sa = static_cast<std::uint8_t>(std::lround(sample(3) * feather * cov));
                blendPixel(out.data() + (static_cast<std::size_t>(py) * W + px) * 4,
                           sample(0), sample(1), sample(2), sa);
            }
        }

        // Official iconic small top-left red Nintendo Switch corner square badge
        constexpr float kBadgeW = 54.f;
        constexpr float kBadgeH = 60.f;
        const float bx = artX + 7.f;
        const float by = artY + 7.f;
        fillRoundedRect(out.data(), W, H, bx - 1.f, by + 1.5f, kBadgeW + 2.f, kBadgeH + 2.f, 5.f, 0, 0, 0, 95);
        fillRoundedRect(out.data(), W, H, bx, by, kBadgeW, kBadgeH, 4.5f, 228, 12, 24, 255);
        drawSwitchLogo(out.data(), W, H, bx + 13.f, by + 7.f, 28.f);
        drawTextRgba(out.data(), W, H, fontSmall, "SWITCH", bx + kBadgeW * 0.5f, by + 48.f, 255, 255, 255, 250);

        // Subtle official-style bottom-left rating/edition micro tile & cartridge code
        fillRoundedRect(out.data(), W, H, artX + 10.f, artY + artH - 36.f, 22.f, 26.f, 2.5f, 240, 244, 250, 225);
        fillRoundedRect(out.data(), W, H, artX + 12.f, artY + artH - 34.f, 18.f, 22.f, 1.5f, 22, 24, 30, 235);
        fillRoundedRect(out.data(), W, H, artX + 15.f, artY + artH - 29.f, 12.f, 12.f, 1.0f, 240, 244, 250, 235);
        drawTextRgba(out.data(), W, H, fontCode, buildCartCode(g),
                     artX + artW * 0.5f, artY + artH - 20.f, 212, 222, 236, 175);
    } else {
        // Minimal clean accent gradient fallback when no cover image exists yet
        const float ar = std::clamp(accent.r, 0.08f, 0.95f);
        const float ag = std::clamp(accent.g, 0.08f, 0.95f);
        const float ab = std::clamp(accent.b, 0.08f, 0.95f);
        for (int py = static_cast<int>(artY); py < static_cast<int>(artY + artH); ++py) {
            const float vt = static_cast<float>(py - artY) / artH;
            const float boost = (1.f - vt) * 0.36f + 0.10f;
            const std::uint8_t cr = clampU8(static_cast<int>(18.f + ar * 210.f * boost));
            const std::uint8_t cg = clampU8(static_cast<int>(22.f + ag * 210.f * boost));
            const std::uint8_t cb = clampU8(static_cast<int>(32.f + ab * 210.f * boost));
            for (int px = static_cast<int>(artX); px < static_cast<int>(artX + artW); ++px) {
                const float d = sdRoundedBox(px + 0.5f - (artX + artW * 0.5f),
                                             py + 0.5f - (artY + artH * 0.5f),
                                             artW * 0.5f, artH * 0.5f, artR);
                if (d > 0.75f) continue;
                const float cov = std::clamp(0.5f - d, 0.f, 1.f);
                blendPixel(out.data() + (static_cast<std::size_t>(py) * W + px) * 4,
                           cr, cg, cb, static_cast<std::uint8_t>(std::lround(255.f * cov)));
            }
        }
        constexpr float kBadgeW = 54.f;
        constexpr float kBadgeH = 60.f;
        fillRoundedRect(out.data(), W, H, artX + 7.f, artY + 7.f, kBadgeW, kBadgeH, 4.5f, 228, 12, 24, 255);
        drawSwitchLogo(out.data(), W, H, artX + 20.f, artY + 14.f, 28.f);
        drawTextRgba(out.data(), W, H, fontSmall, "SWITCH", artX + 7.f + kBadgeW * 0.5f, artY + 55.f, 255, 255, 255, 250);

        std::string label = g.name.empty() ? "Nintendo Switch" : g.name;
        if (label.size() > 22) label = label.substr(0, 20) + "..";
        drawTextRgba(out.data(), W, H, fontFallback, label,
                     artX + artW * 0.5f, artY + artH * 0.50f, 244, 248, 255, 245);
        drawTextRgba(out.data(), W, H, fontCode, buildCartCode(g),
                     artX + artW * 0.5f, artY + artH - 28.f, 198, 210, 226, 200);
    }

    // 3. Subtle glossy clear-plastic sleeve reflection sheen
    for (int py = static_cast<int>(artY); py < static_cast<int>(artY + artH * 0.52f); ++py) {
        const float vy = static_cast<float>(py - artY) / (artH * 0.52f);
        for (int px = static_cast<int>(artX); px < static_cast<int>(artX + artW); ++px) {
            const float vx = static_cast<float>(px - artX) / artW;
            const float diag = 1.f - (vx * 0.76f + vy * 0.64f);
            if (diag <= 0.f) continue;
            const float d = sdRoundedBox(px + 0.5f - (artX + artW * 0.5f),
                                         py + 0.5f - (artY + artH * 0.5f),
                                         artW * 0.5f, artH * 0.5f, artR);
            if (d > 0.f) continue;
            const std::uint8_t sheenA = static_cast<std::uint8_t>(std::lround(diag * diag * 32.f));
            if (sheenA > 0) {
                blendPixel(out.data() + (static_cast<std::size_t>(py) * W + px) * 4, 255, 255, 255, sheenA);
            }
        }
    }

    // 4. Minimalist microSD / USB badge in bottom-right corner of case
    drawStorageBadge(out.data(), W, H, artX + artW - 32.f, artY + artH - 30.f, g.xciIsUsb);

    // 5. Crisp frosted clear-white polycarbonate outer rim specular highlights
    strokeRoundedRect(out.data(), W, H, 1.5f, 1.5f, W - 3.f, H - 3.f, 14.5f, 2.0f, 246, 250, 255, 210);
    strokeRoundedRect(out.data(), W, H, 7.5f, 7.5f, W - 15.f, H - 15.f, 9.5f, 1.1f, 232, 238, 248, 130);

    return out;
}

// Generates the frosted translucent clear-white right-hand interior of an opened Nintendo
// Switch retail case (matching official clear polycarbonate shell, booklet clip & card holder).
std::vector<std::uint8_t> bakeBoxInteriorTexture() {
    constexpr int W = CartridgeArtCache::kBoxW;
    constexpr int H = CartridgeArtCache::kBoxH;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(W) * H * 4, 0);

    // 1. Frosted clear-white translucent polycarbonate outer frame
    fillRoundedRect(out.data(), W, H, 1.0f, 1.0f, W - 2.f, H - 2.f, 15.f, 210, 216, 226, 224);
    for (int py = 2; py < H - 2; ++py) {
        const float vt = static_cast<float>(py) / static_cast<float>(H);
        const int delta = static_cast<int>(std::lround((0.38f - vt) * 20.f));
        for (int px = 2; px < W - 2; ++px) {
            std::uint8_t* p = out.data() + (static_cast<std::size_t>(py) * W + px) * 4;
            if (p[3] < 140) continue;
            p[0] = clampU8(p[0] + delta);
            p[1] = clampU8(p[1] + delta);
            p[2] = clampU8(p[2] + delta + 2);
        }
    }

    // 2. Semi-translucent smoked-clear frosted inner backplate (lets dark backdrop softly show through)
    constexpr float inX = 12.f;
    constexpr float inY = 12.f;
    constexpr float inW = W - 24.f;
    constexpr float inH = H - 24.f;
    for (int py = static_cast<int>(inY); py < static_cast<int>(inY + inH); ++py) {
        const float vt = static_cast<float>(py - inY) / inH;
        for (int px = static_cast<int>(inX); px < static_cast<int>(inX + inW); ++px) {
            const float d = sdRoundedBox(px + 0.5f - (inX + inW * 0.5f),
                                         py + 0.5f - (inY + inH * 0.5f),
                                         inW * 0.5f, inH * 0.5f, 9.f);
            if (d > 0.75f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            const float ht = static_cast<float>(px - inX) / inW;
            const float sheen = std::max(0.f, 1.f - std::abs(ht - 0.30f) * 2.2f) * 14.f
                              + (0.45f - vt) * 16.f;
            std::uint8_t* p = out.data() + (static_cast<std::size_t>(py) * W + px) * 4;
            const std::uint8_t r = clampU8(static_cast<int>(136 + sheen));
            const std::uint8_t g = clampU8(static_cast<int>(142 + sheen));
            const std::uint8_t b = clampU8(static_cast<int>(154 + sheen));
            const std::uint8_t a = static_cast<std::uint8_t>(std::lround(176.f * cov + p[3] * (1.f - cov)));
            p[0] = static_cast<std::uint8_t>(std::lround(r * cov + p[0] * (1.f - cov)));
            p[1] = static_cast<std::uint8_t>(std::lround(g * cov + p[1] * (1.f - cov)));
            p[2] = static_cast<std::uint8_t>(std::lround(b * cov + p[2] * (1.f - cov)));
            p[3] = a;
        }
    }
    strokeRoundedRect(out.data(), W, H, inX, inY, inW, inH, 9.f, 1.6f, 226, 232, 242, 165);

    // 3. Outer right opening clasp lip & inner perimeter molded ridges
    fillRoundedRect(out.data(), W, H, W - 9.f, H * 0.5f - 28.f, 6.f, 56.f, 2.5f, 238, 244, 252, 225);
    fillRoundedRect(out.data(), W, H, W - 14.f, H * 0.22f, 4.f, 32.f, 2.f, 198, 206, 218, 165);
    fillRoundedRect(out.data(), W, H, W - 14.f, H * 0.78f - 32.f, 4.f, 32.f, 2.f, 198, 206, 218, 165);

    // 4. Molded translucent booklet clip on upper-left near hinge (signature Switch interior detail)
    constexpr float clipX = 20.f;
    constexpr float clipY = 74.f;
    constexpr float clipW = 36.f;
    constexpr float clipH = 44.f;
    fillRoundedRect(out.data(), W, H, clipX, clipY, clipW, clipH, 6.f, 196, 204, 216, 175);
    strokeRoundedRect(out.data(), W, H, clipX, clipY, clipW, clipH, 6.f, 2.0f, 242, 246, 254, 210);
    fillRoundedRect(out.data(), W, H, clipX + 6.f, clipY + 8.f, clipW - 14.f, clipH - 16.f, 3.5f, 76, 82, 92, 190);
    strokeRoundedRect(out.data(), W, H, clipX + 6.f, clipY + 8.f, clipW - 14.f, clipH - 16.f, 3.5f, 1.2f, 210, 218, 230, 155);

    // Subtle secondary lower booklet retention tab
    fillRoundedRect(out.data(), W, H, 15.f, 314.f, 16.f, 46.f, 4.f, 198, 206, 218, 145);
    strokeRoundedRect(out.data(), W, H, 15.f, 314.f, 16.f, 46.f, 4.f, 1.2f, 236, 242, 250, 165);

    // 5. Molded central-lower Switch game-card holder tray (empty translucent bay when card is extracted)
    constexpr float kBayW = 112.f;
    constexpr float kBayH = 156.f;
    const float bayX = (W - kBayW) * 0.5f + 4.f;
    const float bayY = H * 0.54f - kBayH * 0.5f;

    // Raised frosted polycarbonate bezel framing the cartridge cavity
    fillRoundedRect(out.data(), W, H, bayX - 8.f, bayY - 8.f, kBayW + 16.f, kBayH + 16.f, 13.f, 178, 186, 198, 170);
    strokeRoundedRect(out.data(), W, H, bayX - 8.f, bayY - 8.f, kBayW + 16.f, kBayH + 16.f, 13.f, 1.8f, 236, 242, 250, 195);

    // Recessed translucent cartridge cavity
    fillRoundedRect(out.data(), W, H, bayX, bayY, kBayW, kBayH, 9.f, 72, 78, 88, 200);
    strokeRoundedRect(out.data(), W, H, bayX, bayY, kBayW, kBayH, 9.f, 1.4f, 196, 204, 218, 175);

    // Top & bottom molded snap-retention tabs inside the empty holder
    fillRoundedRect(out.data(), W, H, bayX + kBayW * 0.5f - 18.f, bayY - 3.f, 36.f, 8.f, 3.5f, 216, 224, 236, 215);
    fillRoundedRect(out.data(), W, H, bayX + kBayW * 0.5f - 18.f, bayY + kBayH - 5.f, 36.f, 8.f, 3.5f, 216, 224, 236, 215);

    // Semicircular finger cutout notch on the right edge of the cartridge bay
    fillCircle(out.data(), W, H, bayX + kBayW + 2.f, bayY + kBayH * 0.5f, 14.f, 86, 92, 104, 200);
    strokeRoundedRect(out.data(), W, H, bayX + 14.f, bayY + 20.f, kBayW - 28.f, kBayH - 40.f, 5.f, 1.0f, 172, 180, 194, 110);

    // 6. Crisp frosted polycarbonate outer edge highlights
    strokeRoundedRect(out.data(), W, H, 1.5f, 1.5f, W - 3.f, H - 3.f, 14.5f, 2.2f, 246, 250, 255, 220);
    return out;
}

// Generates the official Nintendo Switch red spine texture (48x454) for 3D side walls
// of angled retail game cases on the left half of the Box Flow carousel.
std::vector<std::uint8_t> bakeBoxSpineTexture() {
    constexpr int W = CartridgeArtCache::kSpineW;
    constexpr int H = CartridgeArtCache::kSpineH;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(W) * H * 4, 0);

    // Translucent frosted clear-white outer polycarbonate shell caps (top, bottom, thin vertical edges)
    fillRoundedRect(out.data(), W, H, 0.f, 0.f, static_cast<float>(W), static_cast<float>(H), 5.f, 218, 226, 238, 248);

    // Vibrant Nintendo Switch red spine insert with subtle cylindrical 3D shading across width
    constexpr int kPadX = 4;
    constexpr int kPadY = 9;
    for (int py = kPadY; py < H - kPadY; ++py) {
        const float vt = static_cast<float>(py - kPadY) / static_cast<float>(H - 2 * kPadY);
        const float vShade = 1.0f - 0.10f * vt;
        for (int px = kPadX; px < W - kPadX; ++px) {
            const float ht = static_cast<float>(px - kPadX) / static_cast<float>(W - 2 * kPadX);
            const float cyl = 0.86f + 0.18f * std::sin(ht * 3.14159265f);
            const float mul = cyl * vShade;
            std::uint8_t* p = out.data() + (static_cast<std::size_t>(py) * W + px) * 4;
            p[0] = clampU8(static_cast<int>(std::lround(230.f * mul)));
            p[1] = clampU8(static_cast<int>(std::lround(14.f * mul)));
            p[2] = clampU8(static_cast<int>(std::lround(26.f * mul)));
            p[3] = 255;
        }
    }

    // Crisp miniature white Nintendo Switch twin Joy-Con icon near the top of the spine
    drawSwitchLogo(out.data(), W, H, (W - 20.f) * 0.5f, 24.f, 20.f);

    // Subtle crisp vertical white spine title-accent strip (gives authentic shelf texture at a distance)
    fillRoundedRect(out.data(), W, H, W * 0.5f - 2.0f, 118.f, 4.0f, 178.f, 2.f, 255, 255, 255, 165);
    fillRoundedRect(out.data(), W, H, W * 0.5f - 1.5f, 386.f, 3.0f, 30.f, 1.5f, 255, 255, 255, 140);

    // Subtle frosted specular edge line on left and right edges of the polycarbonate spine
    strokeRoundedRect(out.data(), W, H, 1.0f, 1.0f, W - 2.f, H - 2.f, 4.5f, 1.5f, 244, 248, 255, 195);
    return out;
}

std::vector<std::uint8_t> bakeSquareIconTexture(const cards::Game& g, TTF_Font* fontFallback) {
    constexpr int S = CartridgeArtCache::kIconSize;
    const std::vector<std::uint8_t> encoded = cards::gameIcon(g);

    if (!encoded.empty()) {
        int iw = 0, ih = 0, ch = 0;
        if (stbi_info_from_memory(encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &ch) &&
            nxui::image::sizeAllowed(iw, ih, "xciflow-icon")) {
            nxui::image::BigDecode bigGuard(iw, ih);
            unsigned char* px = stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &ch, 4);
            if (px) {
                std::vector<std::uint8_t> out(static_cast<std::size_t>(S) * S * 4, 0);
                if (iw == S && ih == S) {
                    std::memcpy(out.data(), px, out.size());
                } else {
                    const float scale = std::max(static_cast<float>(S) / iw, static_cast<float>(S) / ih);
                    const float dw = iw * scale;
                    const float dh = ih * scale;
                    blitScaledRounded(out.data(), S, S, px, iw, ih,
                                      (S - dw) * 0.5f, (S - dh) * 0.5f, dw, dh,
                                      0.f, 0.f, static_cast<float>(S), static_cast<float>(S), 0.f);
                }
                stbi_image_free(px);
                return out;
            }
        }
    }

    // Minimalist dark square tile fallback with title initials
    std::vector<std::uint8_t> out(static_cast<std::size_t>(S) * S * 4, 0);
    for (int py = 0; py < S; ++py) {
        const float t = static_cast<float>(py) / S;
        const std::uint8_t v = clampU8(static_cast<int>(36 - 12 * t));
        for (int px = 0; px < S; ++px) {
            std::uint8_t* p = out.data() + (static_cast<std::size_t>(py) * S + px) * 4;
            p[0] = v; p[1] = clampU8(v + 2); p[2] = clampU8(v + 6); p[3] = 255;
        }
    }
    std::string label = g.name.empty() ? "App" : g.name;
    if (label.size() > 16) label = label.substr(0, 14) + "..";
    drawTextRgba(out.data(), S, S, fontFallback, label, S * 0.5f, S * 0.5f, 232, 238, 248, 240);
    return out;
}

// Bakes a crisp, bright 288x162 (16:9) Wii Channel thumbnail optimized for 60 FPS 4x3 grids.
// - Landscape widescreen banners fill cleanly with a subtle Wii upper glass sheen.
// - Square Switch covers / NRO icons render centered over a bright tinted frosted Wii channel backdrop.
std::vector<std::uint8_t> bakeWiiChannelTexture(const cards::Game& g,
                                                const std::vector<std::uint8_t>& artRgba,
                                                int aw, int ah, bool isWideBanner,
                                                const nxui::Color& accent,
                                                TTF_Font* fontFallback) {
    constexpr int W = CartridgeArtCache::kWiiChanW;
    constexpr int H = CartridgeArtCache::kWiiChanH;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(W) * H * 4, 255);

    const bool hasArt = !artRgba.empty() && aw > 0 && ah > 0;

    if (hasArt && isWideBanner) {
        const float scale = std::max(static_cast<float>(W) / aw, static_cast<float>(H) / ah);
        const float dw = aw * scale;
        const float dh = ah * scale;
        blitScaledRounded(out.data(), W, H, artRgba.data(), aw, ah,
                          (W - dw) * 0.5f, (H - dh) * 0.5f, dw, dh,
                          0.f, 0.f, static_cast<float>(W), static_cast<float>(H), 0.f);
    } else {
        // Bright minimalist Wii channel gradient softly tinted by the game's dominant accent
        const float ar = std::clamp(accent.r, 0.f, 1.f);
        const float ag = std::clamp(accent.g, 0.f, 1.f);
        const float ab = std::clamp(accent.b, 0.f, 1.f);
        const float topR = 236.f * 0.72f + (ar * 255.f) * 0.28f;
        const float topG = 243.f * 0.72f + (ag * 255.f) * 0.28f;
        const float topB = 250.f * 0.72f + (ab * 255.f) * 0.28f;
        const float botR = 210.f * 0.68f + (ar * 220.f) * 0.32f;
        const float botG = 222.f * 0.68f + (ag * 220.f) * 0.32f;
        const float botB = 236.f * 0.68f + (ab * 220.f) * 0.32f;

        for (int py = 0; py < H; ++py) {
            const float vt = static_cast<float>(py) / static_cast<float>(H - 1);
            const float stripe = ((py / 4) & 1) ? 0.985f : 1.0f;
            for (int px = 0; px < W; ++px) {
                const float ht = (static_cast<float>(px) - W * 0.5f) / (W * 0.5f);
                const float radial = std::max(0.f, 1.f - ht * ht * 0.35f);
                const float r = (topR + (botR - topR) * vt) * stripe + radial * 10.f;
                const float gv = (topG + (botG - topG) * vt) * stripe + radial * 12.f;
                const float b = (topB + (botB - topB) * vt) * stripe + radial * 14.f;
                std::uint8_t* p = out.data() + (static_cast<std::size_t>(py) * W + px) * 4;
                p[0] = clampU8(static_cast<int>(std::lround(r)));
                p[1] = clampU8(static_cast<int>(std::lround(gv)));
                p[2] = clampU8(static_cast<int>(std::lround(b)));
                p[3] = 255;
            }
        }

        if (hasArt) {
            // Soft blurred-feel wide backdrop wash from the cover art so sides feel cohesive
            const float bgScale = std::max(static_cast<float>(W) / aw, static_cast<float>(H) / ah) * 1.15f;
            const float bgW = aw * bgScale;
            const float bgH = ah * bgScale;
            std::vector<std::uint8_t> washed(static_cast<std::size_t>(W) * H * 4, 0);
            blitScaledRounded(washed.data(), W, H, artRgba.data(), aw, ah,
                              (W - bgW) * 0.5f, (H - bgH) * 0.5f, bgW, bgH,
                              0.f, 0.f, static_cast<float>(W), static_cast<float>(H), 0.f);
            for (int i = 0; i < W * H; ++i) {
                std::uint8_t* d = out.data() + static_cast<std::size_t>(i) * 4;
                const std::uint8_t* s = washed.data() + static_cast<std::size_t>(i) * 4;
                d[0] = clampU8((d[0] * 180 + s[0] * 75) / 255);
                d[1] = clampU8((d[1] * 180 + s[1] * 75) / 255);
                d[2] = clampU8((d[2] * 180 + s[2] * 75) / 255);
            }

            // Crisp centered square cover tile with soft shadow & bright pearl rim
            constexpr float tileSz = 134.f;
            constexpr float tx = (W - tileSz) * 0.5f;
            constexpr float ty = (H - tileSz) * 0.5f;
            fillRoundedRect(out.data(), W, H, tx - 2.f, ty + 4.f, tileSz + 4.f, tileSz + 4.f, 16.f, 20, 34, 52, 56);
            fillRoundedRect(out.data(), W, H, tx - 3.f, ty - 3.f, tileSz + 6.f, tileSz + 6.f, 15.f, 255, 255, 255, 232);

            const float cScale = std::max(tileSz / aw, tileSz / ah);
            const float cw = aw * cScale;
            const float ch = ah * cScale;
            blitScaledRounded(out.data(), W, H, artRgba.data(), aw, ah,
                              tx + (tileSz - cw) * 0.5f, ty + (tileSz - ch) * 0.5f, cw, ch,
                              tx, ty, tileSz, tileSz, 12.f);
        } else {
            // Fallback clean Wii channel card with title text
            std::string label = g.name.empty() ? "Canal" : g.name;
            if (label.size() > 22) label = label.substr(0, 20) + "..";
            drawTextRgba(out.data(), W, H, fontFallback, label, W * 0.5f, H * 0.5f, 36, 58, 86, 235);
        }
    }

    // Subtle classic Wii glossy curved sheen along the upper ~38% of every channel screen
    for (int py = 0; py < H * 42 / 100; ++py) {
        const float vt = static_cast<float>(py) / static_cast<float>(H * 42 / 100);
        for (int px = 0; px < W; ++px) {
            const float u = (static_cast<float>(px) / static_cast<float>(W - 1)) * 2.f - 1.f;
            const float curve = 0.85f + 0.15f * (1.f - u * u);
            if (vt > curve) continue;
            const float gloss = (1.f - vt / curve) * 0.18f;
            const std::uint8_t ga = static_cast<std::uint8_t>(std::lround(gloss * 255.f));
            blendPixel(out.data() + (static_cast<std::size_t>(py) * W + px) * 4, 255, 255, 255, ga);
        }
    }
    return out;
}

} // namespace

CartridgeArtCache::~CartridgeArtCache() {
    stop();
}

void CartridgeArtCache::start(cards::XciManager* xci, const std::string& fontPath) {
    stop();
    m_xci = xci;
    m_fontPath = fontPath;
    m_stop.store(false, std::memory_order_release);
    m_worker = std::thread([this]() { workerLoop(); });
}

void CartridgeArtCache::stop() {
    m_stop.store(true, std::memory_order_release);
    m_queueCv.notify_all();
    if (m_worker.joinable()) m_worker.join();
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        m_jobs.clear();
        m_done.clear();
    }
    m_entries.clear();
    m_nextendoBadges.clear();
    m_boxInteriorTex.reset();
    m_boxSpineTex.reset();
    if (m_badgeFont) {
        TTF_CloseFont(m_badgeFont);
        m_badgeFont = nullptr;
    }
    m_vramUsed = 0;
}

namespace {

std::string formatNextendoCount(int count) {
    if (count < 1000) return std::to_string(count);
    if (count < 10000) {
        char buf[16]{};
        std::snprintf(buf, sizeof(buf), "%d,%03d", count / 1000, count % 1000);
        return buf;
    }
    char buf[16]{};
    const float k = static_cast<float>(count) / 1000.f;
    std::snprintf(buf, sizeof(buf), k >= 100.f ? "%.0fK" : "%.1fK", k);
    return buf;
}

} // namespace

const nxui::Texture* CartridgeArtCache::getNextendoBadge(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                                         int openpak, int pando, int& outW, int& outH) {
    outW = 0;
    outH = 0;
    if (openpak < 0) openpak = 0;
    if (pando < 0) pando = 0;

    const std::uint64_t key = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(openpak)) << 32)
                            | static_cast<std::uint32_t>(pando);
    if (auto it = m_nextendoBadges.find(key); it != m_nextendoBadges.end()) {
        if (it->second.tex && it->second.tex->valid()) {
            outW = it->second.w;
            outH = it->second.h;
            return it->second.tex.get();
        }
    }

    if (m_nextendoBadges.size() >= 64) {
        m_nextendoBadges.clear();
    }
    if (!m_badgeFont && !m_fontPath.empty()) {
        m_badgeFont = TTF_OpenFont(m_fontPath.c_str(), 26);
    }

    const std::string opLabel = "OP " + formatNextendoCount(openpak);
    const std::string pnLabel = "PN " + formatNextendoCount(pando);
    int opTw = static_cast<int>(opLabel.size()) * 14;
    int pnTw = static_cast<int>(pnLabel.size()) * 14;
    int th = 26;
    if (m_badgeFont) {
        TTF_SizeUTF8(m_badgeFont, opLabel.c_str(), &opTw, &th);
        TTF_SizeUTF8(m_badgeFont, pnLabel.c_str(), &pnTw, &th);
    }

    constexpr int H = 56;
    const int contentW = 14 + 16 + 8 + opTw + 18 + 16 + 8 + pnTw + 14;
    const int W = std::clamp(contentW, 186, 336);
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(W) * H * 4, 0);

    const bool anyActive = (openpak > 0 || pando > 0);
    const float rad = (static_cast<float>(H) - 3.f) * 0.5f;
    fillRoundedRect(rgba.data(), W, H, 1.5f, 1.5f, static_cast<float>(W) - 3.f,
                    static_cast<float>(H) - 3.f, rad,
                    anyActive ? 16 : 18, anyActive ? 25 : 22, anyActive ? 32 : 30, anyActive ? 236 : 216);
    strokeRoundedRect(rgba.data(), W, H, 1.5f, 1.5f, static_cast<float>(W) - 3.f,
                      static_cast<float>(H) - 3.f, rad, 2.2f,
                      anyActive ? 120 : 108, anyActive ? 196 : 126, anyActive ? 184 : 144, anyActive ? 148 : 96);

    const float cy = static_cast<float>(H) * 0.5f;
    const float totalInner = 16.f + 8.f + static_cast<float>(opTw) + 18.f + 16.f + 8.f + static_cast<float>(pnTw);
    float x = (static_cast<float>(W) - totalInner) * 0.5f;

    // OpenPak dot (bright emerald when > 0, muted slate when 0)
    const float opDotX = x + 8.f;
    if (openpak > 0) {
        fillCircle(rgba.data(), W, H, opDotX, cy, 11.5f, 32, 232, 124, 82);
        fillCircle(rgba.data(), W, H, opDotX, cy, 7.2f, 44, 242, 138, 255);
        fillCircle(rgba.data(), W, H, opDotX - 1.8f, cy - 1.8f, 2.2f, 200, 255, 224, 185);
    } else {
        fillCircle(rgba.data(), W, H, opDotX, cy, 6.2f, 112, 134, 152, 210);
    }
    x += 24.f;
    if (m_badgeFont) {
        const std::uint8_t ta = (openpak > 0) ? 255 : 205;
        drawTextRgba(rgba.data(), W, H, m_badgeFont, opLabel, x + 1.2f, cy + 1.2f, 6, 10, 14, 165, true);
        drawTextRgba(rgba.data(), W, H, m_badgeFont, opLabel, x, cy - 0.5f, 244, 252, 248, ta, true);
    }
    x += static_cast<float>(opTw) + 9.f;

    // Subtle vertical divider dot between networks
    fillCircle(rgba.data(), W, H, x, cy, 2.3f, 160, 184, 200, 150);
    x += 9.f;

    // Pando dot (bright cyan when > 0, muted slate when 0)
    const float pnDotX = x + 8.f;
    if (pando > 0) {
        fillCircle(rgba.data(), W, H, pnDotX, cy, 11.5f, 36, 198, 255, 82);
        fillCircle(rgba.data(), W, H, pnDotX, cy, 7.2f, 58, 212, 255, 255);
        fillCircle(rgba.data(), W, H, pnDotX - 1.8f, cy - 1.8f, 2.2f, 215, 246, 255, 185);
    } else {
        fillCircle(rgba.data(), W, H, pnDotX, cy, 6.2f, 112, 134, 152, 210);
    }
    x += 24.f;
    if (m_badgeFont) {
        const std::uint8_t ta = (pando > 0) ? 255 : 205;
        drawTextRgba(rgba.data(), W, H, m_badgeFont, pnLabel, x + 1.2f, cy + 1.2f, 6, 10, 14, 165, true);
        drawTextRgba(rgba.data(), W, H, m_badgeFont, pnLabel, x, cy - 0.5f, 244, 250, 255, ta, true);
    }

    auto tex = std::make_unique<nxui::Texture>();
    if (!tex->loadFromPixels(gpu, ren, rgba.data(), W, H)) {
        return nullptr;
    }
    BadgeEntry entry;
    entry.tex = std::move(tex);
    entry.w = W;
    entry.h = H;
    const nxui::Texture* ptr = entry.tex.get();
    m_nextendoBadges[key] = std::move(entry);
    outW = W;
    outH = H;
    return ptr;
}

const nxui::Texture* CartridgeArtCache::getBoxInteriorTexture(nxui::GpuDevice& gpu, nxui::Renderer& ren) {
    if (m_boxInteriorTex && m_boxInteriorTex->valid()) {
        return m_boxInteriorTex.get();
    }
    const std::vector<std::uint8_t> rgba = bakeBoxInteriorTexture();
    auto tex = std::make_unique<nxui::Texture>();
    if (!tex->loadFromPixels(gpu, ren, rgba.data(), kBoxW, kBoxH)) {
        return nullptr;
    }
    m_boxInteriorTex = std::move(tex);
    nxui::Texture::noteUploaded();
    return m_boxInteriorTex.get();
}

const nxui::Texture* CartridgeArtCache::getBoxSpineTexture(nxui::GpuDevice& gpu, nxui::Renderer& ren) {
    if (m_boxSpineTex && m_boxSpineTex->valid()) {
        return m_boxSpineTex.get();
    }
    const std::vector<std::uint8_t> rgba = bakeBoxSpineTexture();
    auto tex = std::make_unique<nxui::Texture>();
    if (!tex->loadFromPixels(gpu, ren, rgba.data(), kSpineW, kSpineH)) {
        return nullptr;
    }
    m_boxSpineTex = std::move(tex);
    nxui::Texture::noteUploaded();
    return m_boxSpineTex.get();
}

void CartridgeArtCache::invalidateStyle(ArtStyle style) {
    m_gen.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        m_jobs.clear();
        m_done.clear();
    }
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (it->first.style == style) {
            m_vramUsed = (m_vramUsed >= it->second.bytes) ? (m_vramUsed - it->second.bytes) : 0;
            it = m_entries.erase(it);
        } else {
            ++it;
        }
    }
}

void CartridgeArtCache::invalidateFallbackCartridges() {
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if ((it->first.style == ArtStyle::Cartridge ||
             it->first.style == ArtStyle::BoxCase ||
             it->first.style == ArtStyle::WiiChannel ||
             it->first.style == ArtStyle::SquareIcon) &&
            !it->second.hasRealCover) {
            m_vramUsed = (m_vramUsed >= it->second.bytes) ? (m_vramUsed - it->second.bytes) : 0;
            it = m_entries.erase(it);
        } else {
            ++it;
        }
    }
}

void CartridgeArtCache::requeueItem(const cards::Game& g, ArtStyle style) {
    const int curGen = m_gen.load(std::memory_order_acquire);
    const CacheKey key{g.id, style};
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        auto& entry = m_entries[key];
        entry.lastTouch = ++m_touchSerial;
        entry.requested = true;
        // Push to front with priority -1 so freshly downloaded box art updates immediately
        m_jobs.push_front(Job{g, style, -1, curGen});
    }
    m_queueCv.notify_one();
}

void CartridgeArtCache::prefetch(const std::vector<cards::Game>& items, int focusIndex, ArtStyle style) {
    if (items.empty()) return;
    const int n = static_cast<int>(items.size());
    focusIndex = std::clamp(focusIndex, 0, n - 1);

    // Prioritize items within [-6 .. +6] ordered by distance to focusIndex
    std::vector<std::pair<int, int>> order;
    order.reserve(13);
    for (int d = -6; d <= 6; ++d) {
        const int idx = focusIndex + d;
        if (idx >= 0 && idx < n) order.push_back({std::abs(d), idx});
    }
    std::sort(order.begin(), order.end());

    const int curGen = m_gen.load(std::memory_order_acquire);
    bool pushed = false;
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        for (const auto& [dist, idx] : order) {
            const cards::Game& g = items[static_cast<std::size_t>(idx)];
            const CacheKey key{g.id, style};
            auto& entry = m_entries[key];
            entry.lastTouch = ++m_touchSerial;
            if (entry.tex || entry.requested) continue;
            entry.requested = true;
            m_jobs.push_back(Job{g, style, dist, curGen});
            pushed = true;
        }
        if (pushed && m_jobs.size() > 1) {
            std::stable_sort(m_jobs.begin(), m_jobs.end(),
                             [](const Job& a, const Job& b) { return a.priority < b.priority; });
        }
    }
    if (pushed) m_queueCv.notify_one();
}

void CartridgeArtCache::prefetchRange(const std::vector<cards::Game>& items, int startIndex, int count,
                                      int focusIndex, ArtStyle style) {
    if (items.empty() || count <= 0) return;
    const int n = static_cast<int>(items.size());
    const int lo = std::clamp(startIndex, 0, n - 1);
    const int hi = std::clamp(startIndex + count - 1, lo, n - 1);
    focusIndex = std::clamp(focusIndex, 0, n - 1);

    std::vector<std::pair<int, int>> order;
    order.reserve(static_cast<std::size_t>(hi - lo + 1));
    for (int idx = lo; idx <= hi; ++idx) {
        order.push_back({std::abs(idx - focusIndex), idx});
    }
    std::sort(order.begin(), order.end());

    const int curGen = m_gen.load(std::memory_order_acquire);
    bool pushed = false;
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        for (const auto& [dist, idx] : order) {
            const cards::Game& g = items[static_cast<std::size_t>(idx)];
            const CacheKey key{g.id, style};
            auto& entry = m_entries[key];
            entry.lastTouch = ++m_touchSerial;
            if (entry.tex || entry.requested) continue;
            entry.requested = true;
            m_jobs.push_back(Job{g, style, dist, curGen});
            pushed = true;
        }
        if (pushed && m_jobs.size() > 1) {
            std::stable_sort(m_jobs.begin(), m_jobs.end(),
                             [](const Job& a, const Job& b) { return a.priority < b.priority; });
        }
    }
    if (pushed) m_queueCv.notify_one();
}

void CartridgeArtCache::evictIfNeeded(std::uint64_t incomingBytes) {
    while (m_vramUsed + incomingBytes > kVramBudgetBytes && !m_entries.empty()) {
        auto victim = m_entries.end();
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if (!it->second.tex) continue;
            if (victim == m_entries.end() || it->second.lastTouch < victim->second.lastTouch) {
                victim = it;
            }
        }
        if (victim == m_entries.end()) break;
        m_vramUsed = (m_vramUsed >= victim->second.bytes) ? (m_vramUsed - victim->second.bytes) : 0;
        m_entries.erase(victim);
    }
}

bool CartridgeArtCache::pumpUploads(nxui::GpuDevice& gpu, nxui::Renderer& ren, float nowSec, int maxPerFrame) {
    bool uploadedAny = false;
    const int curGen = m_gen.load(std::memory_order_acquire);

    for (int i = 0; i < maxPerFrame; ++i) {
        Done item;
        {
            std::lock_guard<std::mutex> lk(m_queueMutex);
            if (m_done.empty()) break;
            item = std::move(m_done.front());
            m_done.pop_front();
        }
        if (item.gen != curGen || item.rgba.empty() || item.w <= 0 || item.h <= 0) continue;

        const CacheKey key{item.id, item.style};
        const std::uint64_t approxBytes = static_cast<std::uint64_t>(item.w) * item.h * 4ull;
        evictIfNeeded(approxBytes);

        auto tex = std::make_unique<nxui::Texture>();
        if (tex->loadFromPixels(gpu, ren, item.rgba.data(), item.w, item.h)) {
            auto& entry = m_entries[key];
            if (entry.tex && m_vramUsed >= entry.bytes) m_vramUsed -= entry.bytes;
            entry.bytes = tex->allocationSize() ? tex->allocationSize() : approxBytes;
            entry.tex = std::move(tex);
            entry.arrivedAt = nowSec;
            entry.lastTouch = ++m_touchSerial;
            entry.requested = true;
            entry.hasRealCover = item.hasRealCover;
            entry.accentColor = item.accentColor;
            m_vramUsed += entry.bytes;
            nxui::Texture::noteUploaded();
            uploadedAny = true;
        }
    }
    return uploadedAny;
}

const nxui::Texture* CartridgeArtCache::find(std::uint64_t id, ArtStyle style, float nowSec, float& outFade) {
    const CacheKey key{id, style};
    auto it = m_entries.find(key);
    if (it == m_entries.end() || !it->second.tex || !it->second.tex->valid()) {
        outFade = 0.f;
        return nullptr;
    }
    it->second.lastTouch = ++m_touchSerial;
    outFade = std::clamp((nowSec - it->second.arrivedAt) / 0.18f, 0.f, 1.f);
    return it->second.tex.get();
}

bool CartridgeArtCache::findAccentColor(std::uint64_t id, ArtStyle style, nxui::Color& outColor) const {
    const CacheKey key{id, style};
    auto it = m_entries.find(key);
    if (it == m_entries.end() || !it->second.tex || !it->second.tex->valid()) {
        return false;
    }
    outColor = it->second.accentColor;
    return true;
}

// Direct microSD reader for shared VGCB binary cover cache files
// (sdmc:/atmosphere/vgc_cache/covers/K%016llX.vgcc) — ZERO USB I/O!
constexpr std::uint32_t kVgcbMagic = 0x56474342u; // 'VGCB'
constexpr const char* kVgcbDir = "sdmc:/atmosphere/vgc_cache/covers";

#pragma pack(push, 1)
struct VgcbDiskHeader {
    std::uint32_t magic;
    std::uint64_t package_id;
    std::uint64_t title_id;
    std::uint8_t  has_real_cover;
    std::uint8_t  has_real_nacp;
    std::uint16_t reserved;
    char          title_name[256];
    char          publisher[128];
    char          version[32];
};
#pragma pack(pop)
static_assert(sizeof(VgcbDiskHeader) == 440, "VgcbDiskHeader layout mismatch");

bool loadVgcbCoverFromFile(const std::string& path,
                           std::vector<std::uint8_t>& outRgba,
                           int& outW, int& outH) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    VgcbDiskHeader hdr{};
    if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr.magic != kVgcbMagic || hdr.has_real_cover == 0) {
        std::fclose(f);
        return false;
    }
    constexpr std::size_t kPixelBytes = static_cast<std::size_t>(VGC_V2_COVER_SIZE) * VGC_V2_COVER_SIZE * 4u;
    std::vector<std::uint8_t> buf(kPixelBytes);
    const std::size_t rb = std::fread(buf.data(), 1, kPixelBytes, f);
    std::fclose(f);
    if (rb != kPixelBytes) return false;
    outRgba = std::move(buf);
    outW = VGC_V2_COVER_SIZE;
    outH = VGC_V2_COVER_SIZE;
    return true;
}

bool loadJpegCoverFromFile(const std::string& path,
                           std::vector<std::uint8_t>& outRgba,
                           int& outW, int& outH) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz <= 0 || sz >= (2 * 1024 * 1024)) return false;
    std::vector<std::uint8_t> encoded(static_cast<std::size_t>(sz));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(encoded.data()), sz)) return false;
    int iw = 0, ih = 0, chn = 0;
    if (!stbi_info_from_memory(encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &chn) ||
        !nxui::image::sizeAllowed(iw, ih, "xciflow-cart-cache")) {
        return false;
    }
    unsigned char* px = stbi_load_from_memory(
        encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &chn, 4);
    if (!px) return false;
    outRgba.assign(px, px + static_cast<std::size_t>(iw) * ih * 4);
    outW = iw;
    outH = ih;
    stbi_image_free(px);
    return true;
}

#pragma pack(push, 1)
struct VgcbMiniHeader {
    std::uint32_t magic;
    std::uint64_t package_id;
    std::uint64_t title_id;
    std::uint8_t  has_real_cover;
};
#pragma pack(pop)
static_assert(sizeof(VgcbMiniHeader) == 21, "VgcbMiniHeader layout mismatch");

void buildVgcbTitleIndex(std::unordered_map<std::uint64_t, std::string>& byTid,
                         std::unordered_map<std::uint64_t, std::string>& byPkg) {
    DIR* d = opendir(kVgcbDir);
    if (!d) return;
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        const char* name = ent->d_name;
        const std::size_t len = std::strlen(name);
        if (len <= 5 || strcasecmp(name + len - 5, ".vgcc") != 0) continue;
        std::string fullPath = std::string(kVgcbDir) + "/" + name;
        FILE* f = std::fopen(fullPath.c_str(), "rb");
        if (!f) continue;
        VgcbMiniHeader mini{};
        const std::size_t rb = std::fread(&mini, 1, sizeof(mini), f);
        std::fclose(f);
        if (rb == sizeof(mini) && mini.magic == kVgcbMagic && mini.has_real_cover != 0) {
            if (mini.title_id != 0) {
                const std::uint64_t baseTid = mini.title_id & ~0xFFFULL;
                byTid.emplace(baseTid, fullPath);
            }
            if (mini.package_id != 0) {
                byPkg.emplace(mini.package_id, fullPath);
            }
        }
    }
    closedir(d);
}

void CartridgeArtCache::workerLoop() {
#ifdef __SWITCH__
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1u << 1);
#endif
    // Exclusive worker-thread TTF_Font instances (never shared with the main render thread).
    TTF_Font* fontSmall = !m_fontPath.empty() ? TTF_OpenFont(m_fontPath.c_str(), 12) : nullptr;
    TTF_Font* fontSwitch = !m_fontPath.empty() ? TTF_OpenFont(m_fontPath.c_str(), 26) : nullptr;
    TTF_Font* fontCode = !m_fontPath.empty() ? TTF_OpenFont(m_fontPath.c_str(), 17) : nullptr;
    TTF_Font* fontFallback = !m_fontPath.empty() ? TTF_OpenFont(m_fontPath.c_str(), 20) : nullptr;

    // Lazy one-time microSD index of VGCB covers by base Title ID / package key (~2 ms, zero USB I/O)
    bool vgcbIndexed = false;
    std::unordered_map<std::uint64_t, std::string> vgcbByTid;
    std::unordered_map<std::uint64_t, std::string> vgcbByPkg;

    while (!m_stop.load(std::memory_order_acquire)) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(m_queueMutex);
            m_queueCv.wait(lk, [this]() {
                return m_stop.load(std::memory_order_acquire) || !m_jobs.empty();
            });
            if (m_stop.load(std::memory_order_acquire)) break;
            job = std::move(m_jobs.front());
            m_jobs.pop_front();
        }
        if (job.gen != m_gen.load(std::memory_order_acquire)) continue;

        Done done;
        done.id = job.game.id;
        done.style = job.style;
        done.gen = job.gen;

        if (job.style == ArtStyle::Cartridge || job.style == ArtStyle::BoxCase) {
            std::vector<std::uint8_t> coverRgba;
            int cw = 0, ch = 0;
            bool gotCover = false;
            bool isVerticalBoxArt = false;

            // For BoxCase mode, prefer official vertical box cover art cached on SD first
            if (job.style == ArtStyle::BoxCase) {
                const std::uint64_t baseTid = BoxArtDownloader::resolveBaseTitleId(job.game);
                if (baseTid != 0) {
                    const std::string hex = BoxArtDownloader::formatTitleIdHex(baseTid);
                    const std::string boxCandidates[] = {
                        std::string("sdmc:/config/SwitchU/cards/") + hex + ".coverme",
                        std::string("sdmc:/config/SwitchU/cards/") + hex + ".grid",
                        std::string("sdmc:/config/SwitchU/cards/") + hex + ".box",
                        std::string("sdmc:/switch/xci_loader/boxart/") + hex + ".jpg",
                        std::string("sdmc:/switch/xci_loader/boxart/") + hex + ".png",
                    };
                    for (const std::string& p : boxCandidates) {
                        if (loadJpegCoverFromFile(p, coverRgba, cw, ch) && cw > 0 && ch > 0) {
                            gotCover = true;
                            isVerticalBoxArt = (static_cast<float>(ch) / static_cast<float>(cw)) >= 1.15f;
                            break;
                        }
                    }
                }
            }

            // 1. In-memory catalog cover (non-blocking try_to_lock)
            if (!gotCover) {
                gotCover = (m_xci && m_xci->copyCoverRgba(job.game.xciPath, coverRgba, cw, ch));
            }

            // 2. O(1) direct VGCB microSD cover cache via persisted coverKey (raw 256x256 RGBA, zero USB I/O)
            if (!gotCover && job.game.xciCoverKey != 0) {
                char vgcbPath[256]{};
                std::snprintf(vgcbPath, sizeof(vgcbPath), "%s/K%016llX.vgcc",
                              kVgcbDir, static_cast<unsigned long long>(job.game.xciCoverKey));
                gotCover = loadVgcbCoverFromFile(vgcbPath, coverRgba, cw, ch);
            }

            // 3. Shared VGCB microSD cover lookup by Title ID / package key (covers games not in control_cache!)
            if (!gotCover) {
                if (!vgcbIndexed) {
                    vgcbIndexed = true;
                    buildVgcbTitleIndex(vgcbByTid, vgcbByPkg);
                }
                if (job.game.xciTitleId != 0) {
                    const auto it = vgcbByTid.find(job.game.xciTitleId & ~0xFFFULL);
                    if (it != vgcbByTid.end()) {
                        gotCover = loadVgcbCoverFromFile(it->second, coverRgba, cw, ch);
                    }
                }
                if (!gotCover && job.game.xciPackageId != 0) {
                    const auto it = vgcbByPkg.find(job.game.xciPackageId);
                    if (it != vgcbByPkg.end()) {
                        gotCover = loadVgcbCoverFromFile(it->second, coverRgba, cw, ch);
                    }
                }
            }

            // 4. HomeNX control_cache/<TitleID>.jpg fallback
            if (!gotCover && job.game.xciTitleId != 0) {
                const std::string jpgPath = std::string(switchu::control_cache::kCacheDir) + "/"
                    + switchu::control_cache::formatTitleId(job.game.xciTitleId) + ".jpg";
                gotCover = loadJpegCoverFromFile(jpgPath, coverRgba, cw, ch);
            }

            // 5. Optional custom .jpg cover in sdmc:/switch/xci_loader/covers/<name>.jpg
            if (!gotCover && !job.game.name.empty()) {
                const std::string customJpg = "sdmc:/switch/xci_loader/covers/" + job.game.name + ".jpg";
                gotCover = loadJpegCoverFromFile(customJpg, coverRgba, cw, ch);
            }

            const nxui::Color extractedAccent = (gotCover && !coverRgba.empty())
                ? extractDominantAccentColor(coverRgba.data(), cw, ch)
                : nxui::Color(0.16f, 0.56f, 0.90f, 1.f);

            if (job.style == ArtStyle::BoxCase) {
                done.rgba = bakeBoxCaseTexture(job.game, coverRgba, cw, ch, isVerticalBoxArt,
                                               extractedAccent, fontSmall, fontSwitch, fontCode, fontFallback);
                done.w = kBoxW;
                done.h = kBoxH;
            } else {
                done.rgba = bakeCartridgeTexture(job.game, coverRgba, cw, ch,
                                                 fontSmall, fontSwitch, fontCode, fontFallback);
                done.w = kCartW;
                done.h = kCartH;
            }
            done.hasRealCover = gotCover;
            done.accentColor = extractedAccent;
        } else if (job.style == ArtStyle::WiiChannel) {
            std::vector<std::uint8_t> artRgba;
            int aw = 0, ah = 0;
            bool gotArt = false;
            bool isWideBanner = false;

            // 1. Prefer already-cached widescreen 16:9 banner on microSD (zero network / zero USB I/O)
            const std::uint64_t lookupTid = job.game.isXci()
                ? (job.game.xciTitleId & ~0xFFFULL)
                : (!job.game.homebrew ? (job.game.id & ~0xFFFULL) : 0ULL);
            if (lookupTid != 0 && (lookupTid >> 56) < 0xFDULL) {
                const std::string hex = BoxArtDownloader::formatTitleIdHex(lookupTid);
                const std::string bannerCandidates[] = {
                    std::string("sdmc:/config/SwitchU/cards/") + hex + ".bgme",
                    std::string("sdmc:/config/SwitchU/cards/") + hex + ".bg",
                    std::string("sdmc:/switch/xci_loader/banners/") + hex + ".jpg",
                    std::string("sdmc:/switch/xci_loader/banners/") + hex + ".png",
                };
                for (const std::string& p : bannerCandidates) {
                    if (loadJpegCoverFromFile(p, artRgba, aw, ah) && aw > 0 && ah > 0) {
                        gotArt = true;
                        isWideBanner = (static_cast<float>(aw) / static_cast<float>(ah)) >= 1.25f;
                        break;
                    }
                }
            }

            // 2. XCI cover art sources (identical to Cartridge mode, zero USB I/O)
            if (!gotArt && job.game.isXci()) {
                gotArt = (m_xci && m_xci->copyCoverRgba(job.game.xciPath, artRgba, aw, ah));
                if (!gotArt && job.game.xciCoverKey != 0) {
                    char vgcbPath[256]{};
                    std::snprintf(vgcbPath, sizeof(vgcbPath), "%s/K%016llX.vgcc",
                                  kVgcbDir, static_cast<unsigned long long>(job.game.xciCoverKey));
                    gotArt = loadVgcbCoverFromFile(vgcbPath, artRgba, aw, ah);
                }
                if (!gotArt) {
                    if (!vgcbIndexed) {
                        vgcbIndexed = true;
                        buildVgcbTitleIndex(vgcbByTid, vgcbByPkg);
                    }
                    if (job.game.xciTitleId != 0) {
                        const auto it = vgcbByTid.find(job.game.xciTitleId & ~0xFFFULL);
                        if (it != vgcbByTid.end()) {
                            gotArt = loadVgcbCoverFromFile(it->second, artRgba, aw, ah);
                        }
                    }
                    if (!gotArt && job.game.xciPackageId != 0) {
                        const auto it = vgcbByPkg.find(job.game.xciPackageId);
                        if (it != vgcbByPkg.end()) {
                            gotArt = loadVgcbCoverFromFile(it->second, artRgba, aw, ah);
                        }
                    }
                }
                if (!gotArt && job.game.xciTitleId != 0) {
                    const std::string jpgPath = std::string(switchu::control_cache::kCacheDir) + "/"
                        + switchu::control_cache::formatTitleId(job.game.xciTitleId) + ".jpg";
                    gotArt = loadJpegCoverFromFile(jpgPath, artRgba, aw, ah);
                }
                if (!gotArt && !job.game.name.empty()) {
                    const std::string customJpg = "sdmc:/switch/xci_loader/covers/" + job.game.name + ".jpg";
                    gotArt = loadJpegCoverFromFile(customJpg, artRgba, aw, ah);
                }
            }

            // 3. Installed app / NRO icon decode
            if (!gotArt && !job.game.isXci()) {
                const std::vector<std::uint8_t> encoded = cards::gameIcon(job.game);
                if (!encoded.empty()) {
                    int iw = 0, ih = 0, chn = 0;
                    if (stbi_info_from_memory(encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &chn) &&
                        nxui::image::sizeAllowed(iw, ih, "xciflow-wii-icon")) {
                        nxui::image::BigDecode bigGuard(iw, ih);
                        unsigned char* px = stbi_load_from_memory(
                            encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &chn, 4);
                        if (px) {
                            artRgba.assign(px, px + static_cast<std::size_t>(iw) * ih * 4);
                            aw = iw;
                            ah = ih;
                            gotArt = true;
                            stbi_image_free(px);
                        }
                    }
                }
            }

            const nxui::Color extractedAccent = (gotArt && !artRgba.empty())
                ? extractDominantAccentColor(artRgba.data(), aw, ah)
                : nxui::Color(0.14f, 0.66f, 0.94f, 1.f);

            done.rgba = bakeWiiChannelTexture(job.game, artRgba, aw, ah, isWideBanner,
                                              extractedAccent, fontFallback);
            done.w = kWiiChanW;
            done.h = kWiiChanH;
            done.hasRealCover = gotArt;
            done.accentColor = extractedAccent;
        } else {
            // SquareIcon: support both installed HOS/NRO apps AND mounted/catalog XCI covers!
            std::vector<std::uint8_t> coverRgba;
            int cw = 0, ch = 0;
            bool gotCover = false;

            if (job.game.isXci()) {
                gotCover = (m_xci && m_xci->copyCoverRgba(job.game.xciPath, coverRgba, cw, ch));
                if (!gotCover && job.game.xciCoverKey != 0) {
                    char vgcbPath[256]{};
                    std::snprintf(vgcbPath, sizeof(vgcbPath), "%s/K%016llX.vgcc",
                                  kVgcbDir, static_cast<unsigned long long>(job.game.xciCoverKey));
                    gotCover = loadVgcbCoverFromFile(vgcbPath, coverRgba, cw, ch);
                }
                if (!gotCover) {
                    if (!vgcbIndexed) {
                        vgcbIndexed = true;
                        buildVgcbTitleIndex(vgcbByTid, vgcbByPkg);
                    }
                    if (job.game.xciTitleId != 0) {
                        const auto it = vgcbByTid.find(job.game.xciTitleId & ~0xFFFULL);
                        if (it != vgcbByTid.end()) {
                            gotCover = loadVgcbCoverFromFile(it->second, coverRgba, cw, ch);
                        }
                    }
                    if (!gotCover && job.game.xciPackageId != 0) {
                        const auto it = vgcbByPkg.find(job.game.xciPackageId);
                        if (it != vgcbByPkg.end()) {
                            gotCover = loadVgcbCoverFromFile(it->second, coverRgba, cw, ch);
                        }
                    }
                }
                if (!gotCover && job.game.xciTitleId != 0) {
                    const std::string jpgPath = std::string(switchu::control_cache::kCacheDir) + "/"
                        + switchu::control_cache::formatTitleId(job.game.xciTitleId) + ".jpg";
                    gotCover = loadJpegCoverFromFile(jpgPath, coverRgba, cw, ch);
                }
                if (!gotCover && !job.game.name.empty()) {
                    const std::string customJpg = "sdmc:/switch/xci_loader/covers/" + job.game.name + ".jpg";
                    gotCover = loadJpegCoverFromFile(customJpg, coverRgba, cw, ch);
                }
                if (!gotCover && job.game.xciTitleId != 0) {
                    // Fallback: query HOS ns / control cache by real xciTitleId (mounted virtual cartridge)
                    cards::Game tidProbe = job.game;
                    tidProbe.id = job.game.xciTitleId;
                    tidProbe.xciPath.clear();
                    const std::vector<std::uint8_t> encoded = cards::gameIcon(tidProbe);
                    if (!encoded.empty()) {
                        int iw = 0, ih = 0, chn = 0;
                        if (stbi_info_from_memory(encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &chn) &&
                            nxui::image::sizeAllowed(iw, ih, "xciflow-xci-sq")) {
                            nxui::image::BigDecode bigGuard(iw, ih);
                            unsigned char* px = stbi_load_from_memory(
                                encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &chn, 4);
                            if (px) {
                                coverRgba.assign(px, px + static_cast<std::size_t>(iw) * ih * 4);
                                cw = iw;
                                ch = ih;
                                gotCover = true;
                                stbi_image_free(px);
                            }
                        }
                    }
                }
            }

            if (gotCover && !coverRgba.empty() && cw > 0 && ch > 0) {
                constexpr int S = kIconSize;
                std::vector<std::uint8_t> out(static_cast<std::size_t>(S) * S * 4, 0);
                if (cw == S && ch == S) {
                    std::memcpy(out.data(), coverRgba.data(), out.size());
                } else {
                    const float scale = std::max(static_cast<float>(S) / cw, static_cast<float>(S) / ch);
                    const float dw = cw * scale;
                    const float dh = ch * scale;
                    blitScaledRounded(out.data(), S, S, coverRgba.data(), cw, ch,
                                      (S - dw) * 0.5f, (S - dh) * 0.5f, dw, dh,
                                      0.f, 0.f, static_cast<float>(S), static_cast<float>(S), 0.f);
                }
                done.rgba = std::move(out);
                done.hasRealCover = true;
            } else {
                done.rgba = bakeSquareIconTexture(job.game, fontFallback);
                done.hasRealCover = !job.game.isXci();
            }
            done.w = kIconSize;
            done.h = kIconSize;
            done.accentColor = extractDominantAccentColor(done.rgba.data(), kIconSize, kIconSize);
        }

        if (!m_stop.load(std::memory_order_acquire) &&
            done.gen == m_gen.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(m_queueMutex);
            m_done.push_back(std::move(done));
        }
    }

    if (fontFallback) TTF_CloseFont(fontFallback);
    if (fontCode) TTF_CloseFont(fontCode);
    if (fontSwitch) TTF_CloseFont(fontSwitch);
    if (fontSmall) TTF_CloseFont(fontSmall);
}

} // namespace xciflow
