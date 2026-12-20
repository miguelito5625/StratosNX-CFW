#pragma once

#include "Library.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>

#include <atomic>
#include <cstdint>
#include <functional>
#include <future>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

namespace xciflow {

// Asynchronous background downloader for official vertical Nintendo Switch box covers
// used in XCI Flow's Box Flow (Modo Cajas).
//
// Fallback source chain (per missing cartridge, in strict priority order):
//   1. GameTDB (official retail Switch box art via gametdb.tsv + cartridge product code, no API key)
//   2. Libretro Thumbnails (Nintendo - Switch Named_Boxarts PNG, no API key)
//   3. SteamGridDB (600x900 vertical grids if steamGridDbApiKey is configured in settings.json)
//   4. If all sources fail, leaves the existing synthesized cover intact without writing corrupt files.
//
// Saves verified vertical covers atomically (.part -> .box / .grid) in the shared
// sdmc:/config/SwitchU/cards/ cache and renders a sleek floating top-left notification
// with live download percentage that fades away cleanly when finished.
class BoxArtDownloader {
public:
    enum class ItemStatus {
        Pending = 0,
        Downloading,
        Done,
        NotFound,
    };

    struct DownloadItem {
        std::uint64_t gameId = 0;
        std::uint64_t baseTid = 0;
        std::string gameName;
        float progress = 0.f;    // 0.0 .. 1.0
        ItemStatus status = ItemStatus::Pending;
        std::string sourceLabel; // e.g. "GameTDB", "Libretro", "SteamGridDB"
        std::string statusText;  // e.g. "En cola", "GameTDB 64%", "Listo", "Sin portada"
    };

    struct HudState {
        bool active = false;
        bool visible = false;
        bool finished = false;
        int totalCount = 0;
        int completedCount = 0;
        int failedCount = 0;
        int activeIndex = -1;
        float overallProgress = 0.f; // 0.0 .. 1.0 across entire queue
        float alpha = 0.f;
        std::vector<DownloadItem> items;
    };

    struct CompletedArt {
        std::uint64_t gameId = 0;
        std::uint64_t baseTid = 0;
    };

    BoxArtDownloader() = default;
    ~BoxArtDownloader();

    BoxArtDownloader(const BoxArtDownloader&) = delete;
    BoxArtDownloader& operator=(const BoxArtDownloader&) = delete;

    // Pure helpers (also unit-tested on host)
    static std::uint64_t resolveBaseTitleId(const cards::Game& g);
    static std::string formatTitleIdHex(std::uint64_t baseTid);
    static std::string normalizeGameTdbName(const std::string& name);
    static std::string extractCartProductCode(const std::string& cartCode);
    static std::string sanitizeLibretroName(const std::string& name);
    static bool hasLocalVerticalBoxArt(std::uint64_t baseTid);

    void start(std::function<bool()> ensureNetwork = {});
    void stop();

    // Schedules background downloads for missing vertical box covers prioritized outward from focusIndex.
    void syncForCartridges(const std::vector<cards::Game>& cartridges,
                           int focusIndex,
                           bool wifiConnected,
                           bool forceRecheck = false);

    // Advances HUD fade/auto-hide timers & polls worker completion. Returns true if redraw needed.
    bool update(float dt);

    // Drains newly downloaded game IDs so CartridgeArtCache can hot-swap textures without flickering.
    std::vector<CompletedArt> takeCompleted();

    bool isHudVisible() const;

    // Draws the floating top-left download indicator with live percentage & progress bar.
    // topY allows stacking cleanly underneath JingleManager's HUD if both are active simultaneously.
    void drawDownloadHud(nxui::Renderer& r, nxui::Font* titleFont, nxui::Font* subFont,
                         float nowSec, float globalAlpha, float topY = 110.f) const;

private:
    struct Target {
        std::uint64_t gameId = 0;
        std::uint64_t baseTid = 0;
        std::string name;
        std::string cartCode;
    };

    void runSyncJob(std::vector<Target> targets);
    void updateItemProgress(int idx, float prog01, const std::string& sourceLabel);

    std::atomic<bool> m_stop{false};
    bool m_started = false;
    std::function<bool()> m_ensureNetwork;
    std::string m_steamKey;

    std::future<void> m_syncJob;
    bool m_syncRunning = false;
    bool m_hasQueuedResync = false;
    std::vector<Target> m_queuedTargets;
    std::unordered_set<std::uint64_t> m_attemptedTids;

    mutable std::mutex m_completedMu;
    std::vector<CompletedArt> m_completed;

    mutable std::mutex m_hudMu;
    HudState m_hud;
    float m_hudHoldTimer = 0.f;
    bool m_hudDirty = false;
};

} // namespace xciflow
