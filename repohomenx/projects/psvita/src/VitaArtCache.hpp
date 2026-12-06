#pragma once

#include "Library.hpp"
#include "XciManager.hpp"

#include <nxui/core/GpuDevice.hpp>
#include <nxui/core/Renderer.hpp>
#include <nxui/core/Texture.hpp>
#include <nxui/core/Types.hpp>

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

namespace psvita {

// Special synthetic IDs for built-in PS Vita System Bubbles (never collide with HOS/XCI/NRO).
inline constexpr std::uint64_t kSysBubbleSettings    = 0xFD00000000000001ULL;
inline constexpr std::uint64_t kSysBubbleControllers = 0xFD00000000000002ULL;
inline constexpr std::uint64_t kSysBubbleWallpaper   = 0xFD00000000000003ULL;
inline constexpr std::uint64_t kSysBubbleThemes      = 0xFD00000000000004ULL;
inline constexpr std::uint64_t kSysBubbleRescan      = 0xFD00000000000005ULL;

inline bool isSystemBubbleId(std::uint64_t id) {
    return (id & 0xFF00000000000000ULL) == 0xFD00000000000000ULL;
}

// Asynchronous VRAM-budgeted LRU texture cache for PS Vita circular bubbles.
// Decodes XCI covers (via VGCB microSD cache with zero USB I/O), installed HOS icons,
// NRO icons, and procedural PS Vita system bubble icons on a single worker thread.
class VitaArtCache {
public:
    static constexpr int kBubbleSize = 256;
    static constexpr std::uint64_t kVramBudgetBytes = 48ull * 1024ull * 1024ull;

    VitaArtCache() = default;
    ~VitaArtCache();

    VitaArtCache(const VitaArtCache&) = delete;
    VitaArtCache& operator=(const VitaArtCache&) = delete;

    void initSharedTextures(nxui::GpuDevice& gpu, nxui::Renderer& ren);
    void start(cards::XciManager* xci, const std::string& fontPath);
    void stop();

    // Prioritizes loading bubbles visible on the current & adjacent LiveArea pages.
    void prefetch(const std::vector<cards::Game>& items, int focusIndex, int windowRadius = 15);

    // Uploads up to maxPerFrame decoded textures on the main GPU thread (keeps 60 FPS).
    bool pumpUploads(nxui::GpuDevice& gpu, nxui::Renderer& ren, float nowSec, int maxPerFrame = 2);

    const nxui::Texture* find(std::uint64_t id, float nowSec, float& outFade);
    bool findAccentColor(std::uint64_t id, nxui::Color& outColor) const;

    void invalidateXci();
    void invalidateFallbackXci();

    const nxui::Texture* glassDomeTexture() const {
        return m_glassDomeTex.valid() ? &m_glassDomeTex : nullptr;
    }
    const nxui::Texture* softShadowTexture() const {
        return m_softShadowTex.valid() ? &m_softShadowTex : nullptr;
    }
    const nxui::Texture* sphereBackTexture() const {
        return m_sphereBackTex.valid() ? &m_sphereBackTex : nullptr;
    }
    const nxui::Texture* usbBadgeTexture() const {
        return m_usbBadgeTex.valid() ? &m_usbBadgeTex : nullptr;
    }
    const nxui::Texture* sdBadgeTexture() const {
        return m_sdBadgeTex.valid() ? &m_sdBadgeTex : nullptr;
    }
    const nxui::Texture* sdOutlineIconTexture() const {
        return m_sdOutlineIconTex.valid() ? &m_sdOutlineIconTex : nullptr;
    }
    const nxui::Texture* usbOutlineIconTexture() const {
        return m_usbOutlineIconTex.valid() ? &m_usbOutlineIconTex : nullptr;
    }

private:
    struct Entry {
        std::unique_ptr<nxui::Texture> tex;
        std::uint64_t bytes = 0;
        std::uint64_t lastTouch = 0;
        float arrivedAt = -10.f;
        bool requested = false;
        bool isXci = false;
        bool hasRealCover = false;
        nxui::Color accentColor{0.12f, 0.56f, 0.96f, 1.f};
    };

    struct Job {
        cards::Game game;
        int priority = 0;
        int gen = 0;
    };

    struct Done {
        std::uint64_t id = 0;
        std::vector<std::uint8_t> rgba;
        int w = 0;
        int h = 0;
        int gen = 0;
        bool isXci = false;
        bool hasRealCover = false;
        nxui::Color accentColor{0.12f, 0.56f, 0.96f, 1.f};
    };

    void workerLoop();
    void evictIfNeeded(std::uint64_t incomingBytes);

    cards::XciManager* m_xci = nullptr;
    std::string m_fontPath;

    nxui::Texture m_glassDomeTex;
    nxui::Texture m_softShadowTex;
    nxui::Texture m_sphereBackTex;
    nxui::Texture m_usbBadgeTex;
    nxui::Texture m_sdBadgeTex;
    nxui::Texture m_sdOutlineIconTex;
    nxui::Texture m_usbOutlineIconTex;

    std::unordered_map<std::uint64_t, Entry> m_entries;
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

} // namespace psvita
