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
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xciflow {

// Asynchronous widescreen game banner cache and cinematic backdrop renderer for
// banner-backed layouts (e.g. BottomRowLayout).
// Reuses CardsNX's shared SD card banner cache (sdmc:/config/SwitchU/cards/*.bg,
// *.bgme, shown/) and cards::backgroundArt() (SteamGridDB / nlib.cc 1280x720 eShop banner),
// with immediate local cover fallback so offline mode never shows an empty screen.
class BannerArtCache {
public:
    static constexpr std::size_t kMaxCachedBanners = 3; // ~11 MB VRAM ceiling at 1280x720

    BannerArtCache() = default;
    ~BannerArtCache();

    BannerArtCache(const BannerArtCache&) = delete;
    BannerArtCache& operator=(const BannerArtCache&) = delete;

    static std::uint64_t resolveKey(const cards::Game& g);

    void start(cards::XciManager* xci, std::function<bool()> ensureNetwork = {});
    void stop();

    // Ensures the 1D horizontal cinematic scrim texture is initialized on GPU.
    void initGpuResources(nxui::GpuDevice& gpu, nxui::Renderer& ren);

    // Requests banner loading for the currently focused game (latest-wins preemption).
    // If activeKey changes, smoothly initiates a crossfade from the previous banner.
    void requestForGame(const cards::Game& g, bool allowNetwork);

    // Uploads up to 1 ready banner texture per frame on the GPU thread.
    // Returns true if a texture was uploaded (caller should redraw).
    bool pumpUploads(nxui::GpuDevice& gpu, nxui::Renderer& ren, float nowSec);

    // Advances smooth banner crossfade. Returns true if still animating.
    bool update(float dt);
    bool isAnimating() const;

    // Draws the full-screen game banner + cinematic top/left/bottom readability scrims.
    void draw(nxui::Renderer& r, float opacity, float nowSec, const nxui::Color& fallbackAccent) const;

    // Read-only lookup of the active banner texture for custom layouts (e.g. WiiChannelView).
    struct ActiveBanner {
        const nxui::Texture* tex = nullptr;
        bool isFallback = false;
        float fade = 1.f;
    };
    ActiveBanner currentBanner(std::uint64_t expectedKey) const;

    // Clears GPU banner textures when tearing down.
    void clearGpuResources();

private:
    struct BannerEntry {
        std::unique_ptr<nxui::Texture> tex;
        std::uint64_t lastTouch = 0;
        bool isFallback = false;
    };

    struct Job {
        std::uint64_t key = 0;
        cards::Game game;
        bool allowNetwork = false;
        std::uint64_t gen = 0;
    };

    struct Done {
        std::uint64_t key = 0;
        std::vector<std::uint8_t> rgba;
        int w = 0;
        int h = 0;
        bool isFallback = false;
    };

    void workerLoop();
    void evictIfNeeded(std::uint64_t keepA, std::uint64_t keepB);
    void pushDone(Done&& d);
    bool loadLocalFallbackCover(const cards::Game& g, std::vector<std::uint8_t>& outRgba,
                                int& outW, int& outH) const;

    cards::XciManager* m_xci = nullptr;
    std::function<bool()> m_ensureNetwork;
    std::string m_steamKey;

    nxui::Texture m_leftScrimTex;
    std::unordered_map<std::uint64_t, BannerEntry> m_entries;
    std::unordered_set<std::uint64_t> m_netTried;
    std::uint64_t m_touchSerial = 0;

    std::uint64_t m_curKey = 0;
    std::uint64_t m_prevKey = 0;
    float m_crossfade = 1.f;
    float m_curUpgradeFade = 1.f;

    std::atomic<bool> m_stop{false};
    std::atomic<std::uint64_t> m_reqGen{0};
    std::mutex m_jobMu;
    std::condition_variable m_jobCv;
    bool m_hasPendingJob = false;
    Job m_pendingJob{};

    std::mutex m_doneMu;
    std::deque<Done> m_done;

    std::thread m_worker;
};

} // namespace xciflow
