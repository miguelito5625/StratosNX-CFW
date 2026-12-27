#define TESLA_INIT_IMPL
#include <tesla.hpp>

#include "vgc_overlay_backend.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

using namespace vgc_ovl;

enum class SourceFilter : std::uint8_t {
    All = 0,
    Sd  = 1,
    Usb = 2,
};

enum class JobKind : std::uint8_t {
    None  = 0,
    Scan  = 1,
    Mount = 2,
    Eject = 3,
};

const char* filterLabel(SourceFilter f) {
    switch (f) {
        case SourceFilter::Sd:  return "microSD";
        case SourceFilter::Usb: return "USB";
        case SourceFilter::All:
        default:                return "Todos";
    }
}

std::string fitText(tsl::gfx::Renderer* r, const std::string& text, float fontSize, s32 maxWidth) {
    if (text.empty() || maxWidth <= 16) return text;
    auto [w, h] = r->drawString(text.c_str(), false, 0, 0, fontSize, tsl::style::color::ColorTransparent);
    (void)h;
    if (static_cast<s32>(w) <= maxWidth) return text;
    return r->limitStringLength(text, false, fontSize, maxWidth);
}

// Compact high-readability list row (52px tall, 18px title + 14px badge) for 576px wide overlay.
// Fits ~45-48 characters cleanly without truncation, and scrolls smoothly if even longer.
class CompactListItem : public tsl::elm::ListItem {
public:
    CompactListItem(const std::string& text, const std::string& value = "", u16 rowHeight = 52)
        : tsl::elm::ListItem(text, value), m_rowHeight(rowHeight) {}

    void layout(u16 parentX, u16 parentY, u16 parentWidth, u16 parentHeight) override {
        (void)parentX;
        (void)parentY;
        (void)parentWidth;
        (void)parentHeight;
        this->setBoundaries(this->getX(), this->getY(), this->getWidth(), m_rowHeight);
    }

    void draw(tsl::gfx::Renderer* renderer) override {
        if (this->m_touched && Element::getInputMode() == tsl::InputMode::Touch) {
            renderer->drawRect(ELEMENT_BOUNDS(this), a(tsl::style::color::ColorClickAnimation));
        }

        constexpr float kTitleFont = 18.0F;
        constexpr float kValueFont = 14.0F;

        if (this->m_maxWidth == 0) {
            u32 valW = 0;
            if (!this->m_value.empty()) {
                auto [vw, vh] = renderer->drawString(this->m_value.c_str(), false, 0, 0, kValueFont,
                                                     tsl::style::color::ColorTransparent);
                (void)vh;
                valW = vw;
                m_valWidth = vw;
                this->m_maxWidth = (this->getWidth() > static_cast<s32>(valW + 34))
                    ? static_cast<u32>(this->getWidth() - static_cast<s32>(valW) - 34)
                    : 80u;
            } else {
                m_valWidth = 0;
                this->m_maxWidth = (this->getWidth() > 24) ? static_cast<u32>(this->getWidth() - 24) : 80u;
            }

            auto [tw, th] = renderer->drawString(this->m_text.c_str(), false, 0, 0, kTitleFont,
                                                 tsl::style::color::ColorTransparent);
            (void)th;
            this->m_trunctuated = (tw > this->m_maxWidth);

            if (this->m_trunctuated) {
                this->m_scrollText = this->m_text + "      ";
                auto [sw, sh] = renderer->drawString(this->m_scrollText.c_str(), false, 0, 0, kTitleFont,
                                                     tsl::style::color::ColorTransparent);
                (void)sh;
                this->m_scrollText += this->m_text;
                this->m_textWidth = sw;
                this->m_ellipsisText = renderer->limitStringLength(this->m_text, false, kTitleFont,
                                                                   static_cast<s32>(this->m_maxWidth));
            } else {
                this->m_textWidth = tw;
            }
        }

        renderer->drawRect(this->getX(), this->getY(), this->getWidth(), 1, a(tsl::style::color::ColorFrame));
        renderer->drawRect(this->getX(), this->getBottomBound() - 1, this->getWidth(), 1, a(tsl::style::color::ColorFrame));

        const s32 textBaselineY = this->getY() + static_cast<s32>(m_rowHeight / 2) + 7;
        const s32 valBaselineY  = this->getY() + static_cast<s32>(m_rowHeight / 2) + 5;

        if (this->m_trunctuated) {
            if (this->m_focused) {
                renderer->enableScissoring(this->getX() + 10, this->getY(),
                                           static_cast<s32>(this->m_maxWidth) + 4, this->getHeight());
                renderer->drawString(this->m_scrollText.c_str(), false,
                                     this->getX() + 12 - this->m_scrollOffset, textBaselineY,
                                     kTitleFont, a(tsl::style::color::ColorText));
                renderer->disableScissoring();
                if (this->m_scrollAnimationCounter >= 45) {
                    if (this->m_scrollOffset >= this->m_textWidth) {
                        this->m_scrollOffset = 0;
                        this->m_scrollAnimationCounter = 0;
                    } else {
                        this->m_scrollOffset++;
                    }
                } else {
                    this->m_scrollAnimationCounter++;
                }
            } else {
                renderer->drawString(this->m_ellipsisText.c_str(), false,
                                     this->getX() + 12, textBaselineY,
                                     kTitleFont, a(tsl::style::color::ColorText));
            }
        } else {
            renderer->drawString(this->m_text.c_str(), false,
                                 this->getX() + 12, textBaselineY,
                                 kTitleFont, a(tsl::style::color::ColorText));
        }

        if (!this->m_value.empty()) {
            const s32 valX = this->getRightBound() - static_cast<s32>(m_valWidth) - 10;
            renderer->drawString(this->m_value.c_str(), false, valX, valBaselineY, kValueFont,
                                 this->m_faint ? a(tsl::style::color::ColorDescription)
                                               : a(tsl::style::color::ColorHighlight));
        }
    }

private:
    u16 m_rowHeight = 52;
    u32 m_valWidth  = 0;
};

// Wider custom frame (576 x 720) with compact header & single-line Spanish footer hints.
class XciOverlayFrame : public tsl::elm::HeaderOverlayFrame {
public:
    explicit XciOverlayFrame(u16 headerHeight = 152, const char* footerText = nullptr)
        : tsl::elm::HeaderOverlayFrame(headerHeight),
          m_footerText(footerText ? footerText
                                  : "\uE0E1 Salir   \uE0E0 Montar/Expulsar   \uE0E3 Expulsar   \uE0E2 Refresc.   \uE0E4/\uE0E5 Filtro") {}

    void draw(tsl::gfx::Renderer* renderer) override {
        renderer->fillScreen(a(tsl::style::color::ColorFrameBackground));
        renderer->drawRect(tsl::cfg::FramebufferWidth - 1, 0, 1, tsl::cfg::FramebufferHeight, a(0xF222));

        // Footer separator and single-line crisp control hints across 576px width
        renderer->drawRect(14, tsl::cfg::FramebufferHeight - 54, tsl::cfg::FramebufferWidth - 28, 1,
                           a(tsl::style::color::ColorFrame));
        renderer->drawString(m_footerText.c_str(),
                             false, 18, 696, 15, a(tsl::style::color::ColorText));

        if (this->m_header != nullptr)
            this->m_header->frame(renderer);

        if (this->m_contentElement != nullptr)
            this->m_contentElement->frame(renderer);
    }

    void layout(u16 parentX, u16 parentY, u16 parentWidth, u16 parentHeight) override {
        this->setBoundaries(parentX, parentY, parentWidth, parentHeight);

        if (this->m_contentElement != nullptr) {
            this->m_contentElement->setBoundaries(
                parentX + 20,
                parentY + this->m_headerHeight,
                parentWidth - 48,
                parentHeight - 56 - this->m_headerHeight);
            this->m_contentElement->invalidate();
        }

        if (this->m_header != nullptr) {
            this->m_header->setBoundaries(parentX, parentY, parentWidth, this->m_headerHeight);
            this->m_header->invalidate();
        }
    }

private:
    std::string m_footerText;
};

// Zero-SD-I/O live monitor screen reading fs.mitm RAM counters via "@SdMon:/snapshot.bin".
class SdMonitorGui : public tsl::Gui {
public:
    SdMonitorGui() {
        refreshNow("@SdMon:/");
    }

    tsl::elm::Element* createUI() override {
        auto* frame = new XciOverlayFrame(
            152, "\uE0E1 Volver   \uE0E3 Traza Profunda ON/OFF   \uE0E2 Reiniciar   \uE0ED/\uE0EE Desplazar");

        auto* header = new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
            drawHeader(r, x, y, w, h);
        });

        auto* body = new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
            drawBody(r, x, y, w, h);
        });

        frame->setHeader(header);
        frame->setContent(body);
        return frame;
    }

    void update() override {
        if (++m_tick >= 15u) { // ~4 Hz (every 250 ms), 0 microSD I/O
            m_tick = 0;
            refreshNow("@SdMon:/");
        }
    }

    bool handleInput(u64 keysDown, u64 keysHeld, const HidTouchState& touchPos,
                     HidAnalogStickState joyStickPosLeft, HidAnalogStickState joyStickPosRight) override {
        (void)keysHeld;
        (void)touchPos;
        (void)joyStickPosLeft;
        (void)joyStickPosRight;

        if (keysDown & HidNpadButton_Y) {
            const bool nextOn = !(m_ok && m_snap.deep_trace_enabled != 0);
            refreshNow(nextOn ? "@SdMon:on" : "@SdMon:off");
            return true;
        }
        if (keysDown & HidNpadButton_X) {
            refreshNow("@SdMon:reset");
            return true;
        }
        if (keysDown & (HidNpadButton_Down | HidNpadButton_StickLDown)) {
            if (m_ok && m_scroll + 10 < static_cast<int>(m_snap.entry_count)) {
                ++m_scroll;
            }
            return true;
        }
        if (keysDown & (HidNpadButton_Up | HidNpadButton_StickLUp)) {
            if (m_scroll > 0) --m_scroll;
            return true;
        }
        return false;
    }

private:
    void refreshNow(const char* cmd) {
        VgcSdMonSnapshot next{};
        m_ok = Backend::querySdMonitor(next, cmd);
        if (m_ok) {
            m_snap = next;
            if (m_scroll > 0 && m_scroll >= static_cast<int>(m_snap.entry_count)) {
                m_scroll = 0;
            }
        }
    }

    static std::string formatProcLabel(std::uint64_t pid) {
        const char* friendly = vgcSdMonFriendlyName(pid);
        char buf[64];
        if (friendly) {
            std::snprintf(buf, sizeof(buf), "%s (%04llX)", friendly,
                          static_cast<unsigned long long>(pid & 0xFFFFULL));
        } else {
            std::snprintf(buf, sizeof(buf), "%016llX", static_cast<unsigned long long>(pid));
        }
        return buf;
    }

    void drawHeader(tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
        (void)h;
        r->drawString("Monitor microSD (RAM)", false, x + 20, y + 34, 22, a(tsl::style::color::ColorText));

        const bool deepOn = m_ok && (m_snap.deep_trace_enabled != 0);
        const char* badge = deepOn ? "TRAZA: PROFUNDA" : "TRAZA: BASICA";
        auto [bw, bh] = r->drawString(badge, false, 0, 0, 13, tsl::style::color::ColorTransparent);
        (void)bh;
        const s32 pillW = static_cast<s32>(bw) + 16;
        const s32 pillX = x + w - pillW - 18;
        r->drawRect(pillX, y + 14, pillW, 24,
                    a(deepOn ? tsl::Color{0x0, 0x3, 0x1, 0xE} : tsl::Color{0x2, 0x2, 0x2, 0xD}));
        r->drawString(badge, false, pillX + 8, y + 31, 13,
                      a(deepOn ? tsl::Color{0x5, 0xF, 0x8, 0xF} : tsl::style::color::ColorDescription));

        const s32 cardX = x + 18;
        const s32 cardY = y + 45;
        const s32 cardW = w - 36;
        const s32 cardH = 42;

        if (!m_ok) {
            r->drawRect(cardX, cardY, cardW, cardH, a(tsl::Color{0x4, 0x0, 0x0, 0xE}));
            r->drawRect(cardX, cardY, 4, cardH, a(tsl::Color{0xF, 0x3, 0x3, 0xF}));
            r->drawString("fs.mitm @SdMon no disponible", false, cardX + 12, cardY + 19, 15,
                          a(tsl::Color{0xF, 0x7, 0x7, 0xF}));
            r->drawString("Actualiza atmosphere/package3 con fs.mitm v2.18+", false, cardX + 12, cardY + 36, 13,
                          a(tsl::style::color::ColorDescription));
            r->drawRect(14, y + 146, w - 28, 1, a(tsl::style::color::ColorFrame));
            return;
        }

        const bool busyNow = (m_snap.total_in_flight > 0);
        r->drawRect(cardX, cardY, cardW, cardH,
                    a(busyNow ? tsl::Color{0x4, 0x2, 0x0, 0xE} : tsl::Color{0x0, 0x2, 0x2, 0xD}));
        r->drawRect(cardX, cardY, 4, cardH,
                    a(busyNow ? tsl::Color{0xF, 0x9, 0x2, 0xF} : tsl::Color{0x2, 0xE, 0x8, 0xF}));

        char l1[128], l2[128];
        std::snprintf(l1, sizeof(l1), "Procs SD: %u   \xE2\x80\xA2   En vuelo: %u   \xE2\x80\xA2   Ops/s: %u",
                      m_snap.active_proc_count, m_snap.total_in_flight, m_snap.total_ops_per_sec);
        std::snprintf(l2, sizeof(l2), "Sesiones fsp-srv: %u   \xE2\x80\xA2   Handles SD: %u   \xE2\x80\xA2   0 E/S SD",
                      m_snap.total_fsp_sessions, m_snap.total_sd_handles);
        r->drawString(l1, false, cardX + 12, cardY + 19, 15, a(tsl::style::color::ColorText));
        r->drawString(l2, false, cardX + 12, cardY + 36, 13, a(tsl::style::color::ColorHighlight));

        const s32 barY = y + 94;
        const s32 barH = 44;
        r->drawRect(cardX, barY, cardW, barH, a(tsl::Color{0x1, 0x1, 0x1, 0xC}));
        r->drawRect(cardX, barY, 4, barH, a(deepOn ? tsl::Color{0x3, 0xF, 0x7, 0xF} : tsl::Color{0x5, 0x8, 0xA, 0xF}));

        if (deepOn) {
            r->drawString("Traza profunda activa para nuevas aperturas sdmc:", false,
                          cardX + 12, barY + 18, 13, a(tsl::Color{0x6, 0xF, 0x9, 0xF}));
            r->drawString("Abre un NRO y pulsa HOME para ver bloqueos en vuelo", false,
                          cardX + 12, barY + 36, 12, a(tsl::style::color::ColorDescription));
        } else {
            r->drawString("Modo produccion (bypass directo a fsp-srv sin overhead)", false,
                          cardX + 12, barY + 18, 13, a(tsl::style::color::ColorText));
            r->drawString("Pulsa [Y] si deseas activar traza detallada por archivo", false,
                          cardX + 12, barY + 36, 12, a(tsl::style::color::ColorDescription));
        }

        r->drawRect(14, y + 146, w - 28, 1, a(tsl::style::color::ColorFrame));
    }

    void drawBody(tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
        if (!m_ok) return;
        if (m_snap.entry_count == 0) {
            r->drawString("Sin procesos registrados todavia.", false, x + 8, y + 32, 16,
                          a(tsl::style::color::ColorDescription));
            return;
        }

        constexpr s32 kRowH = 48;
        const int maxVisible = std::max(1, static_cast<int>(h / kRowH));
        const int total = static_cast<int>(m_snap.entry_count);

        for (int row = 0; row < maxVisible && (m_scroll + row) < total; ++row) {
            const auto& e = m_snap.entries[m_scroll + row];
            const s32 ry = y + row * kRowH;

            const bool isInFlight = (e.in_flight_ops > 0);
            const bool isBusy     = (e.ops_per_sec > 0);
            const tsl::Color rowBg = isInFlight ? tsl::Color{0x4, 0x1, 0x0, 0xC}
                                   : ((row & 1) ? tsl::Color{0x1, 0x1, 0x1, 0x8}
                                                : tsl::Color{0x0, 0x0, 0x0, 0x4});
            r->drawRect(x, ry, w, kRowH - 2, a(rowBg));
            r->drawRect(x, ry + kRowH - 2, w, 1, a(tsl::style::color::ColorFrame));

            const std::string name = fitText(r, formatProcLabel(e.program_id), 15.0F, w - 180);
            r->drawString(name.c_str(), false, x + 6, ry + 20, 15,
                          a(isInFlight ? tsl::Color{0xF, 0xA, 0x4, 0xF} : tsl::style::color::ColorText));

            char rightBuf[48];
            std::snprintf(rightBuf, sizeof(rightBuf), "IF:%u  %u op/s", e.in_flight_ops, e.ops_per_sec);
            auto [rw, rh] = r->drawString(rightBuf, false, 0, 0, 14, tsl::style::color::ColorTransparent);
            (void)rh;
            const tsl::Color rightCol = isInFlight ? tsl::Color{0xF, 0x5, 0x3, 0xF}
                                      : (isBusy ? tsl::style::color::ColorHighlight
                                                : tsl::style::color::ColorDescription);
            r->drawString(rightBuf, false, x + w - static_cast<s32>(rw) - 6, ry + 20, 14, a(rightCol));

            const char* tag = (e.flags & VGC_SDMON_FLAG_USB_OVERLAY) ? "OVL"
                            : ((e.flags & VGC_SDMON_FLAG_DEEP_MONITORED) ? "MON" : "DIR");
            char detail[128];
            std::snprintf(detail, sizeof(detail), "S:%u H:%u M:%llu [%s] %s %s",
                          e.active_fsp_sessions, e.active_sd_handles,
                          static_cast<unsigned long long>(e.total_sd_mounts),
                          tag, vgcSdMonOpName(e.last_op),
                          e.last_path[0] ? e.last_path : "-");
            const std::string detFit = fitText(r, detail, 12.0F, w - 12);
            r->drawString(detFit.c_str(), false, x + 6, ry + 39, 12, a(tsl::style::color::ColorDescription));
        }
    }

    VgcSdMonSnapshot m_snap{};
    bool             m_ok     = false;
    int              m_scroll = 0;
    std::uint32_t    m_tick   = 0;
};

// Coordinates one background VGC operation at a time with an on-demand 32 KB thread stack.
// Zero thread / stack memory remains allocated while idle, hidden, or closed.
struct OverlayController {
    std::mutex      mutex;
    CatalogSnapshot catalog{};
    bool            hasScanned = false;

    std::atomic<bool> busy{false};
    std::atomic<bool> jobFinished{false};
    JobKind           activeJob = JobKind::None;
    JobKind           finishedJob = JobKind::None;

    std::string     progressText;
    ActionResult    lastResult{};
    CatalogSnapshot pendingCatalog{};

    // Worker thread resources (allocated only while a job runs, protected by threadMutex)
    std::mutex threadMutex;
    bool       threadActive = false;
    Thread     workerThread{};
    void*      workerStack = nullptr;

    // Job input copy
    bool      jobForceRefresh = false;
    GameEntry jobTargetGame{};

    static void workerEntry(void* arg) {
        auto* self = static_cast<OverlayController*>(arg);
        self->runActiveJob();
    }

    void setProgress(const std::string& msg) {
        std::lock_guard<std::mutex> lk(mutex);
        progressText = msg;
    }

    void runActiveJob() {
        auto cb = [this](const std::string& msg) { setProgress(msg); };

        if (activeJob == JobKind::Scan) {
            CatalogSnapshot snap = Backend::scanCatalog(jobForceRefresh, cb);
            std::lock_guard<std::mutex> lk(mutex);
            pendingCatalog = std::move(snap);
            lastResult     = ActionResult{true, false, ""};
            finishedJob    = JobKind::Scan;
        } else if (activeJob == JobKind::Mount) {
            ActionResult r = Backend::mountGame(jobTargetGame, cb);
            MountedInfo m{};
            RuntimeStatus st{};
            {
                std::vector<GameEntry> copyGames;
                {
                    std::lock_guard<std::mutex> lk(mutex);
                    copyGames = catalog.games;
                }
                Backend::refreshLiveStatus(m, st, &copyGames);
            }
            std::lock_guard<std::mutex> lk(mutex);
            catalog.mounted = m;
            catalog.status  = st;
            lastResult      = std::move(r);
            finishedJob     = JobKind::Mount;
        } else if (activeJob == JobKind::Eject) {
            ActionResult r = Backend::ejectGame(cb);
            MountedInfo m{};
            RuntimeStatus st{};
            {
                std::vector<GameEntry> copyGames;
                {
                    std::lock_guard<std::mutex> lk(mutex);
                    copyGames = catalog.games;
                }
                Backend::refreshLiveStatus(m, st, &copyGames);
            }
            std::lock_guard<std::mutex> lk(mutex);
            catalog.mounted = m;
            catalog.status  = st;
            lastResult      = std::move(r);
            finishedJob     = JobKind::Eject;
        }

        busy.store(false, std::memory_order_release);
        jobFinished.store(true, std::memory_order_release);
    }

    void joinWorkerIfNeeded(bool onlyIfDone = false) {
        std::lock_guard<std::mutex> lk(threadMutex);
        if (!threadActive) return;
        if (onlyIfDone && busy.load(std::memory_order_acquire)) return;
        threadWaitForExit(&workerThread);
        threadClose(&workerThread);
        threadActive = false;
        if (workerStack) {
            std::free(workerStack);
            workerStack = nullptr;
        }
    }

    bool startJob(JobKind kind, bool forceRefresh = false, const GameEntry* target = nullptr) {
        if (busy.load(std::memory_order_acquire)) return false;
        joinWorkerIfNeeded(false);

        std::lock_guard<std::mutex> tlk(threadMutex);
        constexpr std::size_t kWorkerStackSize = 0x8000; // 32 KB aligned stack
        workerStack = std::aligned_alloc(0x1000, kWorkerStackSize);
        if (!workerStack) {
            std::lock_guard<std::mutex> lk(mutex);
            lastResult = ActionResult{false, false, "Sin memoria para hilo de trabajo"};
            return false;
        }

        activeJob       = kind;
        jobForceRefresh = forceRefresh;
        if (target) jobTargetGame = *target;
        else        jobTargetGame = {};

        {
            std::lock_guard<std::mutex> lk(mutex);
            if (kind == JobKind::Scan)       progressText = "Escaneando microSD y USB...";
            else if (kind == JobKind::Mount) progressText = "Validando cabecera XCI...";
            else if (kind == JobKind::Eject) progressText = "Expulsando cartucho virtual...";
        }

        busy.store(true, std::memory_order_release);
        jobFinished.store(false, std::memory_order_release);

        const Result rc = threadCreate(&workerThread, &OverlayController::workerEntry, this,
                                       workerStack, kWorkerStackSize, 0x2C, -2);
        if (R_FAILED(rc)) {
            busy.store(false, std::memory_order_release);
            std::free(workerStack);
            workerStack = nullptr;
            std::lock_guard<std::mutex> lk(mutex);
            lastResult = ActionResult{false, false, "No se pudo iniciar tarea VGC"};
            return false;
        }

        threadActive = true;
        threadStart(&workerThread);
        return true;
    }
};

class MainGui : public tsl::Gui {
public:
    explicit MainGui(OverlayController* ctrl) : m_ctrl(ctrl) {}

    tsl::elm::Element* createUI() override {
        auto* frame = new XciOverlayFrame(152);
        m_list = new tsl::elm::List();

        auto* header = new tsl::elm::CustomDrawer([this](tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
            drawHeader(r, x, y, w, h);
        });

        frame->setHeader(header);
        frame->setContent(m_list);

        rebuildList();
        return frame;
    }

    void onOverlayShown() {
        if (!m_ctrl) return;
        m_feedbackTicks = 0;
        m_usbPollTicks  = 0;

        if (m_ctrl->busy.load(std::memory_order_acquire)) {
            return;
        }

        if (!m_ctrl->hasScanned) {
            m_ctrl->startJob(JobKind::Scan, false);
            return;
        }

        // Fast live refresh of mounted state, sysmodule health, running app, and USB hot-plug generation
        bool prevUsbValid = false;
        std::uint32_t prevUsbGen = 0;
        {
            std::lock_guard<std::mutex> lk(m_ctrl->mutex);
            prevUsbValid = m_ctrl->catalog.status.usb_state_valid;
            prevUsbGen   = m_ctrl->catalog.status.usb_generation;
        }

        bool curUsbValid = false;
        std::uint32_t curUsbGen = 0;
        Backend::peekUsbGeneration(curUsbValid, curUsbGen);
        if (curUsbValid != prevUsbValid || (curUsbValid && curUsbGen != prevUsbGen)) {
            m_ctrl->startJob(JobKind::Scan, false);
            return;
        }

        MountedInfo m{};
        RuntimeStatus st{};
        std::vector<GameEntry> gamesCopy;
        {
            std::lock_guard<std::mutex> lk(m_ctrl->mutex);
            gamesCopy = m_ctrl->catalog.games;
        }
        Backend::refreshLiveStatus(m, st, &gamesCopy);
        {
            std::lock_guard<std::mutex> lk(m_ctrl->mutex);
            m_ctrl->catalog.mounted = m;
            m_ctrl->catalog.status  = st;
        }
        m_needsRebuild = true;
    }

    void update() override {
        ++m_frameTick;
        if (m_feedbackTicks > 0) {
            --m_feedbackTicks;
        }

        if (m_ctrl && m_ctrl->jobFinished.exchange(false, std::memory_order_acq_rel)) {
            m_ctrl->joinWorkerIfNeeded();

            JobKind doneKind = JobKind::None;
            ActionResult res{};
            {
                std::lock_guard<std::mutex> lk(m_ctrl->mutex);
                doneKind = m_ctrl->finishedJob;
                res      = m_ctrl->lastResult;
                if (doneKind == JobKind::Scan) {
                    m_ctrl->catalog    = std::move(m_ctrl->pendingCatalog);
                    m_ctrl->hasScanned = true;
                }
            }

            if (doneKind == JobKind::Mount) {
                if (res.ok) {
                    m_feedbackText.clear();
                    m_feedbackIsErr = false;
                    m_feedbackTicks = 0;
                    m_needsRebuild  = true;
                    rebuildList();
                    m_needsRebuild  = false;
                    // Auto-hide immediately so the user sees the virtual cartridge appear on HOME/game
                    if (auto* ovl = tsl::Overlay::get()) {
                        ovl->hide();
                    }
                    return;
                } else {
                    showFeedback(res.message, true);
                }
            } else if (doneKind == JobKind::Eject) {
                showFeedback(res.message, !res.ok);
            } else if (doneKind == JobKind::Scan && !res.message.empty()) {
                showFeedback(res.message, !res.ok);
            }

            m_needsRebuild = true;
        }

        // Live USB hot-plug polling (~every 1.5 s while overlay is visible and idle):
        // keeps the list fresh if a USB drive disconnects or reconnects while browsing.
        if (m_ctrl && m_ctrl->hasScanned && !m_ctrl->busy.load(std::memory_order_acquire)) {
            if (++m_usbPollTicks >= 90u) {
                m_usbPollTicks = 0;
                bool prevUsbValid = false;
                std::uint32_t prevUsbGen = 0;
                {
                    std::lock_guard<std::mutex> lk(m_ctrl->mutex);
                    prevUsbValid = m_ctrl->catalog.status.usb_state_valid;
                    prevUsbGen   = m_ctrl->catalog.status.usb_generation;
                }
                bool curUsbValid = false;
                std::uint32_t curUsbGen = 0;
                if (Backend::peekUsbGeneration(curUsbValid, curUsbGen) &&
                    (curUsbValid != prevUsbValid || (curUsbValid && curUsbGen != prevUsbGen))) {
                    m_ctrl->startJob(JobKind::Scan, false);
                }
            }
        }

        if (m_needsRebuild) {
            m_needsRebuild = false;
            rebuildList();
        }
    }

    bool handleInput(u64 keysDown, u64 keysHeld, const HidTouchState& touchPos,
                     HidAnalogStickState joyStickPosLeft, HidAnalogStickState joyStickPosRight) override {
        (void)keysHeld;
        (void)touchPos;
        (void)joyStickPosLeft;
        (void)joyStickPosRight;

        if (!m_ctrl) return false;
        const bool isBusy = m_ctrl->busy.load(std::memory_order_acquire);

        // Ignore action shortcuts while a background VGC operation is running (B still closes/hides safely)
        if (isBusy) {
            if (keysDown & (HidNpadButton_A | HidNpadButton_X | HidNpadButton_Y |
                            HidNpadButton_L | HidNpadButton_R)) {
                return true;
            }
            return false;
        }

        if (keysDown & HidNpadButton_X) {
            m_feedbackTicks = 0;
            m_ctrl->startJob(JobKind::Scan, true);
            return true;
        }

        if (keysDown & HidNpadButton_Y) {
            triggerEject();
            return true;
        }

        if (keysDown & HidNpadButton_R) {
            cycleFilter(+1);
            return true;
        }

        if (keysDown & HidNpadButton_L) {
            cycleFilter(-1);
            return true;
        }

        return false;
    }

private:
    void showFeedback(const std::string& msg, bool isErr) {
        m_feedbackText  = msg;
        m_feedbackIsErr = isErr;
        m_feedbackTicks = isErr ? 260 : 180; // ~4.3 s on error/warning, ~3.0 s on info/success
    }

    void cycleFilter(int delta) {
        const int cur = static_cast<int>(m_filter);
        m_filter = static_cast<SourceFilter>((cur + delta + 3) % 3);
        m_needsRebuild = true;
    }

    void triggerMountOrEject(const GameEntry& g) {
        if (!m_ctrl || m_ctrl->busy.load(std::memory_order_acquire)) return;

        MountedInfo mounted{};
        RuntimeStatus status{};
        {
            std::lock_guard<std::mutex> lk(m_ctrl->mutex);
            mounted = m_ctrl->catalog.mounted;
            status  = m_ctrl->catalog.status;
        }

        if (!status.sysmodule_running) {
            showFeedback("Sysm\xC3\xB3""dulo VGC (0562) no responde", true);
            return;
        }
        if (status.running_is_mounted_gc) {
            showFeedback("Cierra el juego del cartucho activo primero", true);
            return;
        }

        if (Backend::isGameMounted(g, mounted)) {
            m_ctrl->startJob(JobKind::Eject, false);
            return;
        }

        if (status.running_is_mk8d && Backend::isTargetMk8d(g)) {
            showFeedback("Cierra Mario Kart 8 antes de cambiarlo", true);
            return;
        }

        if (!g.valid_xci) {
            showFeedback("Archivo XCI inv\xC3\xA1""lido o da\xC3\xB1""ado", true);
            return;
        }

        m_ctrl->startJob(JobKind::Mount, false, &g);
    }

    void triggerEject() {
        if (!m_ctrl || m_ctrl->busy.load(std::memory_order_acquire)) return;

        MountedInfo mounted{};
        RuntimeStatus status{};
        {
            std::lock_guard<std::mutex> lk(m_ctrl->mutex);
            mounted = m_ctrl->catalog.mounted;
            status  = m_ctrl->catalog.status;
        }

        if (!mounted.active) {
            showFeedback("La ranura virtual ya est\xC3\xA1 vac\xC3\xAD""a", false);
            return;
        }
        if (!status.sysmodule_running) {
            showFeedback("Sysm\xC3\xB3""dulo VGC (0562) no responde", true);
            return;
        }
        if (status.running_is_mounted_gc) {
            showFeedback("Cierra el juego del cartucho activo primero", true);
            return;
        }

        m_ctrl->startJob(JobKind::Eject, false);
    }

    void rebuildList() {
        if (!m_list || !m_ctrl) return;

        this->removeFocus();
        m_list->clear();

        CatalogSnapshot snap;
        bool scanned = false;
        {
            std::lock_guard<std::mutex> lk(m_ctrl->mutex);
            snap    = m_ctrl->catalog;
            scanned = m_ctrl->hasScanned;
        }

        // Quick actions at top (compact 48px rows)
        if (snap.mounted.active) {
            const bool blocked = snap.status.running_is_mounted_gc || !snap.status.sysmodule_running;
            auto* ejectItem = new CompactListItem(
                "Expulsar cartucho virtual",
                blocked ? "Bloqueado" : "[Y]", 48);
            ejectItem->setValue(blocked ? "Bloqueado" : "[Y]", blocked);
            ejectItem->setClickListener([this](u64 keys) {
                if (keys & HidNpadButton_A) {
                    triggerEject();
                    return true;
                }
                return false;
            });
            m_list->addItem(ejectItem);
        }

        auto* refreshItem = new CompactListItem("Refrescar lista (SD y USB)", "[X]", 48);
        refreshItem->setValue("[X]", true);
        refreshItem->setClickListener([this](u64 keys) {
            if (keys & HidNpadButton_A) {
                if (m_ctrl && !m_ctrl->busy.load(std::memory_order_acquire)) {
                    m_feedbackTicks = 0;
                    m_ctrl->startJob(JobKind::Scan, true);
                }
                return true;
            }
            return false;
        });
        m_list->addItem(refreshItem);

        auto* sdMonItem = new CompactListItem("Monitor microSD (Procesos en vivo)", "RAM", 48);
        sdMonItem->setValue("RAM", false);
        sdMonItem->setClickListener([](u64 keys) {
            if (keys & HidNpadButton_A) {
                tsl::changeTo<SdMonitorGui>();
                return true;
            }
            return false;
        });
        m_list->addItem(sdMonItem);

        if (!scanned) {
            m_list->addItem(new tsl::elm::CategoryHeader("Escaneando juegos...", true));
            this->restoreFocus();
            return;
        }

        auto addGameRow = [this, &snap](const GameEntry& g) {
            const bool isMounted = Backend::isGameMounted(g, snap.mounted);
            std::string rightVal;
            if (isMounted) {
                rightVal = "\u2605 ACTIVO";
            } else {
                const char* tag = g.is_usb ? "[USB] " : (g.is_split ? "[XC0] " : "[SD] ");
                rightVal = std::string(tag) + Backend::formatSizeCompact(g.size_bytes);
            }

            auto* item = new CompactListItem(g.title, rightVal, 52);
            item->setValue(rightVal, !isMounted);

            GameEntry captured = g;
            item->setClickListener([this, captured](u64 keys) {
                if (keys & HidNpadButton_A) {
                    triggerMountOrEject(captured);
                    return true;
                }
                return false;
            });
            m_list->addItem(item);
        };

        const bool showSd  = (m_filter == SourceFilter::All || m_filter == SourceFilter::Sd);
        const bool showUsb = (m_filter == SourceFilter::All || m_filter == SourceFilter::Usb);
        int shownTotal = 0;

        if (showSd && (snap.sd_count > 0 || m_filter == SourceFilter::Sd)) {
            char hdr[64];
            std::snprintf(hdr, sizeof(hdr), "microSD (%d)", snap.sd_count);
            m_list->addItem(new tsl::elm::CategoryHeader(hdr, true));
            for (const auto& g : snap.games) {
                if (!g.is_usb) {
                    addGameRow(g);
                    ++shownTotal;
                }
            }
            if (snap.sd_count == 0) {
                m_list->addItem(new tsl::elm::CategoryHeader("Sin archivos .xci / .xc0 en microSD", false));
            }
        }

        if (showUsb && (snap.usb_count > 0 || snap.status.usb_connected || m_filter == SourceFilter::Usb)) {
            char hdr[64];
            if (snap.status.usb_usable && snap.status.usb_fs_label[0]) {
                std::snprintf(hdr, sizeof(hdr), "USB %s (%d)", snap.status.usb_fs_label, snap.usb_count);
            } else {
                std::snprintf(hdr, sizeof(hdr), "USB (%d)", snap.usb_count);
            }
            m_list->addItem(new tsl::elm::CategoryHeader(hdr, true));
            for (const auto& g : snap.games) {
                if (g.is_usb) {
                    addGameRow(g);
                    ++shownTotal;
                }
            }
            if (snap.usb_count == 0) {
                if (snap.status.usb_fat32_only) {
                    m_list->addItem(new tsl::elm::CategoryHeader("USB en FAT32 (requiere exFAT o NTFS)", false));
                } else if (!snap.status.usb_connected) {
                    m_list->addItem(new tsl::elm::CategoryHeader("Ning\xC3\xBAn almacenamiento USB conectado", false));
                } else {
                    m_list->addItem(new tsl::elm::CategoryHeader("Sin archivos .xci en USB", false));
                }
            }
        }

        if (shownTotal == 0 && m_filter == SourceFilter::All) {
            m_list->addItem(new tsl::elm::CategoryHeader("No se encontraron juegos .xci / .xc0", true));
        }

        this->restoreFocus();
    }

    void drawHeader(tsl::gfx::Renderer* r, s32 x, s32 y, s32 w, s32 h) {
        (void)h;
        MountedInfo mounted{};
        RuntimeStatus status{};
        int sdCount = 0, usbCount = 0;
        bool isBusy = false;
        std::string prog;

        if (m_ctrl) {
            isBusy = m_ctrl->busy.load(std::memory_order_acquire);
            std::lock_guard<std::mutex> lk(m_ctrl->mutex);
            mounted  = m_ctrl->catalog.mounted;
            status   = m_ctrl->catalog.status;
            sdCount  = m_ctrl->catalog.sd_count;
            usbCount = m_ctrl->catalog.usb_count;
            prog     = m_ctrl->progressText;
        }

        // Row 1: Title + Filter badge
        r->drawString("XCI Loader", false, x + 20, y + 34, 24, a(tsl::style::color::ColorText));

        char filterTag[32];
        std::snprintf(filterTag, sizeof(filterTag), "L/R: %s", filterLabel(m_filter));
        auto [fw, fh] = r->drawString(filterTag, false, 0, 0, 14, tsl::style::color::ColorTransparent);
        (void)fh;
        const s32 pillW = static_cast<s32>(fw) + 18;
        const s32 pillX = x + w - pillW - 18;
        r->drawRect(pillX, y + 14, pillW, 24, a(tsl::Color{0x0, 0x3, 0x4, 0xD}));
        r->drawString(filterTag, false, pillX + 9, y + 31, 14, a(tsl::style::color::ColorHighlight));

        // Row 2: Active virtual cartridge card
        const s32 cardX = x + 18;
        const s32 cardY = y + 45;
        const s32 cardW = w - 36;
        const s32 cardH = 42;

        const tsl::Color cardBg     = mounted.active ? tsl::Color{0x0, 0x2, 0x2, 0xD} : tsl::Color{0x1, 0x1, 0x1, 0xC};
        const tsl::Color cardAccent = mounted.active ? tsl::Color{0x2, 0xE, 0x8, 0xF} : tsl::Color{0x6, 0x6, 0x6, 0xF};
        r->drawRect(cardX, cardY, cardW, cardH, a(cardBg));
        r->drawRect(cardX, cardY, 4, cardH, a(cardAccent));

        if (mounted.active) {
            const std::string titleText = fitText(
                r,
                std::string("\u25CF ") + (mounted.display_name[0] ? mounted.display_name : "Cartucho activo"),
                15.0F, cardW - 22);
            r->drawString(titleText.c_str(), false, cardX + 12, cardY + 19, 15, a(tsl::style::color::ColorText));

            char sub[96];
            const char* src = mounted.is_usb ? "USB" : (mounted.is_split ? "microSD (Split .xc0)" : "microSD");
            std::snprintf(sub, sizeof(sub), "Cartucho montado  \xE2\x80\xA2  %s", src);
            r->drawString(sub, false, cardX + 12, cardY + 36, 13, a(tsl::style::color::ColorHighlight));
        } else {
            r->drawString("\u25CB Ranura virtual vac\xC3\xAD""a", false, cardX + 12, cardY + 19, 15,
                          a(tsl::style::color::ColorDescription));
            r->drawString("Pulsa [A] sobre un juego para montarlo directamente", false, cardX + 12, cardY + 36, 13,
                          a(tsl::Color{0x8, 0x8, 0x8, 0xF}));
        }

        // Row 3: Contextual status / alert / progress banner
        const s32 barY = y + 94;
        const s32 barH = 44;

        tsl::Color barBg     = {0x1, 0x1, 0x1, 0xB};
        tsl::Color barAccent = {0x5, 0x8, 0xA, 0xF};
        tsl::Color line1Col  = tsl::style::color::ColorText;
        tsl::Color line2Col  = tsl::style::color::ColorDescription;
        std::string line1;
        std::string line2;

        if (isBusy) {
            barBg     = {0x0, 0x2, 0x3, 0xE};
            barAccent = tsl::style::color::ColorHighlight;
            line1Col  = tsl::style::color::ColorHighlight;
            static const char* kDots[4] = {"", ".", "..", "..."};
            line1 = prog + kDots[(m_frameTick / 15u) & 3u];
            line2 = "Espera un momento sin retirar la microSD ni el USB";
        } else if (!status.sysmodule_running) {
            barBg     = {0x4, 0x0, 0x0, 0xE};
            barAccent = {0xF, 0x3, 0x3, 0xF};
            line1Col  = {0xF, 0x6, 0x6, 0xF};
            line1     = "Sysm\xC3\xB3""dulo VGC (0562) no responde";
            line2     = "Verifica 4200000000000562 en atmosphere/contents";
        } else if (m_feedbackTicks > 0 && !m_feedbackText.empty()) {
            if (m_feedbackIsErr) {
                barBg     = {0x4, 0x1, 0x0, 0xE};
                barAccent = {0xF, 0x6, 0x2, 0xF};
                line1Col  = {0xF, 0xA, 0x4, 0xF};
                line1     = m_feedbackText;
                line2     = "Acci\xC3\xB3""n detenida por seguridad";
            } else {
                barBg     = {0x0, 0x3, 0x1, 0xE};
                barAccent = {0x3, 0xF, 0x7, 0xF};
                line1Col  = {0x6, 0xF, 0x9, 0xF};
                line1     = m_feedbackText;
                line2     = "Estado actualizado correctamente";
            }
        } else if (status.running_is_mounted_gc) {
            barBg     = {0x4, 0x1, 0x0, 0xE};
            barAccent = {0xF, 0x5, 0x2, 0xF};
            line1Col  = {0xF, 0x9, 0x4, 0xF};
            line1     = "Juego del cartucho abierto";
            line2     = "Ci\xC3\xA9""rralo desde HOME para cambiar o expulsar";
        } else if (status.app_running) {
            barBg     = {0x3, 0x2, 0x0, 0xD};
            barAccent = {0xF, 0xC, 0x2, 0xF};
            line1Col  = {0xF, 0xD, 0x5, 0xF};
            line1     = "App abierta (externa al cartucho)";
            char s2[96];
            std::snprintf(s2, sizeof(s2), "Cambio permitido  \xE2\x80\xA2  SD: %d  \xE2\x80\xA2  USB: %d", sdCount, usbCount);
            line2 = s2;
        } else if (status.usb_fat32_only) {
            barBg     = {0x3, 0x1, 0x0, 0xD};
            barAccent = {0xF, 0x8, 0x2, 0xF};
            line1Col  = {0xF, 0xA, 0x4, 0xF};
            line1     = "USB FAT32 no compatible";
            line2     = "Formatea el USB en exFAT o NTFS";
        } else {
            char s1[112];
            if (status.usb_usable && status.usb_fs_label[0]) {
                std::snprintf(s1, sizeof(s1), "Sysm\xC3\xB3""dulo OK  \xE2\x80\xA2  SD: %d  \xE2\x80\xA2  USB %s: %d",
                              sdCount, status.usb_fs_label, usbCount);
            } else {
                std::snprintf(s1, sizeof(s1), "Sysm\xC3\xB3""dulo OK  \xE2\x80\xA2  SD: %d  \xE2\x80\xA2  USB: %d",
                              sdCount, usbCount);
            }
            line1 = s1;
            line2 = "StratosNX VGC v1.1.0  \xE2\x80\xA2  HOME o dentro de juego";
        }

        r->drawRect(cardX, barY, cardW, barH, a(barBg));
        r->drawRect(cardX, barY, 4, barH, a(barAccent));

        const std::string l1Fit = fitText(r, line1, 14.0F, cardW - 22);
        const std::string l2Fit = fitText(r, line2, 13.0F, cardW - 22);
        r->drawString(l1Fit.c_str(), false, cardX + 12, barY + 18, 14, a(line1Col));
        r->drawString(l2Fit.c_str(), false, cardX + 12, barY + 36, 13, a(line2Col));

        // Bottom divider of header
        r->drawRect(14, y + 146, w - 28, 1, a(tsl::style::color::ColorFrame));
    }

    OverlayController* m_ctrl = nullptr;
    tsl::elm::List*    m_list = nullptr;
    SourceFilter       m_filter = SourceFilter::All;
    bool               m_needsRebuild = false;
    std::uint32_t      m_frameTick = 0;
    std::uint32_t      m_usbPollTicks = 0;

    std::string        m_feedbackText;
    bool               m_feedbackIsErr = false;
    int                m_feedbackTicks = 0;
};

class XciLoaderOverlay : public tsl::Overlay {
public:
    void initServices() override {
        // Deliberately NO persistent fsdevMountSdmc() or extra services here:
        // sdmc: and transient services (sm/pminfo/ncm/ns/devop) are opened only during active operations.
    }

    void exitServices() override {
        m_ctrl.joinWorkerIfNeeded();
    }

    void onShow() override {
        if (m_mainGui) {
            m_mainGui->onOverlayShown();
        }
    }

    void onHide() override {
        // Reap finished worker immediately without stalling HOME/Power button transitions;
        // any in-flight job auto-unmounts sdmc: via ScopedSdmcMount and is joined on show/exit.
        m_ctrl.joinWorkerIfNeeded(true);
    }

    std::unique_ptr<tsl::Gui> loadInitialGui() override {
        auto gui = initially<MainGui>(&m_ctrl);
        m_mainGui = static_cast<MainGui*>(gui.get());
        return gui;
    }

private:
    OverlayController m_ctrl;
    MainGui*          m_mainGui = nullptr;
};

} // namespace

int main(int argc, char** argv) {
    return tsl::loop<XciLoaderOverlay>(argc, argv);
}
