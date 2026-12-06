#include "VitaArtCache.hpp"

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

namespace psvita {
namespace {

constexpr std::uint32_t kVgcbMagic = 0x56474342u;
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

struct VgcbMiniHeader {
    std::uint32_t magic;
    std::uint64_t package_id;
    std::uint64_t title_id;
    std::uint8_t  has_real_cover;
};
#pragma pack(pop)

inline std::uint8_t clampU8(int v) {
    return static_cast<std::uint8_t>(std::clamp(v, 0, 255));
}

inline void blendPixel(std::uint8_t* dst, std::uint8_t sr, std::uint8_t sg,
                       std::uint8_t sb, std::uint8_t sa) {
    if (sa == 0) return;
    if (sa == 255) {
        dst[0] = sr; dst[1] = sg; dst[2] = sb; dst[3] = 255;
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

void fillCirclePx(std::uint8_t* buf, int W, int H, float cx, float cy, float r,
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
            if (d > 0.8f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4,
                       cr, cg, cb, static_cast<std::uint8_t>(std::lround(ca * cov)));
        }
    }
}

void strokeRingPx(std::uint8_t* buf, int W, int H, float cx, float cy, float r, float thick,
                  std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const float halfT = thick * 0.5f;
    const int x0 = std::max(0, static_cast<int>(std::floor(cx - r - halfT - 2.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(cy - r - halfT - 2.f)));
    const int x1 = std::min(W - 1, static_cast<int>(std::ceil(cx + r + halfT + 2.f)));
    const int y1 = std::min(H - 1, static_cast<int>(std::ceil(cy + r + halfT + 2.f)));
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float dx = px + 0.5f - cx;
            const float dy = py + 0.5f - cy;
            const float d = std::abs(std::sqrt(dx * dx + dy * dy) - r) - halfT;
            if (d > 0.8f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4,
                       cr, cg, cb, static_cast<std::uint8_t>(std::lround(ca * cov)));
        }
    }
}

void fillRoundedRectPx(std::uint8_t* buf, int W, int H,
                       float x, float y, float w, float h, float r,
                       std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const float cx = x + w * 0.5f;
    const float cy = y + h * 0.5f;
    const float hx = w * 0.5f;
    const float hy = h * 0.5f;
    const float rr = std::min(r, std::min(hx, hy));
    const int x0 = std::max(0, static_cast<int>(std::floor(x - 1.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(y - 1.f)));
    const int x1 = std::min(W - 1, static_cast<int>(std::ceil(x + w + 1.f)));
    const int y1 = std::min(H - 1, static_cast<int>(std::ceil(y + h + 1.f)));
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float qx = std::abs(px + 0.5f - cx) - (hx - rr);
            const float qy = std::abs(py + 0.5f - cy) - (hy - rr);
            const float ox = std::max(qx, 0.f);
            const float oy = std::max(qy, 0.f);
            const float d = std::sqrt(ox * ox + oy * oy) + std::min(std::max(qx, qy), 0.f) - rr;
            if (d > 0.8f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4,
                       cr, cg, cb, static_cast<std::uint8_t>(std::lround(ca * cov)));
        }
    }
}

void strokeSegmentPx(std::uint8_t* buf, int W, int H,
                     float x0, float y0, float x1, float y1, float thick,
                     std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const float halfT = thick * 0.5f;
    const int bx0 = std::max(0, static_cast<int>(std::floor(std::min(x0, x1) - halfT - 2.f)));
    const int by0 = std::max(0, static_cast<int>(std::floor(std::min(y0, y1) - halfT - 2.f)));
    const int bx1 = std::min(W - 1, static_cast<int>(std::ceil(std::max(x0, x1) + halfT + 2.f)));
    const int by1 = std::min(H - 1, static_cast<int>(std::ceil(std::max(y0, y1) + halfT + 2.f)));
    const float vx = x1 - x0;
    const float vy = y1 - y0;
    const float len2 = std::max(1e-5f, vx * vx + vy * vy);
    for (int py = by0; py <= by1; ++py) {
        for (int px = bx0; px <= bx1; ++px) {
            const float fx = px + 0.5f - x0;
            const float fy = py + 0.5f - y0;
            const float h = std::clamp((fx * vx + fy * vy) / len2, 0.f, 1.f);
            const float dx = fx - vx * h;
            const float dy = fy - vy * h;
            const float d = std::sqrt(dx * dx + dy * dy) - halfT;
            if (d > 0.8f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4,
                       cr, cg, cb, static_cast<std::uint8_t>(std::lround(ca * cov)));
        }
    }
}

void fillTrianglePx(std::uint8_t* buf, int W, int H,
                    float ax, float ay, float bx, float by, float cx, float cy,
                    std::uint8_t cr, std::uint8_t cg, std::uint8_t cb, std::uint8_t ca) {
    const int x0 = std::max(0, static_cast<int>(std::floor(std::min({ax, bx, cx}) - 1.f)));
    const int y0 = std::max(0, static_cast<int>(std::floor(std::min({ay, by, cy}) - 1.f)));
    const int x1 = std::min(W - 1, static_cast<int>(std::ceil(std::max({ax, bx, cx}) + 1.f)));
    const int y1 = std::min(H - 1, static_cast<int>(std::ceil(std::max({ay, by, cy}) + 1.f)));
    auto edge = [](float px, float py, float vx0, float vy0, float vx1, float vy1) -> float {
        const float dx = vx1 - vx0;
        const float dy = vy1 - vy0;
        const float len = std::max(1e-5f, std::sqrt(dx * dx + dy * dy));
        return ((px - vx0) * dy - (py - vy0) * dx) / len;
    };
    // Ensure interior points yield negative signed distance (d <= 0 inside triangle)
    const float orient = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
    const float sign = (orient >= 0.f) ? 1.f : -1.f;
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float fx = px + 0.5f;
            const float fy = py + 0.5f;
            const float d0 = sign * edge(fx, fy, ax, ay, bx, by);
            const float d1 = sign * edge(fx, fy, bx, by, cx, cy);
            const float d2 = sign * edge(fx, fy, cx, cy, ax, ay);
            const float d = std::max({d0, d1, d2});
            if (d > 0.8f) continue;
            const float cov = std::clamp(0.5f - d, 0.f, 1.f);
            blendPixel(buf + (static_cast<std::size_t>(py) * W + px) * 4,
                       cr, cg, cb, static_cast<std::uint8_t>(std::lround(ca * cov)));
        }
    }
}

void fillRadialGradientBg(std::uint8_t* buf, int S,
                          nxui::Color topCol, nxui::Color botCol, nxui::Color glowCol) {
    const float half = (S - 1) * 0.5f;
    for (int y = 0; y < S; ++y) {
        const float vy = static_cast<float>(y) / static_cast<float>(S - 1);
        for (int x = 0; x < S; ++x) {
            const float dx = (static_cast<float>(x) - half) / half;
            const float dy = (static_cast<float>(y) - half * 0.72f) / half;
            const float g = std::clamp(1.f - std::sqrt(dx * dx + dy * dy) * 0.85f, 0.f, 1.f);
            const float r = std::clamp(topCol.r + (botCol.r - topCol.r) * vy + glowCol.r * g * 0.35f, 0.f, 1.f);
            const float gr = std::clamp(topCol.g + (botCol.g - topCol.g) * vy + glowCol.g * g * 0.35f, 0.f, 1.f);
            const float b = std::clamp(topCol.b + (botCol.b - topCol.b) * vy + glowCol.b * g * 0.35f, 0.f, 1.f);
            const std::size_t idx = (static_cast<std::size_t>(y) * S + x) * 4;
            buf[idx + 0] = clampU8(static_cast<int>(r * 255.f));
            buf[idx + 1] = clampU8(static_cast<int>(gr * 255.f));
            buf[idx + 2] = clampU8(static_cast<int>(b * 255.f));
            buf[idx + 3] = 255;
        }
    }
}

std::vector<std::uint8_t> resizeCenterCropRgba(const std::uint8_t* src, int sw, int sh, int dstS) {
    std::vector<std::uint8_t> out(static_cast<std::size_t>(dstS) * dstS * 4, 255);
    if (!src || sw <= 0 || sh <= 0) return out;

    const int crop = std::min(sw, sh);
    const float offX = (sw - crop) * 0.5f;
    const float offY = (sh - crop) * 0.5f;
    const float scale = static_cast<float>(crop) / static_cast<float>(dstS);

    for (int y = 0; y < dstS; ++y) {
        const float fy = offY + (y + 0.5f) * scale - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, sh - 1);
        const int y1 = std::min(sh - 1, y0 + 1);
        const float wy = std::clamp(fy - y0, 0.f, 1.f);

        for (int x = 0; x < dstS; ++x) {
            const float fx = offX + (x + 0.5f) * scale - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, sw - 1);
            const int x1 = std::min(sw - 1, x0 + 1);
            const float wx = std::clamp(fx - x0, 0.f, 1.f);

            const std::uint8_t* p00 = src + (static_cast<std::size_t>(y0) * sw + x0) * 4;
            const std::uint8_t* p10 = src + (static_cast<std::size_t>(y0) * sw + x1) * 4;
            const std::uint8_t* p01 = src + (static_cast<std::size_t>(y1) * sw + x0) * 4;
            const std::uint8_t* p11 = src + (static_cast<std::size_t>(y1) * sw + x1) * 4;

            std::uint8_t* dst = out.data() + (static_cast<std::size_t>(y) * dstS + x) * 4;
            for (int c = 0; c < 4; ++c) {
                const float top = p00[c] * (1.f - wx) + p10[c] * wx;
                const float bot = p01[c] * (1.f - wx) + p11[c] * wx;
                dst[c] = clampU8(static_cast<int>(std::lround(top * (1.f - wy) + bot * wy)));
            }
        }
    }
    return out;
}

// Bakes true 3D PlayStation Vita spherical projection + Blinn-Phong diffuse shading +
// spherical AO + glossy glass dome specular + bottom caustic refraction directly into a 256x256 bubble.
// Runs once per icon on the background worker thread -> zero extra GPU cost at 60 FPS!
std::vector<std::uint8_t> bakeVita3DSphere(const std::vector<std::uint8_t>& src, int S) {
    if (src.size() < static_cast<std::size_t>(S) * S * 4u) return src;
    std::vector<std::uint8_t> out(static_cast<std::size_t>(S) * S * 4u, 0);
    const float half = (S - 1) * 0.5f;
    constexpr float kHalfPi = 1.57079632679f;

    // Normalized key light from upper-left-front and Blinn-Phong half-vector (view = (0,0,1))
    constexpr float lx = -0.305f, ly = -0.488f, lz = 0.818f;
    constexpr float hx = -0.167f, hy = -0.268f, hz = 0.949f;

    for (int y = 0; y < S; ++y) {
        const float ny = (static_cast<float>(y) - half) / half;
        for (int x = 0; x < S; ++x) {
            const float nx = (static_cast<float>(x) - half) / half;
            const float r2 = nx * nx + ny * ny;
            const float r = std::sqrt(r2);
            if (r > 1.02f) continue;

            const float rc = std::min(r, 1.0f);
            const float nz = std::sqrt(std::max(0.f, 1.0f - rc * rc));

            // 1. Spherical 3D dome lens projection (artwork curves around the hemisphere!)
            float sx = nx, sy = ny;
            if (rc > 1e-4f) {
                const float rCurved = std::asin(rc) / kHalfPi;
                const float rSrc = (rc * 0.42f + rCurved * 0.58f) * 0.97f;
                const float ratio = rSrc / rc;
                sx = nx * ratio;
                sy = ny * ratio;
            }

            // Bilinear sample from flat square artwork
            const float fx = std::clamp((sx + 1.f) * half, 0.f, static_cast<float>(S - 1));
            const float fy = std::clamp((sy + 1.f) * half, 0.f, static_cast<float>(S - 1));
            const int x0 = static_cast<int>(std::floor(fx));
            const int y0 = static_cast<int>(std::floor(fy));
            const int x1 = std::min(S - 1, x0 + 1);
            const int y1 = std::min(S - 1, y0 + 1);
            const float wx = fx - x0;
            const float wy = fy - y0;

            const std::uint8_t* p00 = src.data() + (static_cast<std::size_t>(y0) * S + x0) * 4;
            const std::uint8_t* p10 = src.data() + (static_cast<std::size_t>(y0) * S + x1) * 4;
            const std::uint8_t* p01 = src.data() + (static_cast<std::size_t>(y1) * S + x0) * 4;
            const std::uint8_t* p11 = src.data() + (static_cast<std::size_t>(y1) * S + x1) * 4;

            float col[3]{};
            for (int c = 0; c < 3; ++c) {
                const float top = p00[c] * (1.f - wx) + p10[c] * wx;
                const float bot = p01[c] * (1.f - wx) + p11[c] * wx;
                col[c] = (top * (1.f - wy) + bot * wy) * (1.f / 255.f);
            }

            // 2. True 3D directional diffuse + spherical curvature AO (multiplicative depth!)
            const float ndotl = std::clamp(nx * lx + ny * ly + nz * lz, 0.f, 1.f);
            const float diffuse = 0.42f + 0.66f * std::pow(ndotl, 0.76f);
            const float sphereAo = 0.56f + 0.44f * std::pow(nz, 0.52f);
            const float shade = diffuse * sphereAo;
            for (int c = 0; c < 3; ++c) {
                col[c] = std::clamp(col[c] * shade, 0.f, 1.f);
            }

            // 3. Glossy PlayStation Vita glass dome highlight (curved upper specular glaze)
            float domeSpec = 0.f;
            {
                const float gx = (nx + 0.10f) / 0.66f;
                const float gy = (ny + 0.48f) / 0.33f;
                const float gd = std::sqrt(gx * gx + gy * gy);
                if (gd < 1.f && ny < 0.08f) {
                    const float fall = std::pow(1.f - gd, 1.30f);
                    domeSpec = fall * std::clamp(0.42f - ny * 0.75f, 0.f, 1.f) * 0.50f;
                }
            }

            // 4. Crisp Blinn-Phong jewel specular peak
            const float ndoth = std::clamp(nx * hx + ny * hy + nz * hz, 0.f, 1.f);
            const float phongSpec = std::pow(ndoth, 34.f) * 0.36f;

            // 5. Lower translucent caustic light refraction inside bottom curvature
            float caustic = 0.f;
            {
                const float bx = (nx - 0.05f) / 0.68f;
                const float by = (ny - 0.72f) / 0.22f;
                const float bd = std::sqrt(bx * bx + by * by);
                if (bd < 1.f) {
                    caustic = std::pow(1.f - bd, 1.65f) * 0.28f;
                }
            }

            // 6. Delicate glassy Fresnel rim catchlight on upper-left arc
            const float fresnel = std::pow(1.f - nz, 3.0f)
                                * std::clamp(0.48f - 0.45f * ny - 0.35f * nx, 0.f, 1.f) * 0.36f;

            // Screen-blend glossy highlights so whites gleam without washing darks to grey
            const float specR = std::clamp(domeSpec + phongSpec + fresnel + caustic * 0.86f, 0.f, 0.86f);
            const float specG = std::clamp(domeSpec + phongSpec + fresnel + caustic * 0.95f, 0.f, 0.86f);
            const float specB = std::clamp(domeSpec + phongSpec + fresnel + caustic * 1.00f, 0.f, 0.88f);
            col[0] = 1.f - (1.f - col[0]) * (1.f - specR);
            col[1] = 1.f - (1.f - col[1]) * (1.f - specG);
            col[2] = 1.f - (1.f - col[2]) * (1.f - specB);

            const std::size_t idx = (static_cast<std::size_t>(y) * S + x) * 4;
            out[idx + 0] = clampU8(static_cast<int>(std::lround(col[0] * 255.f)));
            out[idx + 1] = clampU8(static_cast<int>(std::lround(col[1] * 255.f)));
            out[idx + 2] = clampU8(static_cast<int>(std::lround(col[2] * 255.f)));
            out[idx + 3] = 255;
        }
    }
    return out;
}

nxui::Color extractAccentColor(const std::uint8_t* rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) return {0.14f, 0.58f, 0.96f, 1.f};
    double sumR = 0.0, sumG = 0.0, sumB = 0.0, weightSum = 0.0;
    const int step = std::max(1, w / 32);
    for (int y = h / 6; y < (h * 5) / 6; y += step) {
        for (int x = w / 6; x < (w * 5) / 6; x += step) {
            const std::uint8_t* p = rgba + (static_cast<std::size_t>(y) * w + x) * 4;
            if (p[3] < 128) continue;
            const float r = p[0] / 255.f;
            const float g = p[1] / 255.f;
            const float b = p[2] / 255.f;
            const float maxC = std::max({r, g, b});
            const float minC = std::min({r, g, b});
            const float sat = (maxC > 1e-4f) ? (maxC - minC) / maxC : 0.f;
            const float wgt = 0.20f + sat * sat * 2.5f * (0.35f + 0.65f * maxC);
            sumR += r * wgt;
            sumG += g * wgt;
            sumB += b * wgt;
            weightSum += wgt;
        }
    }
    if (weightSum < 1e-4) return {0.14f, 0.58f, 0.96f, 1.f};
    float r = static_cast<float>(sumR / weightSum);
    float g = static_cast<float>(sumG / weightSum);
    float b = static_cast<float>(sumB / weightSum);
    // Boost vibrancy gently so LiveArea cards look rich and colorful
    const float avg = (r + g + b) / 3.f;
    r = std::clamp(avg + (r - avg) * 1.28f, 0.08f, 0.96f);
    g = std::clamp(avg + (g - avg) * 1.28f, 0.08f, 0.96f);
    b = std::clamp(avg + (b - avg) * 1.28f, 0.08f, 0.96f);
    return {r, g, b, 1.f};
}

bool loadVgcbCover(const std::string& path, std::vector<std::uint8_t>& outRgba, int& outW, int& outH) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    VgcbDiskHeader hdr{};
    if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr.magic != kVgcbMagic || hdr.has_real_cover == 0) {
        std::fclose(f);
        return false;
    }
    constexpr std::size_t kBytes = static_cast<std::size_t>(VGC_V2_COVER_SIZE) * VGC_V2_COVER_SIZE * 4u;
    std::vector<std::uint8_t> buf(kBytes);
    const std::size_t rb = std::fread(buf.data(), 1, kBytes, f);
    std::fclose(f);
    if (rb != kBytes) return false;
    outRgba = std::move(buf);
    outW = VGC_V2_COVER_SIZE;
    outH = VGC_V2_COVER_SIZE;
    return true;
}

bool loadEncodedImageFromFile(const std::string& path, std::vector<std::uint8_t>& outRgba, int& outW, int& outH) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz <= 0 || sz >= (2 * 1024 * 1024)) return false;
    std::vector<std::uint8_t> enc(static_cast<std::size_t>(sz));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(enc.data()), sz)) return false;
    int iw = 0, ih = 0, ch = 0;
    if (!stbi_info_from_memory(enc.data(), static_cast<int>(enc.size()), &iw, &ih, &ch) ||
        !nxui::image::sizeAllowed(iw, ih, "psvita-art")) {
        return false;
    }
    unsigned char* px = stbi_load_from_memory(enc.data(), static_cast<int>(enc.size()), &iw, &ih, &ch, 4);
    if (!px) return false;
    outRgba.assign(px, px + static_cast<std::size_t>(iw) * ih * 4);
    outW = iw;
    outH = ih;
    stbi_image_free(px);
    return true;
}

void buildVgcbIndex(std::unordered_map<std::uint64_t, std::string>& byTid,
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
            if (mini.title_id != 0) byTid.emplace(mini.title_id & ~0xFFFULL, fullPath);
            if (mini.package_id != 0) byPkg.emplace(mini.package_id, fullPath);
        }
    }
    closedir(d);
}

// Procedurally renders iconic PS Vita system bubbles (Settings gears, Joy-Con, Wave Palette, Themes, Rescan)
std::vector<std::uint8_t> bakeSystemBubble(std::uint64_t id, nxui::Color& outAccent) {
    constexpr int S = VitaArtCache::kBubbleSize;
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(S) * S * 4, 255);
    const float c = S * 0.5f;

    if (id == kSysBubbleSettings) {
        // Classic PS Vita Settings bubble: deep steel-blue gradient + metallic silver gear
        outAccent = {0.14f, 0.56f, 0.94f, 1.f};
        fillRadialGradientBg(buf.data(), S, {0.12f, 0.42f, 0.78f, 1.f},
                             {0.05f, 0.16f, 0.36f, 1.f}, {0.35f, 0.75f, 1.f, 1.f});
        // Gear teeth (8 teeth)
        for (int t = 0; t < 8; ++t) {
            const float ang = t * 3.14159265f / 4.f;
            const float tx = c + std::cos(ang) * 56.f;
            const float ty = c + std::sin(ang) * 56.f;
            fillCirclePx(buf.data(), S, S, tx, ty + 3.f, 14.f, 12, 28, 56, 120);
            fillCirclePx(buf.data(), S, S, tx, ty, 13.f, 232, 240, 250, 255);
        }
        fillCirclePx(buf.data(), S, S, c, c + 4.f, 52.f, 10, 24, 52, 115);
        fillCirclePx(buf.data(), S, S, c, c, 50.f, 238, 244, 252, 255);
        strokeRingPx(buf.data(), S, S, c, c, 36.f, 6.f, 182, 198, 218, 220);
        fillCirclePx(buf.data(), S, S, c, c, 21.f, 24, 72, 138, 255);
        strokeRingPx(buf.data(), S, S, c, c, 21.f, 3.f, 255, 255, 255, 190);
    } else if (id == kSysBubbleControllers) {
        // Emerald-mint bubble + minimalist Joy-Con silhouette
        outAccent = {0.10f, 0.76f, 0.54f, 1.f};
        fillRadialGradientBg(buf.data(), S, {0.09f, 0.64f, 0.48f, 1.f},
                             {0.03f, 0.28f, 0.24f, 1.f}, {0.35f, 0.96f, 0.74f, 1.f});
        // Left & Right Joy-Con halves
        fillRoundedRectPx(buf.data(), S, S, c - 60.f, c - 56.f, 46.f, 112.f, 22.f, 14, 54, 44, 120);
        fillRoundedRectPx(buf.data(), S, S, c + 14.f, c - 56.f, 46.f, 112.f, 22.f, 14, 54, 44, 120);
        fillRoundedRectPx(buf.data(), S, S, c - 60.f, c - 60.f, 46.f, 112.f, 22.f, 236, 252, 248, 255);
        fillRoundedRectPx(buf.data(), S, S, c + 14.f, c - 60.f, 46.f, 112.f, 22.f, 236, 252, 248, 255);
        // Sticks & buttons
        fillCirclePx(buf.data(), S, S, c - 37.f, c - 26.f, 11.f, 28, 120, 96, 255);
        fillCirclePx(buf.data(), S, S, c - 37.f, c + 16.f, 5.f, 28, 120, 96, 220);
        fillCirclePx(buf.data(), S, S, c - 48.f, c + 26.f, 5.f, 28, 120, 96, 220);
        fillCirclePx(buf.data(), S, S, c - 26.f, c + 26.f, 5.f, 28, 120, 96, 220);
        fillCirclePx(buf.data(), S, S, c - 37.f, c + 36.f, 5.f, 28, 120, 96, 220);

        fillCirclePx(buf.data(), S, S, c + 37.f, c + 14.f, 11.f, 28, 120, 96, 255);
        fillCirclePx(buf.data(), S, S, c + 37.f, c - 38.f, 5.f, 28, 120, 96, 220);
        fillCirclePx(buf.data(), S, S, c + 26.f, c - 28.f, 5.f, 28, 120, 96, 220);
        fillCirclePx(buf.data(), S, S, c + 48.f, c - 28.f, 5.f, 28, 120, 96, 220);
        fillCirclePx(buf.data(), S, S, c + 37.f, c - 18.f, 5.f, 28, 120, 96, 220);
    } else if (id == kSysBubbleWallpaper) {
        // Cosmos violet bubble + color droplet wave palette
        outAccent = {0.58f, 0.30f, 0.96f, 1.f};
        fillRadialGradientBg(buf.data(), S, {0.42f, 0.18f, 0.80f, 1.f},
                             {0.16f, 0.06f, 0.42f, 1.f}, {0.82f, 0.56f, 1.f, 1.f});
        fillCirclePx(buf.data(), S, S, c - 28.f, c - 16.f, 30.f, 80, 195, 255, 235);
        fillCirclePx(buf.data(), S, S, c + 26.f, c - 14.f, 30.f, 255, 118, 180, 235);
        fillCirclePx(buf.data(), S, S, c,        c + 26.f, 30.f, 110, 240, 185, 235);
        strokeRingPx(buf.data(), S, S, c, c, 64.f, 5.f, 255, 255, 255, 220);
    } else if (id == kSysBubbleThemes) {
        // Sunset coral bubble + stacked theme switcher tiles
        outAccent = {0.96f, 0.44f, 0.22f, 1.f};
        fillRadialGradientBg(buf.data(), S, {0.92f, 0.34f, 0.18f, 1.f},
                             {0.44f, 0.10f, 0.18f, 1.f}, {1.f, 0.72f, 0.36f, 1.f});
        fillRoundedRectPx(buf.data(), S, S, c - 60.f, c - 46.f, 76.f, 56.f, 12.f, 255, 236, 210, 180);
        fillRoundedRectPx(buf.data(), S, S, c - 36.f, c - 24.f, 76.f, 56.f, 12.f, 255, 245, 232, 220);
        fillRoundedRectPx(buf.data(), S, S, c - 14.f, c - 2.f,  76.f, 56.f, 12.f, 255, 255, 255, 255);
        fillCirclePx(buf.data(), S, S, c + 24.f, c + 26.f, 13.f, 235, 92, 56, 255);
    } else {
        // Cyan-aqua Rescan bubble + circular arrows
        outAccent = {0.08f, 0.72f, 0.90f, 1.f};
        fillRadialGradientBg(buf.data(), S, {0.06f, 0.58f, 0.80f, 1.f},
                             {0.02f, 0.22f, 0.42f, 1.f}, {0.42f, 0.94f, 1.f, 1.f});
        strokeRingPx(buf.data(), S, S, c, c, 46.f, 12.f, 242, 252, 255, 255);
        // Gap cutouts + arrowheads
        fillCirclePx(buf.data(), S, S, c + 46.f, c - 6.f, 14.f, 242, 252, 255, 255);
        fillCirclePx(buf.data(), S, S, c - 46.f, c + 6.f, 14.f, 242, 252, 255, 255);
    }
    return buf;
}

std::vector<std::uint8_t> bakeFallbackBubble(const cards::Game& g, TTF_Font* font, nxui::Color& outAccent) {
    constexpr int S = VitaArtCache::kBubbleSize;
    std::vector<std::uint8_t> buf(static_cast<std::size_t>(S) * S * 4, 255);

    const std::uint64_t h = g.id ^ (g.id >> 17) ^ 0x9E3779B97F4A7C15ULL;
    const float hue = static_cast<float>(h % 360ULL);
    auto hsv = [](float hd, float s, float v) -> nxui::Color {
        const float c = v * s;
        const float x = c * (1.f - std::abs(std::fmod(hd / 60.f, 2.f) - 1.f));
        const float m = v - c;
        float r = 0, gr = 0, b = 0;
        if (hd < 60.f) { r = c; gr = x; }
        else if (hd < 120.f) { r = x; gr = c; }
        else if (hd < 180.f) { gr = c; b = x; }
        else if (hd < 240.f) { gr = x; b = c; }
        else if (hd < 300.f) { r = x; b = c; }
        else { r = c; b = x; }
        return {r + m, gr + m, b + m, 1.f};
    };

    const nxui::Color topC = hsv(hue, 0.72f, 0.82f);
    const nxui::Color botC = hsv(std::fmod(hue + 28.f, 360.f), 0.82f, 0.34f);
    outAccent = topC;
    fillRadialGradientBg(buf.data(), S, topC, botC, {1.f, 1.f, 1.f, 1.f});

    // Draw first 2 initials centered cleanly
    if (font && !g.name.empty()) {
        std::string mono;
        for (char ch : g.name) {
            if (std::isalnum(static_cast<unsigned char>(ch))) {
                mono.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(ch))));
                if (mono.size() >= 2) break;
            }
        }
        if (mono.empty()) mono = "?";
        SDL_Color white{255, 255, 255, 255};
        if (SDL_Surface* surf = TTF_RenderUTF8_Blended(font, mono.c_str(), white)) {
            SDL_Surface* rgba = SDL_ConvertSurfaceFormat(surf, SDL_PIXELFORMAT_RGBA32, 0);
            SDL_FreeSurface(surf);
            if (rgba) {
                const int ox = (S - rgba->w) / 2;
                const int oy = (S - rgba->h) / 2;
                const auto* sp = static_cast<const std::uint8_t*>(rgba->pixels);
                for (int y = 0; y < rgba->h; ++y) {
                    const int dy = oy + y;
                    if (dy < 0 || dy >= S) continue;
                    for (int x = 0; x < rgba->w; ++x) {
                        const int dx = ox + x;
                        if (dx < 0 || dx >= S) continue;
                        const std::uint8_t* p = sp + static_cast<std::size_t>(y) * rgba->pitch + x * 4;
                        blendPixel(buf.data() + (static_cast<std::size_t>(dy) * S + dx) * 4,
                                   p[0], p[1], p[2], p[3]);
                    }
                }
                SDL_FreeSurface(rgba);
            }
        }
    }
    return buf;
}

} // namespace

VitaArtCache::~VitaArtCache() {
    stop();
}

void VitaArtCache::initSharedTextures(nxui::GpuDevice& gpu, nxui::Renderer& ren) {
    // 1. Pre-bake subtle pure-white dynamic glass glint overlay (used for subtle live shimmer on top of baked 3D spheres)
    if (!m_glassDomeTex.valid()) {
        constexpr int S = 256;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(S) * S * 4, 0);
        const float half = (S - 1) * 0.5f;

        for (int y = 0; y < S; ++y) {
            const float ny = (static_cast<float>(y) - half) / half;
            for (int x = 0; x < S; ++x) {
                const float nx = (static_cast<float>(x) - half) / half;
                const float r = std::sqrt(nx * nx + ny * ny);
                if (r > 1.0f) continue;

                const float mask = std::clamp((1.0f - r) * 56.f, 0.f, 1.f);
                // Crisp pure-white curved upper bevel glint (zero grey washout!)
                float glint = 0.f;
                const float gx = (nx + 0.16f) / 0.52f;
                const float gy = (ny + 0.56f) / 0.22f;
                const float gd = std::sqrt(gx * gx + gy * gy);
                if (gd < 1.0f && ny < -0.15f) {
                    glint = std::pow(1.0f - gd, 1.8f) * 0.26f;
                }
                if (r > 0.93f && r < 0.992f && ny < 0.10f) {
                    const float bell = 1.f - std::abs((r - 0.960f) / 0.032f);
                    glint = std::max(glint, std::clamp(bell, 0.f, 1.f) * std::clamp(0.25f - ny * 0.7f, 0.f, 1.f) * 0.24f);
                }
                const std::size_t idx = (static_cast<std::size_t>(y) * S + x) * 4;
                px[idx + 0] = 255;
                px[idx + 1] = 255;
                px[idx + 2] = 255;
                px[idx + 3] = clampU8(static_cast<int>(std::lround(glint * mask * 255.f)));
            }
        }
        m_glassDomeTex.loadFromPixels(gpu, ren, px.data(), S, S);
    }

    // 2. Pre-bake soft 128x128 radial drop shadow texture
    if (!m_softShadowTex.valid()) {
        constexpr int S = 128;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(S) * S * 4, 0);
        const float half = (S - 1) * 0.5f;
        for (int y = 0; y < S; ++y) {
            const float dy = (static_cast<float>(y) - half) / half;
            for (int x = 0; x < S; ++x) {
                const float dx = (static_cast<float>(x) - half) / half;
                const float r = std::sqrt(dx * dx + dy * dy);
                if (r >= 1.0f) continue;
                const float a = std::pow(1.0f - r, 2.15f) * 0.62f;
                const std::size_t idx = (static_cast<std::size_t>(y) * S + x) * 4;
                px[idx + 0] = 4;
                px[idx + 1] = 10;
                px[idx + 2] = 24;
                px[idx + 3] = clampU8(static_cast<int>(std::lround(a * 255.f)));
            }
        }
        m_softShadowTex.loadFromPixels(gpu, ren, px.data(), S, S);
    }

    // 3. Pre-bake 256x256 PS Vita 3D Sphere Back Face matching HTML .sphere-face.back + .back-emblem
    if (!m_sphereBackTex.valid()) {
        constexpr int S = 256;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(S) * S * 4, 0);
        const float half = (S - 1) * 0.5f;
        const float gx0 = S * 0.35f;
        const float gy0 = S * 0.30f;

        // Radial gradient #7ce8ff (0%) -> #0066cc (55%) -> #002359 (100%)
        for (int y = 0; y < S; ++y) {
            const float ny = (static_cast<float>(y) - half) / half;
            for (int x = 0; x < S; ++x) {
                const float nx = (static_cast<float>(x) - half) / half;
                const float r = std::sqrt(nx * nx + ny * ny);
                if (r > 1.0f) continue;
                const float mask = std::clamp((1.0f - r) * 56.f, 0.f, 1.f);

                const float dx = (x - gx0) / (S * 0.72f);
                const float dy = (y - gy0) / (S * 0.72f);
                const float gd = std::clamp(std::sqrt(dx * dx + dy * dy), 0.f, 1.f);

                float cr, cg, cb;
                if (gd < 0.55f) {
                    const float u = gd / 0.55f;
                    cr = (124.f + (0.f - 124.f) * u) / 255.f;
                    cg = (232.f + (102.f - 232.f) * u) / 255.f;
                    cb = (255.f + (204.f - 255.f) * u) / 255.f;
                } else {
                    const float u = (gd - 0.55f) / 0.45f;
                    cr = 0.f;
                    cg = (102.f + (35.f - 102.f) * u) / 255.f;
                    cb = (204.f + (89.f - 204.f) * u) / 255.f;
                }

                // Upper glossy half-moon highlight (matching .sphere-face::before)
                if (ny < -0.05f) {
                    const float hx = nx / 0.74f;
                    const float hy = (ny + 0.54f) / 0.44f;
                    const float hd = hx * hx + hy * hy;
                    if (hd < 1.f) {
                        const float h = std::pow(1.f - hd, 1.4f) * 0.56f;
                        cr = std::min(1.f, cr + h);
                        cg = std::min(1.f, cg + h);
                        cb = std::min(1.f, cb + h);
                    }
                }

                // Soft central emblem radial glow
                if (r < 0.56f) {
                    const float eg = (1.f - r / 0.56f) * 0.22f;
                    cr = std::min(1.f, cr + eg);
                    cg = std::min(1.f, cg + eg);
                    cb = std::min(1.f, cb + eg);
                }

                const std::size_t idx = (static_cast<std::size_t>(y) * S + x) * 4;
                px[idx + 0] = clampU8(static_cast<int>(cr * 255.f));
                px[idx + 1] = clampU8(static_cast<int>(cg * 255.f));
                px[idx + 2] = clampU8(static_cast<int>(cb * 255.f));
                px[idx + 3] = clampU8(static_cast<int>(mask * 255.f));
            }
        }

        // Crisp glossy outer rim & central emblem ring (56% diameter)
        strokeRingPx(px.data(), S, S, half, half, half - 3.f, 4.5f, 255, 255, 255, 200);
        strokeRingPx(px.data(), S, S, half, half, S * 0.28f, 4.2f, 235, 250, 255, 175);

        // Bold crisp geometric "PS" monogram inside the back emblem
        // 'P' on left (x: 84..122, y: 94..162)
        strokeSegmentPx(px.data(), S, S, 88.f, 98.f, 88.f, 158.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 88.f, 98.f, 110.f, 98.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 88.f, 130.f, 110.f, 130.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 110.f, 98.f, 120.f, 108.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 120.f, 108.f, 120.f, 120.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 120.f, 120.f, 110.f, 130.f, 9.5f, 248, 253, 255, 240);
        // 'S' on right (x: 136..170, y: 94..162)
        strokeSegmentPx(px.data(), S, S, 168.f, 102.f, 148.f, 97.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 148.f, 97.f, 137.f, 108.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 137.f, 108.f, 144.f, 122.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 144.f, 122.f, 162.f, 132.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 162.f, 132.f, 169.f, 146.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 169.f, 146.f, 157.f, 158.f, 9.5f, 248, 253, 255, 240);
        strokeSegmentPx(px.data(), S, S, 157.f, 158.f, 136.f, 154.f, 9.5f, 248, 253, 255, 240);

        m_sphereBackTex.loadFromPixels(gpu, ren, px.data(), S, S);
    }

    // 4. Pre-bake crisp 64x64 glossy USB Trident Icon badge (for USB XCI bubbles)
    if (!m_usbBadgeTex.valid()) {
        constexpr int S = 64;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(S) * S * 4, 0);
        const float c = (S - 1) * 0.5f;

        // Glossy deep-sky circular badge
        for (int y = 0; y < S; ++y) {
            const float ny = (static_cast<float>(y) - c) / (c - 2.f);
            for (int x = 0; x < S; ++x) {
                const float nx = (static_cast<float>(x) - c) / (c - 2.f);
                const float r = std::sqrt(nx * nx + ny * ny);
                if (r > 1.04f) continue;
                const float cov = std::clamp((1.0f - r) * 18.f, 0.f, 1.f);
                const float vy = std::clamp((ny + 1.f) * 0.5f, 0.f, 1.f);
                float cr = 0.06f + (0.02f - 0.06f) * vy;
                float cg = 0.54f + (0.24f - 0.54f) * vy;
                float cb = 0.94f + (0.62f - 0.94f) * vy;
                // Glossy upper glass crescent
                if (ny < 0.0f) {
                    const float hx = nx / 0.72f;
                    const float hy = (ny + 0.54f) / 0.40f;
                    const float hd = hx * hx + hy * hy;
                    if (hd < 1.f) {
                        const float h = (1.f - hd) * 0.34f;
                        cr = std::min(1.f, cr + h);
                        cg = std::min(1.f, cg + h);
                        cb = std::min(1.f, cb + h);
                    }
                }
                const std::size_t idx = (static_cast<std::size_t>(y) * S + x) * 4;
                px[idx + 0] = clampU8(static_cast<int>(cr * 255.f));
                px[idx + 1] = clampU8(static_cast<int>(cg * 255.f));
                px[idx + 2] = clampU8(static_cast<int>(cb * 255.f));
                px[idx + 3] = clampU8(static_cast<int>(cov * 244.f));
            }
        }
        strokeRingPx(px.data(), S, S, c, c, c - 3.0f, 2.4f, 185, 240, 255, 235);

        // Universal USB Trident symbol in crisp pure white
        // Main vertical stem
        strokeSegmentPx(px.data(), S, S, 32.f, 17.f, 32.f, 47.f, 3.6f, 255, 255, 255, 255);
        // Bottom anchor circle
        fillCirclePx(px.data(), S, S, 32.f, 48.f, 5.2f, 255, 255, 255, 255);
        // Top arrowhead triangle
        fillTrianglePx(px.data(), S, S, 32.f, 10.5f, 26.2f, 19.5f, 37.8f, 19.5f, 255, 255, 255, 255);
        // Left branch -> circle
        strokeSegmentPx(px.data(), S, S, 32.f, 40.f, 20.5f, 32.f, 3.2f, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 20.5f, 32.f, 20.5f, 25.5f, 3.2f, 255, 255, 255, 255);
        fillCirclePx(px.data(), S, S, 20.5f, 24.5f, 3.8f, 255, 255, 255, 255);
        // Right branch -> square
        strokeSegmentPx(px.data(), S, S, 32.f, 35.f, 43.5f, 27.5f, 3.2f, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 43.5f, 27.5f, 43.5f, 22.f, 3.2f, 255, 255, 255, 255);
        fillRoundedRectPx(px.data(), S, S, 39.8f, 18.2f, 7.4f, 7.4f, 1.3f, 255, 255, 255, 255);

        m_usbBadgeTex.loadFromPixels(gpu, ren, px.data(), S, S);
    }

    // 5. Pre-bake crisp 64x64 glossy microSD Card Icon badge (for microSD XCI bubbles)
    if (!m_sdBadgeTex.valid()) {
        constexpr int S = 64;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(S) * S * 4, 0);
        const float c = (S - 1) * 0.5f;

        // Glossy deep-emerald/teal circular badge (instantly distinguishable from blue USB!)
        for (int y = 0; y < S; ++y) {
            const float ny = (static_cast<float>(y) - c) / (c - 2.f);
            for (int x = 0; x < S; ++x) {
                const float nx = (static_cast<float>(x) - c) / (c - 2.f);
                const float r = std::sqrt(nx * nx + ny * ny);
                if (r > 1.04f) continue;
                const float cov = std::clamp((1.0f - r) * 18.f, 0.f, 1.f);
                const float vy = std::clamp((ny + 1.f) * 0.5f, 0.f, 1.f);
                float cr = 0.05f + (0.02f - 0.05f) * vy;
                float cg = 0.56f + (0.28f - 0.56f) * vy;
                float cb = 0.44f + (0.26f - 0.44f) * vy;
                if (ny < 0.0f) {
                    const float hx = nx / 0.72f;
                    const float hy = (ny + 0.54f) / 0.40f;
                    const float hd = hx * hx + hy * hy;
                    if (hd < 1.f) {
                        const float h = (1.f - hd) * 0.34f;
                        cr = std::min(1.f, cr + h);
                        cg = std::min(1.f, cg + h);
                        cb = std::min(1.f, cb + h);
                    }
                }
                const std::size_t idx = (static_cast<std::size_t>(y) * S + x) * 4;
                px[idx + 0] = clampU8(static_cast<int>(cr * 255.f));
                px[idx + 1] = clampU8(static_cast<int>(cg * 255.f));
                px[idx + 2] = clampU8(static_cast<int>(cb * 255.f));
                px[idx + 3] = clampU8(static_cast<int>(cov * 244.f));
            }
        }
        strokeRingPx(px.data(), S, S, c, c, c - 3.0f, 2.4f, 175, 255, 224, 235);

        // Universal microSD Card silhouette (notched top-right corner + side step + gold pins)
        // Upper narrow body
        fillRoundedRectPx(px.data(), S, S, 19.f, 14.f, 22.f, 20.f, 2.8f, 255, 255, 255, 255);
        // Chamfer triangle transitioning to wider lower section on the right
        fillTrianglePx(px.data(), S, S, 41.f, 23.f, 45.f, 29.f, 41.f, 29.f, 255, 255, 255, 255);
        // Lower wider card body
        fillRoundedRectPx(px.data(), S, S, 19.f, 28.f, 26.f, 22.f, 2.8f, 255, 255, 255, 255);
        // Inner lower decorative microSD grip bar
        fillRoundedRectPx(px.data(), S, S, 23.f, 39.f, 18.f, 4.5f, 1.5f, 18, 118, 92, 165);
        // 4 crisp golden-amber microSD contact pins along top edge
        for (int p = 0; p < 4; ++p) {
            fillRoundedRectPx(px.data(), S, S, 21.8f + p * 4.4f, 17.5f, 2.5f, 8.0f, 0.8f, 248, 192, 54, 255);
        }

        m_sdBadgeTex.loadFromPixels(gpu, ren, px.data(), S, S);
    }

    // 6. Pre-bake crisp 64x64 pure-white outline microSD icon (tintable at runtime by Wave color)
    if (!m_sdOutlineIconTex.valid()) {
        constexpr int S = 64;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(S) * S * 4, 0);
        constexpr float t = 4.4f;
        // Card perimeter: left, bottom, right (lower + subtle notch + upper), top-right chamfer, top
        strokeSegmentPx(px.data(), S, S, 16.f, 11.f, 16.f, 53.f, t, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 16.f, 53.f, 48.f, 53.f, t, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 48.f, 53.f, 48.f, 36.f, t, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 48.f, 36.f, 45.f, 33.f, t, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 45.f, 33.f, 48.f, 30.f, t, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 48.f, 30.f, 48.f, 20.f, t, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 48.f, 20.f, 39.f, 11.f, t, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 39.f, 11.f, 16.f, 11.f, t, 255, 255, 255, 255);
        // 3 clean vertical contact pin ticks near the upper interior
        strokeSegmentPx(px.data(), S, S, 23.5f, 18.f, 23.5f, 26.f, 3.2f, 255, 255, 255, 235);
        strokeSegmentPx(px.data(), S, S, 29.5f, 18.f, 29.5f, 26.f, 3.2f, 255, 255, 255, 235);
        strokeSegmentPx(px.data(), S, S, 35.5f, 18.f, 35.5f, 26.f, 3.2f, 255, 255, 255, 235);
        m_sdOutlineIconTex.loadFromPixels(gpu, ren, px.data(), S, S);
    }

    // 7. Pre-bake crisp 64x64 pure-white outline USB trident icon (tintable at runtime by Wave color)
    if (!m_usbOutlineIconTex.valid()) {
        constexpr int S = 64;
        std::vector<std::uint8_t> px(static_cast<std::size_t>(S) * S * 4, 0);
        constexpr float t = 4.4f;
        // Central vertical stem
        strokeSegmentPx(px.data(), S, S, 32.f, 16.f, 32.f, 46.f, t, 255, 255, 255, 255);
        // Bottom anchor ring (hollow circle matching sleek glowing USB icon)
        strokeRingPx(px.data(), S, S, 32.f, 51.f, 5.2f, 4.0f, 255, 255, 255, 255);
        // Top arrowhead triangle
        fillTrianglePx(px.data(), S, S, 32.f, 7.5f, 24.5f, 18.5f, 39.5f, 18.5f, 255, 255, 255, 255);
        // Left branch -> circle
        strokeSegmentPx(px.data(), S, S, 32.f, 40.f, 18.f, 31.f, 3.8f, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 18.f, 31.f, 18.f, 25.f, 3.8f, 255, 255, 255, 255);
        fillCirclePx(px.data(), S, S, 18.f, 23.5f, 4.6f, 255, 255, 255, 255);
        // Right branch -> square
        strokeSegmentPx(px.data(), S, S, 32.f, 34.f, 46.f, 26.f, 3.8f, 255, 255, 255, 255);
        strokeSegmentPx(px.data(), S, S, 46.f, 26.f, 46.f, 20.5f, 3.8f, 255, 255, 255, 255);
        fillRoundedRectPx(px.data(), S, S, 41.5f, 16.f, 9.0f, 9.0f, 1.6f, 255, 255, 255, 255);
        m_usbOutlineIconTex.loadFromPixels(gpu, ren, px.data(), S, S);
    }
}

void VitaArtCache::start(cards::XciManager* xci, const std::string& fontPath) {
    // Stop any previous worker & clear dynamic entries WITHOUT destroying shared GPU textures
    // (m_glassDomeTex, m_softShadowTex, m_sphereBackTex, m_usbBadgeTex, m_sdBadgeTex).
    m_stop.store(true, std::memory_order_release);
    m_queueCv.notify_all();
    if (m_worker.joinable()) m_worker.join();
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        m_jobs.clear();
        m_done.clear();
    }
    m_entries.clear();
    m_vramUsed = 0;

    m_xci = xci;
    m_fontPath = fontPath;
    m_stop.store(false, std::memory_order_release);
    m_worker = std::thread(&VitaArtCache::workerLoop, this);
}

void VitaArtCache::stop() {
    m_stop.store(true, std::memory_order_release);
    m_queueCv.notify_all();
    if (m_worker.joinable()) m_worker.join();
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        m_jobs.clear();
        m_done.clear();
    }
    m_entries.clear();
    m_vramUsed = 0;
    m_glassDomeTex = nxui::Texture{};
    m_softShadowTex = nxui::Texture{};
    m_sphereBackTex = nxui::Texture{};
    m_usbBadgeTex = nxui::Texture{};
    m_sdBadgeTex = nxui::Texture{};
    m_sdOutlineIconTex = nxui::Texture{};
    m_usbOutlineIconTex = nxui::Texture{};
}

void VitaArtCache::invalidateXci() {
    m_gen.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lk(m_queueMutex);
        m_jobs.clear();
        m_done.clear();
    }
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (it->second.isXci) {
            m_vramUsed = (m_vramUsed >= it->second.bytes) ? (m_vramUsed - it->second.bytes) : 0;
            it = m_entries.erase(it);
        } else {
            ++it;
        }
    }
}

void VitaArtCache::invalidateFallbackXci() {
    for (auto it = m_entries.begin(); it != m_entries.end();) {
        if (it->second.isXci && !it->second.hasRealCover) {
            m_vramUsed = (m_vramUsed >= it->second.bytes) ? (m_vramUsed - it->second.bytes) : 0;
            it = m_entries.erase(it);
        } else {
            ++it;
        }
    }
}

void VitaArtCache::prefetch(const std::vector<cards::Game>& items, int focusIndex, int windowRadius) {
    if (items.empty()) return;
    const int n = static_cast<int>(items.size());
    focusIndex = std::clamp(focusIndex, 0, n - 1);

    std::vector<std::pair<int, int>> order;
    order.reserve(static_cast<std::size_t>(windowRadius * 2 + 1));
    for (int d = -windowRadius; d <= windowRadius; ++d) {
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
            auto& entry = m_entries[g.id];
            entry.lastTouch = ++m_touchSerial;
            if (entry.tex || entry.requested) continue;
            entry.requested = true;
            entry.isXci = g.isXci();
            m_jobs.push_back(Job{g, dist, curGen});
            pushed = true;
        }
        if (pushed && m_jobs.size() > 1) {
            std::stable_sort(m_jobs.begin(), m_jobs.end(),
                             [](const Job& a, const Job& b) { return a.priority < b.priority; });
        }
    }
    if (pushed) m_queueCv.notify_one();
}

void VitaArtCache::evictIfNeeded(std::uint64_t incomingBytes) {
    while (m_vramUsed + incomingBytes > kVramBudgetBytes && !m_entries.empty()) {
        auto victim = m_entries.end();
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if (!it->second.tex || isSystemBubbleId(it->first)) continue;
            if (victim == m_entries.end() || it->second.lastTouch < victim->second.lastTouch) {
                victim = it;
            }
        }
        if (victim == m_entries.end()) break;
        m_vramUsed = (m_vramUsed >= victim->second.bytes) ? (m_vramUsed - victim->second.bytes) : 0;
        m_entries.erase(victim);
    }
}

bool VitaArtCache::pumpUploads(nxui::GpuDevice& gpu, nxui::Renderer& ren, float nowSec, int maxPerFrame) {
    bool uploaded = false;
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

        const std::uint64_t approxBytes = static_cast<std::uint64_t>(item.w) * item.h * 4ull;
        evictIfNeeded(approxBytes);

        auto tex = std::make_unique<nxui::Texture>();
        if (tex->loadFromPixels(gpu, ren, item.rgba.data(), item.w, item.h)) {
            auto& entry = m_entries[item.id];
            if (entry.tex && m_vramUsed >= entry.bytes) m_vramUsed -= entry.bytes;
            entry.bytes = tex->allocationSize() ? tex->allocationSize() : approxBytes;
            entry.tex = std::move(tex);
            entry.arrivedAt = nowSec;
            entry.lastTouch = ++m_touchSerial;
            entry.requested = true;
            entry.isXci = item.isXci;
            entry.hasRealCover = item.hasRealCover;
            entry.accentColor = item.accentColor;
            m_vramUsed += entry.bytes;
            nxui::Texture::noteUploaded();
            uploaded = true;
        }
    }
    return uploaded;
}

const nxui::Texture* VitaArtCache::find(std::uint64_t id, float nowSec, float& outFade) {
    auto it = m_entries.find(id);
    if (it == m_entries.end() || !it->second.tex || !it->second.tex->valid()) {
        outFade = 0.f;
        return nullptr;
    }
    it->second.lastTouch = ++m_touchSerial;
    outFade = std::clamp((nowSec - it->second.arrivedAt) / 0.16f, 0.f, 1.f);
    return it->second.tex.get();
}

bool VitaArtCache::findAccentColor(std::uint64_t id, nxui::Color& outColor) const {
    auto it = m_entries.find(id);
    if (it == m_entries.end() || !it->second.tex || !it->second.tex->valid()) return false;
    outColor = it->second.accentColor;
    return true;
}

void VitaArtCache::workerLoop() {
#ifdef __SWITCH__
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 1, 1u << 1);
#endif
    TTF_Font* fallbackFont = !m_fontPath.empty() ? TTF_OpenFont(m_fontPath.c_str(), 72) : nullptr;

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
        done.gen = job.gen;
        done.isXci = job.game.isXci();
        done.w = kBubbleSize;
        done.h = kBubbleSize;

        if (isSystemBubbleId(job.game.id)) {
            done.rgba = bakeSystemBubble(job.game.id, done.accentColor);
            done.hasRealCover = true;
        } else if (job.game.isXci()) {
            std::vector<std::uint8_t> raw;
            int cw = 0, ch = 0;

            bool got = (m_xci && m_xci->copyCoverRgba(job.game.xciPath, raw, cw, ch));
            if (!got && job.game.xciCoverKey != 0) {
                char path[256]{};
                std::snprintf(path, sizeof(path), "%s/K%016llX.vgcc",
                              kVgcbDir, static_cast<unsigned long long>(job.game.xciCoverKey));
                got = loadVgcbCover(path, raw, cw, ch);
            }
            if (!got) {
                if (!vgcbIndexed) {
                    vgcbIndexed = true;
                    buildVgcbIndex(vgcbByTid, vgcbByPkg);
                }
                if (job.game.xciTitleId != 0) {
                    const auto it = vgcbByTid.find(job.game.xciTitleId & ~0xFFFULL);
                    if (it != vgcbByTid.end()) got = loadVgcbCover(it->second, raw, cw, ch);
                }
                if (!got && job.game.xciPackageId != 0) {
                    const auto it = vgcbByPkg.find(job.game.xciPackageId);
                    if (it != vgcbByPkg.end()) got = loadVgcbCover(it->second, raw, cw, ch);
                }
            }
            if (!got && job.game.xciTitleId != 0) {
                const std::string jpgPath = std::string(switchu::control_cache::kCacheDir) + "/"
                    + switchu::control_cache::formatTitleId(job.game.xciTitleId) + ".jpg";
                got = loadEncodedImageFromFile(jpgPath, raw, cw, ch);
            }
            if (!got && !job.game.name.empty()) {
                const std::string customJpg = "sdmc:/switch/xci_loader/covers/" + job.game.name + ".jpg";
                got = loadEncodedImageFromFile(customJpg, raw, cw, ch);
            }

            if (got && !raw.empty()) {
                done.rgba = (cw == kBubbleSize && ch == kBubbleSize)
                    ? std::move(raw)
                    : resizeCenterCropRgba(raw.data(), cw, ch, kBubbleSize);
                done.hasRealCover = true;
                done.accentColor = extractAccentColor(done.rgba.data(), kBubbleSize, kBubbleSize);
            } else {
                done.rgba = bakeFallbackBubble(job.game, fallbackFont, done.accentColor);
                done.hasRealCover = false;
            }
        } else {
            // Installed HOS app or .nro homebrew icon
            const std::vector<std::uint8_t> encoded = cards::gameIcon(job.game);
            bool got = false;
            if (!encoded.empty()) {
                int iw = 0, ih = 0, ch = 0;
                if (stbi_info_from_memory(encoded.data(), static_cast<int>(encoded.size()), &iw, &ih, &ch) &&
                    nxui::image::sizeAllowed(iw, ih, "psvita-icon")) {
                    if (unsigned char* px = stbi_load_from_memory(encoded.data(),
                                                                  static_cast<int>(encoded.size()),
                                                                  &iw, &ih, &ch, 4)) {
                        done.rgba = (iw == kBubbleSize && ih == kBubbleSize)
                            ? std::vector<std::uint8_t>(px, px + static_cast<std::size_t>(iw) * ih * 4)
                            : resizeCenterCropRgba(px, iw, ih, kBubbleSize);
                        stbi_image_free(px);
                        got = true;
                    }
                }
            }
            if (got && !done.rgba.empty()) {
                done.hasRealCover = true;
                done.accentColor = extractAccentColor(done.rgba.data(), kBubbleSize, kBubbleSize);
            } else {
                done.rgba = bakeFallbackBubble(job.game, fallbackFont, done.accentColor);
                done.hasRealCover = false;
            }
        }

        // Apply true 3D PlayStation Vita spherical projection + Phong/Fresnel/specular baking to every bubble!
        if (!done.rgba.empty() && done.w == kBubbleSize && done.h == kBubbleSize) {
            done.rgba = bakeVita3DSphere(done.rgba, kBubbleSize);
        }

        if (!m_stop.load(std::memory_order_acquire) &&
            done.gen == m_gen.load(std::memory_order_acquire)) {
            std::lock_guard<std::mutex> lk(m_queueMutex);
            m_done.push_back(std::move(done));
        }
    }

    if (fallbackFont) TTF_CloseFont(fallbackFont);
}

} // namespace psvita
