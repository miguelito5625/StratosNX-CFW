#pragma once

#include "Audio.hpp"
#include "Library.hpp"

#include <nxui/core/Font.hpp>
#include <nxui/core/Renderer.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace xciflow {

// Manages per-game cartridge navigation jingles (.ogg) for XCI Flow:
//   - Shared local cache: sdmc:/config/vgc_cache/jingles/<BASETITLEID>.ogg
//   - Background sync from https://raw.githubusercontent.com/miguelito5625/StratosNX-CFW/master/jinglesgames/
//     downloading ONLY missing or outdated sounds for the user's microSD + USB cartridges.
//   - Dedicated async Ogg Vorbis (Tremor) decoder + bounded RAM LRU cache so navigating
//     between cartridges immediately stops the previous jingle and starts the new one
//     without blocking the UI thread or overlapping sounds.
class JingleManager {
public:
    enum class ItemStatus {
        Pending = 0,
        Downloading,
        Done,
        Error,
    };

    struct DownloadItem {
        std::uint64_t titleId = 0;
        std::string gameName;
        float progress = 0.f;      // 0.0 .. 1.0
        ItemStatus status = ItemStatus::Pending;
        std::string statusText;    // e.g. "En cola", "Descargando 64%", "Listo", "Error de conexion"
    };

    struct DownloadHudState {
        bool active = false;       // true while sync thread is actively downloading queue
        bool visible = false;      // true while downloading or during brief post-complete fade
        bool finished = false;
        int totalCount = 0;
        int completedCount = 0;
        int errorCount = 0;
        int activeIndex = -1;
        float alpha = 0.f;         // smooth 0..1 HUD fade
        std::vector<DownloadItem> items;
    };

    JingleManager() = default;
    ~JingleManager();

    JingleManager(const JingleManager&) = delete;
    JingleManager& operator=(const JingleManager&) = delete;

    // Resolves the 16-hex BaseTitleID (masked & ~0xFFFULL) for an XCI cartridge (0 if unknown).
    static std::uint64_t resolveBaseTitleId(const cards::Game& g);
    static std::string formatTitleIdHex(std::uint64_t baseTid);

    void start(std::function<bool()> ensureNetwork = {});
    void stop(cards::Audio& audio);

    // Enables or disables per-cartridge navigation sound playback.
    // Disabling immediately halts any active jingle and cancels pending async decodes.
    void setEnabled(bool enabled, cards::Audio& audio);
    bool isEnabled() const { return m_enabled.load(std::memory_order_acquire); }

    // Triggered exclusively on cartridge navigation. Immediately stops any active jingle,
    // and plays the new cartridge's jingle (instant from RAM LRU cache, or async decoded)
    // when enabled.
    void onNavigateToCartridge(std::uint64_t baseTid, cards::Audio& audio);

    // Immediately stops any playing jingle and cancels pending async decode.
    void stopPlayback(cards::Audio& audio);

    // Called each frame on UI thread: starts ready decoded jingles & advances HUD fade.
    // Returns true if UI needs redraw (e.g., download HUD animating).
    bool update(float dt, cards::Audio& audio);

    // Schedules a background check/sync of jingles for the given cartridge list (SD + USB).
    // Safe to call on initial scan, USB hot-plug, or [X] rescan. Skips already-synced sets
    // unless forceRecheck is true.
    void syncForCartridges(const std::vector<cards::Game>& cartridges,
                           bool wifiConnected,
                           bool forceRecheck = false);

    // True while download HUD is visible or actively animating (keeps 60 FPS redraws).
    bool isHudVisible() const;

    // Bottom Y (+ gap) of the floating download HUD when visible, or 0 if hidden
    // (allows other top-left download notices to stack cleanly without overlapping).
    float hudBottomY() const;

    // Draws the compact animated top-left download indicator & per-file progress bars.
    void drawDownloadHud(nxui::Renderer& r, nxui::Font* titleFont, nxui::Font* subFont,
                         float nowSec, float globalAlpha) const;

private:
    struct LruEntry {
        std::uint64_t tid = 0;
        std::shared_ptr<std::vector<std::uint8_t>> pcm;
    };

    struct CartTarget {
        std::uint64_t tid = 0;
        std::string name;
    };

    void decodeLoop();
    void runSyncJob(std::vector<CartTarget> targets);
    static std::shared_ptr<std::vector<std::uint8_t>> decodeOggToPcm44100(const std::string& path);

    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_enabled{true};
    bool m_started = false;
    std::function<bool()> m_ensureNetwork;

    // Playback decode worker & RAM LRU cache
    static constexpr std::size_t kMaxLruEntries = 8;
    std::thread m_decodeThread;
    std::mutex m_decodeMu;
    std::condition_variable m_decodeCv;
    std::uint64_t m_wantTid = 0;
    std::uint64_t m_wantGen = 0;
    bool m_hasDecodeReq = false;

    std::atomic<std::uint64_t> m_playGen{0};
    std::mutex m_readyMu;
    std::uint64_t m_readyGen = 0;
    std::shared_ptr<std::vector<std::uint8_t>> m_readyPcm;

    std::mutex m_cacheMu;
    std::deque<LruEntry> m_lru;
    std::unordered_set<std::uint64_t> m_knownMissing;

    // Background download sync worker & HUD snapshot
    std::future<void> m_syncJob;
    bool m_syncRunning = false;
    bool m_hasQueuedResync = false;
    std::vector<CartTarget> m_queuedResyncTargets;
    std::unordered_set<std::uint64_t> m_syncedTids;
    bool m_completedInitialSync = false;

    mutable std::mutex m_hudMu;
    DownloadHudState m_hud;
    float m_hudHoldTimer = 0.f;
    bool m_hudDirty = false;
};

} // namespace xciflow
