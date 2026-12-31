#pragma once

#include "ArtStyle.hpp"
#include "Library.hpp"
#include "XciManager.hpp"
#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>

#include <SDL2/SDL_ttf.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace xciflow {

// Asynchronous texture builder and VRAM-budgeted LRU cache for XCIFlow.
// Runs CPU composition (cartridge frame + Nintendo Switch header + cover + code,
// or JPEG/PNG icon decode) on a single background worker thread and uploads up to
// 2 textures per frame on the render thread to sustain steady 60 FPS.
class CartridgeArtCache {
public:
    static constexpr int kCartW = 320;
    static constexpr int kCartH = 448;
    static constexpr int kBoxW  = 280;
    static constexpr int kBoxH  = 454;
    static constexpr int kSpineW = 48;
    static constexpr int kSpineH = 454;
    static constexpr int kIconSize = 256;
    static constexpr int kWiiChanW = 288;
    static constexpr int kWiiChanH = 162;
    static constexpr std::uint64_t kVramBudgetBytes = 56ull * 1024ull * 1024ull;

    CartridgeArtCache() = default;
    ~CartridgeArtCache();

    CartridgeArtCache(const CartridgeArtCache&) = delete;
    CartridgeArtCache& operator=(const CartridgeArtCache&) = delete;

    void start(cards::XciManager* xci, const std::string& fontPath);
    void stop();

    // Request textures around focusIndex for the active list; evicts far LRU items when over budget.
    void prefetch(const std::vector<cards::Game>& items, int focusIndex, ArtStyle style);

    // Request an explicit page/window range prioritized around focusIndex (ideal for 4x3 Wii Channel pages).
    void prefetchRange(const std::vector<cards::Game>& items, int startIndex, int count,
                       int focusIndex, ArtStyle style);

    // Uploads up to maxPerFrame completed textures on the main GPU thread.
    // Returns true if at least one new texture was uploaded (caller should redraw).
    bool pumpUploads(nxui::GpuDevice& gpu, nxui::Renderer& ren, float nowSec, int maxPerFrame = 2);

    // Look up a ready texture; returns nullptr while loading. Also outputs fade-in alpha (0..1).
    const nxui::Texture* find(std::uint64_t id, ArtStyle style, float nowSec, float& outFade);

    // Look up the extracted dominant accent color for a cached item (returns false if not ready).
    bool findAccentColor(std::uint64_t id, ArtStyle style, nxui::Color& outColor) const;

    // Clears cached cartridge art (e.g. after a forced manual XCI rescan).
    void invalidateStyle(ArtStyle style);

    // Re-queues ONLY cartridge entries that were built without real cover art
    // (avoids flickering or re-baking covers already loaded from control_cache).
    void invalidateFallbackCartridges();

    // Hot-reloads a single item's texture in the background without erasing its
    // currently displayed texture (zero flicker when a newly downloaded box cover arrives).
    void requeueItem(const cards::Game& g, ArtStyle style);

    // Returns (lazily building & caching on GPU thread) a crisp 2x supersampled
    // dark-glass dual-network pill texture ("● OP X · ● PN Y") for 3D rendering on cartridges/icons.
    const nxui::Texture* getNextendoBadge(nxui::GpuDevice& gpu, nxui::Renderer& ren,
                                          int openpak, int pando, int& outW, int& outH);

    // Returns (lazily building & caching once on GPU thread) the translucent interior
    // tray texture of an opened Nintendo Switch game case (with empty cartridge holder).
    const nxui::Texture* getBoxInteriorTexture(nxui::GpuDevice& gpu, nxui::Renderer& ren);

    // Returns (lazily building & caching once on GPU thread) the official red Nintendo Switch
    // spine texture rendered along the left 3D thickness edge of angled retail boxes.
    const nxui::Texture* getBoxSpineTexture(nxui::GpuDevice& gpu, nxui::Renderer& ren);

private:
    struct CacheKey {
        std::uint64_t id = 0;
        ArtStyle style = ArtStyle::Cartridge;
        bool operator==(const CacheKey& o) const { return id == o.id && style == o.style; }
    };
    struct CacheKeyHash {
        std::size_t operator()(const CacheKey& k) const {
            return std::hash<std::uint64_t>{}(k.id ^ (static_cast<std::uint64_t>(k.style) << 60));
        }
    };

    struct Entry {
        std::unique_ptr<nxui::Texture> tex;
        std::uint64_t bytes = 0;
        std::uint64_t lastTouch = 0;
        float arrivedAt = -10.f;
        bool requested = false;
        bool hasRealCover = false;
        nxui::Color accentColor{0.16f, 0.56f, 0.90f, 1.f};
    };

    struct Job {
        cards::Game game;
        ArtStyle style = ArtStyle::Cartridge;
        int priority = 0;
        int gen = 0;
    };

    struct Done {
        std::uint64_t id = 0;
        ArtStyle style = ArtStyle::Cartridge;
        std::vector<std::uint8_t> rgba;
        int w = 0;
        int h = 0;
        int gen = 0;
        bool hasRealCover = false;
        nxui::Color accentColor{0.16f, 0.56f, 0.90f, 1.f};
    };

    struct BadgeEntry {
        std::unique_ptr<nxui::Texture> tex;
        int w = 0;
        int h = 0;
    };

    void workerLoop();
    void evictIfNeeded(std::uint64_t incomingBytes);

    cards::XciManager* m_xci = nullptr;
    std::string m_fontPath;
    TTF_Font* m_badgeFont = nullptr;
    std::unordered_map<std::uint64_t, BadgeEntry> m_nextendoBadges;
    std::unique_ptr<nxui::Texture> m_boxInteriorTex;
    std::unique_ptr<nxui::Texture> m_boxSpineTex;

    std::unordered_map<CacheKey, Entry, CacheKeyHash> m_entries;
    std::uint64_t m_vramUsed = 0;
    std::uint64_t m_touchSerial = 0;
    std::atomic<int> m_gen{1};

    std::mutex m_queueMutex;
    std::condition_variable m_queueCv;
    std::deque<Job> m_jobs;
    std::deque<Done> m_done;
    std::atomic<bool> m_stop{false};
    std::thread m_worker;
};

} // namespace xciflow
