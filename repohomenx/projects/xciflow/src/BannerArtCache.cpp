#include "BannerArtCache.hpp"

#include <nxui/core/ImageDecode.hpp>
#include <nxui/core/ThreadPool.hpp>
#include <switchu/control_cache.hpp>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace xciflow {
namespace {

constexpr const char* kCardsCacheDir = "sdmc:/config/SwitchU/cards";
constexpr const char* kCustomBannersDir = "sdmc:/switch/xci_loader/banners";
constexpr const char* kVgcbDir = "sdmc:/atmosphere/vgc_cache/covers";
constexpr std::uint32_t kVgcbMagic = 0x56474342u;

#pragma pack(push, 1)
struct VgcbDiskHeaderBanner {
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
static_assert(sizeof(VgcbDiskHeaderBanner) == 440, "VgcbDiskHeaderBanner mismatch");

void pinBannerWorker() {
#ifdef __SWITCH__
    nxui::moveToWorkerCores();
    svcSetThreadPriority(CUR_THREAD_HANDLE, 0x3B);
#endif
}

inline float easeOutCubic(float t) {
    t = std::clamp(t, 0.f, 1.f);
    const float inv = 1.f - t;
    return 1.f - inv * inv * inv;
}

bool readEncodedFile(const std::string& path, std::vector<std::uint8_t>& out) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) return false;
    const auto sz = in.tellg();
    if (sz <= 64 || sz > (8 * 1024 * 1024)) return false;
    out.resize(static_cast<std::size_t>(sz));
    in.seekg(0);
    if (!in.read(reinterpret_cast<char*>(out.data()), sz)) {
        out.clear();
        return false;
    }
    return true;
}

bool decodeAndScaleBanner(const std::vector<std::uint8_t>& encoded, int maxW,
                          std::vector<std::uint8_t>& outRgba, int& outW, int& outH) {
    if (encoded.empty()) return false;
    int w = 0, h = 0;
    unsigned char* px = cards::decodePicture(encoded.data(), static_cast<int>(encoded.size()), w, h);
    if (!px || w <= 0 || h <= 0) return false;
    outRgba.assign(px, px + static_cast<std::size_t>(w) * h * 4);
    stbi_image_free(px);
    if (w > maxW) {
        cards::scaleDown(outRgba, w, h, maxW);
    }
    outW = w;
    outH = h;
    return true;
}

void drawCoverRect(nxui::Renderer& r, const nxui::Texture* tex, const nxui::Rect& dst,
                   const nxui::Color& tint, float zoom, float panX, float panY) {
    if (!tex || !tex->valid()) return;
    const float tw = static_cast<float>(tex->width());
    const float th = static_cast<float>(tex->height());
    if (tw <= 0.f || th <= 0.f) return;
    const float scale = std::max(dst.width / tw, dst.height / th) * zoom;
    const float sw = dst.width / scale;
    const float sh = dst.height / scale;
    const float sx = std::clamp((tw - sw) * (0.5f + panX), 0.f, std::max(0.f, tw - sw));
    const float sy = std::clamp((th - sh) * (0.5f + panY), 0.f, std::max(0.f, th - sh));
    r.drawTextureSub(tex, {sx, sy, sw, sh}, dst, tint);
}

bool loadVgcbCover(const std::string& path, std::vector<std::uint8_t>& outRgba, int& outW, int& outH) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    VgcbDiskHeaderBanner hdr{};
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

} // namespace

BannerArtCache::~BannerArtCache() {
    stop();
}

std::uint64_t BannerArtCache::resolveKey(const cards::Game& g) {
    if (g.isXci() && g.xciTitleId != 0) {
        return g.xciTitleId & ~0xFFFULL;
    }
    return g.id;
}

void BannerArtCache::initGpuResources(nxui::GpuDevice& gpu, nxui::Renderer& ren) {
    if (m_leftScrimTex.valid()) return;
    // 256x1 horizontal smooth alpha-ramp texture (1 KB VRAM) for banding-free cinematic left scrim.
    constexpr int W = 256;
    std::vector<std::uint8_t> px(static_cast<std::size_t>(W) * 4, 0);
    for (int x = 0; x < W; ++x) {
        const float u = static_cast<float>(x) / static_cast<float>(W - 1);
        // Strong opaque dark left (hero text area) tapering smoothly to fully transparent on right
        float a = 0.f;
        if (u < 0.28f) {
            a = 0.88f - 0.12f * (u / 0.28f);
        } else {
            const float t = std::clamp((u - 0.28f) / 0.72f, 0.f, 1.f);
            const float smooth = t * t * (3.f - 2.f * t);
            a = 0.76f * (1.f - smooth);
        }
        px[static_cast<std::size_t>(x) * 4 + 0] = 6;
        px[static_cast<std::size_t>(x) * 4 + 1] = 10;
        px[static_cast<std::size_t>(x) * 4 + 2] = 18;
        px[static_cast<std::size_t>(x) * 4 + 3] = static_cast<std::uint8_t>(std::lround(std::clamp(a, 0.f, 1.f) * 255.f));
    }
    m_leftScrimTex.loadFromPixels(gpu, ren, px.data(), W, 1);
}

void BannerArtCache::start(cards::XciManager* xci, std::function<bool()> ensureNetwork) {
    stop();
    m_xci = xci;
    m_ensureNetwork = std::move(ensureNetwork);
    m_steamKey = cards::steamGridDbKey();
    m_stop.store(false, std::memory_order_release);
    m_worker = std::thread([this]() { workerLoop(); });
}

void BannerArtCache::stop() {
    m_stop.store(true, std::memory_order_release);
    m_reqGen.fetch_add(1, std::memory_order_acq_rel);
    m_jobCv.notify_all();
    if (m_worker.joinable()) m_worker.join();
    {
        std::lock_guard<std::mutex> lk(m_jobMu);
        m_hasPendingJob = false;
    }
    {
        std::lock_guard<std::mutex> lk(m_doneMu);
        m_done.clear();
    }
    clearGpuResources();
}

void BannerArtCache::clearGpuResources() {
    m_entries.clear();
    m_netTried.clear();
    m_leftScrimTex = nxui::Texture{};
    m_curKey = 0;
    m_prevKey = 0;
    m_crossfade = 1.f;
    m_curUpgradeFade = 1.f;
}

void BannerArtCache::requestForGame(const cards::Game& g, bool allowNetwork) {
    const std::uint64_t key = resolveKey(g);
    if (key == 0) return;

    if (key != m_curKey) {
        if (m_curKey != 0 && m_entries.find(m_curKey) != m_entries.end()) {
            m_prevKey = m_curKey;
        }
        m_curKey = key;
        m_crossfade = 0.f;
        m_curUpgradeFade = 1.f;
    }

    auto it = m_entries.find(key);
    if (it != m_entries.end() && it->second.tex && it->second.tex->valid()) {
        it->second.lastTouch = ++m_touchSerial;
        // Already have a real widescreen banner, or network isn't allowed / already tried
        if (!it->second.isFallback || !allowNetwork || m_netTried.count(key) > 0) {
            return;
        }
    }

    const std::uint64_t gen = m_reqGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    if (allowNetwork) {
        m_netTried.insert(key);
    }
    {
        std::lock_guard<std::mutex> lk(m_jobMu);
        m_pendingJob = Job{key, g, allowNetwork, gen};
        m_hasPendingJob = true;
    }
    m_jobCv.notify_one();
}

void BannerArtCache::evictIfNeeded(std::uint64_t keepA, std::uint64_t keepB) {
    while (m_entries.size() >= kMaxCachedBanners) {
        auto victim = m_entries.end();
        for (auto it = m_entries.begin(); it != m_entries.end(); ++it) {
            if (it->first == keepA || it->first == keepB) continue;
            if (victim == m_entries.end() || it->second.lastTouch < victim->second.lastTouch) {
                victim = it;
            }
        }
        if (victim == m_entries.end()) break;
        m_entries.erase(victim);
    }
}

bool BannerArtCache::pumpUploads(nxui::GpuDevice& gpu, nxui::Renderer& ren, float /*nowSec*/) {
    Done item;
    {
        std::lock_guard<std::mutex> lk(m_doneMu);
        if (m_done.empty()) return false;
        item = std::move(m_done.front());
        m_done.pop_front();
    }
    if (item.rgba.empty() || item.w <= 0 || item.h <= 0) return false;

    auto existing = m_entries.find(item.key);
    // Never downgrade a real widescreen banner back to a fallback icon
    if (existing != m_entries.end() && existing->second.tex && !existing->second.isFallback && item.isFallback) {
        return false;
    }

    if (existing == m_entries.end()) {
        evictIfNeeded(m_curKey, m_prevKey);
    }

    auto tex = std::make_unique<nxui::Texture>();
    if (!tex->loadFromPixels(gpu, ren, item.rgba.data(), item.w, item.h)) {
        return false;
    }

    const bool upgradingCurrent = (item.key == m_curKey && existing != m_entries.end() && existing->second.isFallback && !item.isFallback);
    auto& entry = m_entries[item.key];
    entry.tex = std::move(tex);
    entry.lastTouch = ++m_touchSerial;
    entry.isFallback = item.isFallback;
    nxui::Texture::noteUploaded();

    if (item.key == m_curKey && !upgradingCurrent && m_crossfade >= 0.99f) {
        m_crossfade = 0.f;
    } else if (upgradingCurrent) {
        m_curUpgradeFade = 0.f;
    }
    return true;
}

bool BannerArtCache::update(float dt) {
    const float clampedDt = std::min(std::max(0.f, dt), 0.05f);
    bool animating = false;
    if (m_crossfade < 1.f) {
        m_crossfade = std::min(1.f, m_crossfade + clampedDt / 0.28f);
        animating = true;
    }
    if (m_curUpgradeFade < 1.f) {
        m_curUpgradeFade = std::min(1.f, m_curUpgradeFade + clampedDt / 0.26f);
        animating = true;
    }
    return animating;
}

bool BannerArtCache::isAnimating() const {
    return (m_crossfade < 0.999f) || (m_curUpgradeFade < 0.999f);
}

BannerArtCache::ActiveBanner BannerArtCache::currentBanner(std::uint64_t expectedKey) const {
    ActiveBanner out{};
    if (expectedKey == 0) return out;
    const auto it = m_entries.find(expectedKey);
    if (it == m_entries.end() || !it->second.tex || !it->second.tex->valid()) return out;
    out.tex = it->second.tex.get();
    out.isFallback = it->second.isFallback;
    out.fade = (expectedKey == m_curKey) ? easeOutCubic(std::min(m_crossfade, m_curUpgradeFade)) : 1.f;
    return out;
}

void BannerArtCache::draw(nxui::Renderer& r, float opacity, float nowSec,
                          const nxui::Color& fallbackAccent) const {
    const float op = std::clamp(opacity, 0.f, 1.f);
    if (op <= 0.005f) return;

    const nxui::Rect screen{0.f, 0.f, 1280.f, 720.f};

    // Rich dark atmospheric base tinted gently by the focused game's dominant color
    const nxui::Color baseTop(
        0.04f + fallbackAccent.r * 0.14f,
        0.06f + fallbackAccent.g * 0.14f,
        0.10f + fallbackAccent.b * 0.18f,
        op);
    const nxui::Color baseBot(0.015f, 0.020f, 0.032f, op);
    r.drawGradientRect(screen, baseTop, baseBot);

    const float zoom = 1.035f + 0.012f * std::sin(nowSec * 0.16f);
    const float panX = 0.04f * std::sin(nowSec * 0.10f);
    const float panY = 0.03f * std::cos(nowSec * 0.08f);

    auto findEntry = [this](std::uint64_t key) -> const BannerEntry* {
        if (key == 0) return nullptr;
        auto it = m_entries.find(key);
        if (it == m_entries.end() || !it->second.tex || !it->second.tex->valid()) return nullptr;
        return &it->second;
    };

    const BannerEntry* prev = findEntry(m_prevKey);
    const BannerEntry* cur  = findEntry(m_curKey);
    const float fade = easeOutCubic(m_crossfade);

    // Draw outgoing banner underneath during crossfade (or while incoming banner is still decoding)
    if (prev && (fade < 0.999f || !cur)) {
        const float prevAlpha = cur ? op : (op * 0.85f);
        const float pZoom = prev->isFallback ? (zoom * 1.12f) : zoom;
        const nxui::Color tint = prev->isFallback
            ? nxui::Color(0.72f, 0.76f, 0.84f, prevAlpha)
            : nxui::Color(1.f, 1.f, 1.f, prevAlpha);
        drawCoverRect(r, prev->tex.get(), screen, tint, pZoom, panX, panY);
    }

    // Draw active game's banner fading smoothly in
    if (cur) {
        const float curAlpha = fade * op;
        const float cZoom = cur->isFallback ? (zoom * 1.12f) : zoom;
        const nxui::Color tint = cur->isFallback
            ? nxui::Color(0.72f, 0.76f, 0.84f, curAlpha)
            : nxui::Color(1.f, 1.f, 1.f, curAlpha);
        drawCoverRect(r, cur->tex.get(), screen, tint, cZoom, panX, panY);
    }

    // 1. Top cinematic header vignette (keeps top category pill, storage card & clock razor-sharp)
    r.drawGradientRect({0.f, 0.f, 1280.f, 148.f},
                       nxui::Color(0.015f, 0.022f, 0.040f, 0.78f * op),
                       nxui::Color(0.015f, 0.022f, 0.040f, 0.0f));

    // 2. Smooth horizontal left-to-right scrim (keeps left hero title, badges & (A) pill crisp while
    //    letting the game artwork shine brightly across the center-right!)
    if (m_leftScrimTex.valid()) {
        r.drawTexture(&m_leftScrimTex, {0.f, 0.f, 920.f, 720.f}, nxui::Color(1.f, 1.f, 1.f, op));
    } else {
        r.drawRect({0.f, 0.f, 640.f, 720.f}, nxui::Color(0.02f, 0.03f, 0.06f, 0.62f * op));
    }

    // 3. Bottom dark floor vignette (creates sleek stage for the bottom cartridge row & reflections)
    r.drawGradientRect({0.f, 390.f, 1280.f, 165.f},
                       nxui::Color(0.014f, 0.020f, 0.036f, 0.0f),
                       nxui::Color(0.014f, 0.020f, 0.036f, 0.76f * op));
    r.drawGradientRect({0.f, 555.f, 1280.f, 165.f},
                       nxui::Color(0.014f, 0.020f, 0.036f, 0.76f * op),
                       nxui::Color(0.008f, 0.012f, 0.022f, 0.96f * op));
}

void BannerArtCache::pushDone(Done&& d) {
    std::lock_guard<std::mutex> lk(m_doneMu);
    // Avoid unbounded queue growth if user scrolls fast
    if (m_done.size() >= 4) {
        m_done.pop_front();
    }
    m_done.push_back(std::move(d));
}

bool BannerArtCache::loadLocalFallbackCover(const cards::Game& g,
                                            std::vector<std::uint8_t>& outRgba,
                                            int& outW, int& outH) const {
    if (g.isXci()) {
        if (m_xci && m_xci->copyCoverRgba(g.xciPath, outRgba, outW, outH) && outW > 0 && outH > 0) {
            return true;
        }
        if (g.xciCoverKey != 0) {
            char vgcbPath[256]{};
            std::snprintf(vgcbPath, sizeof(vgcbPath), "%s/K%016llX.vgcc",
                          kVgcbDir, static_cast<unsigned long long>(g.xciCoverKey));
            if (loadVgcbCover(vgcbPath, outRgba, outW, outH)) return true;
        }
        if (g.xciTitleId != 0) {
            const std::string jpgPath = std::string(switchu::control_cache::kCacheDir) + "/"
                + switchu::control_cache::formatTitleId(g.xciTitleId) + ".jpg";
            std::vector<std::uint8_t> enc;
            if (readEncodedFile(jpgPath, enc) && decodeAndScaleBanner(enc, 512, outRgba, outW, outH)) {
                return true;
            }
        }
    } else {
        const std::vector<std::uint8_t> enc = cards::gameIcon(g);
        if (!enc.empty() && decodeAndScaleBanner(enc, 512, outRgba, outW, outH)) {
            return true;
        }
    }
    return false;
}

void BannerArtCache::workerLoop() {
    pinBannerWorker();
    bool networkInitialized = false;

    while (!m_stop.load(std::memory_order_acquire)) {
        Job job;
        {
            std::unique_lock<std::mutex> lk(m_jobMu);
            m_jobCv.wait(lk, [this]() {
                return m_stop.load(std::memory_order_acquire) || m_hasPendingJob;
            });
            if (m_stop.load(std::memory_order_acquire)) break;
            job = std::move(m_pendingJob);
            m_hasPendingJob = false;
        }
        if (job.gen != m_reqGen.load(std::memory_order_acquire)) continue;

        const cards::Game look = cards::forLookup(job.game);
        const bool isRealSwitchTitle = (!look.homebrew && look.id != 0 && (look.id >> 56) < 0xFDULL);
        const std::string hex = isRealSwitchTitle ? cards::idText(look.id) : std::string();

        // 1. Instant local disk banner tier (ZERO network latency)
        bool gotRealBanner = false;
        std::vector<std::uint8_t> rgba;
        int w = 0, h = 0;

        if (isRealSwitchTitle) {
            // 1a. Shared pre-scaled CardsNX "shown" banner cache (fastest: raw compressed RGBA)
            const std::string shown = cards::shownPath(look.id, std::string("b") + (m_steamKey.empty() ? "" : "k") + ".1280");
            cards::ArtKind kind = cards::ArtKind::Banner;
            if (!shown.empty() && cards::readShown(shown, rgba, w, h, kind) &&
                w > 0 && h > 0 && kind == cards::ArtKind::Banner) {
                gotRealBanner = true;
            }

            // 1b. Local cached .bgme / .bg / custom banner file
            if (!gotRealBanner) {
                const std::string candidates[] = {
                    std::string(kCardsCacheDir) + "/" + hex + ".bgme",
                    std::string(kCardsCacheDir) + "/" + hex + ".bg",
                    std::string(kCustomBannersDir) + "/" + hex + ".jpg",
                    std::string(kCustomBannersDir) + "/" + hex + ".png",
                };
                for (const std::string& p : candidates) {
                    std::error_code ec;
                    if (!std::filesystem::exists(p, ec)) continue;
                    std::vector<std::uint8_t> enc;
                    if (readEncodedFile(p, enc) && decodeAndScaleBanner(enc, 1280, rgba, w, h)) {
                        gotRealBanner = true;
                        break;
                    }
                }
            }
        }

        if (gotRealBanner) {
            if (!m_stop.load(std::memory_order_acquire)) {
                pushDone(Done{job.key, std::move(rgba), w, h, false});
            }
            continue;
        }

        // 2. Immediate local cover fallback so offline mode or in-flight downloads never show blank
        {
            std::vector<std::uint8_t> fbRgba;
            int fw = 0, fh = 0;
            if (loadLocalFallbackCover(job.game, fbRgba, fw, fh)) {
                pushDone(Done{job.key, std::move(fbRgba), fw, fh, true});
            }
        }

        // 3. Optional online widescreen banner upgrade (SteamGridDB hero or 1280x720 eShop banner)
        if (!job.allowNetwork || !isRealSwitchTitle) continue;

        // Brief debounce so rapidly holding Left/Right skips intermediate network fetches
        for (int step = 0; step < 6; ++step) {
            if (m_stop.load(std::memory_order_acquire) ||
                job.gen != m_reqGen.load(std::memory_order_acquire)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }
        if (m_stop.load(std::memory_order_acquire) ||
            job.gen != m_reqGen.load(std::memory_order_acquire)) {
            continue;
        }

        const bool netOk = m_ensureNetwork ? m_ensureNetwork() : cards::startNetwork();
        if (!netOk) continue;
        networkInitialized = true;

        cards::ArtKind bgKind = cards::ArtKind::Banner;
        const std::vector<std::uint8_t> data = cards::backgroundArt(look, m_steamKey, bgKind);
        if (m_stop.load(std::memory_order_acquire)) break;

        if (!data.empty() && (bgKind == cards::ArtKind::Banner || bgKind == cards::ArtKind::Box)) {
            std::vector<std::uint8_t> netRgba;
            int nw = 0, nh = 0;
            if (decodeAndScaleBanner(data, 1280, netRgba, nw, nh)) {
                if (bgKind == cards::ArtKind::Banner) {
                    const std::string shown = cards::shownPath(look.id, std::string("b") + (m_steamKey.empty() ? "" : "k") + ".1280");
                    if (!shown.empty()) {
                        cards::writeShown(shown, netRgba, nw, nh, bgKind);
                    }
                }
                pushDone(Done{job.key, std::move(netRgba), nw, nh, false});
            }
        }
    }

    if (networkInitialized) {
        cards::threadDone();
    }
}

} // namespace xciflow
