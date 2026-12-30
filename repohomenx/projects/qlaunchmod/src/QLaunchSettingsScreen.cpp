#include "QLaunchSettingsScreen.hpp"
#include "QLaunchArcLayout.hpp"

#include <switchu/frontend_style.hpp>

#ifdef SWITCHU_MENU
#include "smi_commands.hpp"
#endif

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace qlaunchmod {
namespace {

constexpr float kHeaderH       = 88.f;
constexpr float kFooterY       = 648.f;
constexpr float kBodyH         = kFooterY - kHeaderH; // 560.f
constexpr float kSidebarW      = 388.f;
constexpr float kSidebarRowH   = 56.f;
constexpr float kSidebarPadTop = 18.f;
constexpr float kDetailX       = kSidebarW + 48.f;    // 436.f
constexpr float kDetailW       = 1280.f - kDetailX - 48.f; // 796.f
constexpr float kDetailPadTop  = 18.f;

void drawGearIcon(nxui::Renderer& r, float cx, float cy, float outerR,
                  const nxui::Color& ink, const nxui::Color& bg) {
    r.drawCircle({cx, cy}, outerR * 0.68f, ink, 28);
    for (int k = 0; k < 8; ++k) {
        const float ang = k * (arc::kPi * 0.25f);
        const float x0 = cx + std::cos(ang) * (outerR * 0.56f);
        const float y0 = cy + std::sin(ang) * (outerR * 0.56f);
        const float x1 = cx + std::cos(ang) * (outerR * 0.96f);
        const float y1 = cy + std::sin(ang) * (outerR * 0.96f);
        r.drawLine({x0, y0}, {x1, y1}, ink, outerR * 0.28f);
    }
    r.drawCircle({cx, cy}, outerR * 0.34f, bg, 22);
}

void drawHandheldGlyph(nxui::Renderer& r, float x, float y,
                       const nxui::Color& ink, const nxui::Color& cut) {
    constexpr float jcW = 13.f;
    constexpr float scrW = 36.f;
    constexpr float h = 28.f;
    r.drawRoundedRect({x, y, jcW + 4.f, h}, ink, 6.f);
    r.drawRect({x + jcW - 1.f, y, 5.f, h}, ink);
    r.drawRect({x + jcW + 2.f, y, scrW, h}, ink);
    r.drawRoundedRect({x + jcW + 5.f, y + 3.f, scrW - 6.f, h - 6.f}, cut, 1.5f);
    const float rx = x + jcW + scrW + 1.f;
    r.drawRoundedRect({rx - 3.f, y, jcW + 3.f, h}, ink, 6.f);
    r.drawRect({rx - 3.f, y, 5.f, h}, ink);
    r.drawCircle({x + 6.5f, y + 8.5f}, 2.4f, cut, 12);
    r.drawCircle({x + 6.5f, y + 18.5f}, 1.5f, cut, 10);
    r.drawCircle({rx + 6.5f, y + 9.5f}, 1.5f, cut, 10);
    r.drawCircle({rx + 6.5f, y + 18.5f}, 2.4f, cut, 12);
}

void drawPromptCircle(nxui::Renderer& r, float cx, float cy, float rad, const char* letter,
                      nxui::Font* font, const nxui::Color& fill, const nxui::Color& textCol) {
    r.drawCircle({cx, cy}, rad, fill, 22);
    if (font && letter) {
        const float sc = (rad * 1.15f) / std::max(12.f, font->measure("A").y);
        const nxui::Vec2 sz = font->measure(letter);
        r.drawText(letter, {cx - sz.x * sc * 0.5f, cy - sz.y * sc * 0.5f - 0.5f}, font, textCol, sc);
    }
}

#ifdef __SWITCH__
std::string formatIpv4(u32 addr) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%u.%u.%u.%u",
                  addr & 0xFFu, (addr >> 8) & 0xFFu,
                  (addr >> 16) & 0xFFu, (addr >> 24) & 0xFFu);
    return buf;
}

std::string formatMac(const u8* mac) {
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
                  mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    return buf;
}
#endif

} // namespace

void QLaunchSettingsScreen::open() {
    rebuildCategories();
    m_catSel = std::clamp(m_catSel, 0, std::max(0, static_cast<int>(m_cats.size()) - 1));
    m_pane = Pane::Sidebar;
    m_rowSel = m_cats.empty() ? 0 : firstSelectableRow(m_cats[static_cast<std::size_t>(m_catSel)]);
    m_detailScroll = 0.f;
    m_detailScrollTarget = 0.f;
    ensureSidebarScrollVisible();
    m_open = true;
    m_closing = false;
    m_repeatDirV = 0;
    m_repeatDirH = 0;
    if (m_host.playSfx) m_host.playSfx("settings_open");
    if (m_host.requestRedraw) m_host.requestRedraw();
}

void QLaunchSettingsScreen::close(bool playBackSfx) {
    if (!m_open || m_closing) return;
    m_closing = true;
    m_repeatDirV = 0;
    m_repeatDirH = 0;
    if (playBackSfx && m_host.playSfx) m_host.playSfx("back");
    if (m_host.requestRedraw) m_host.requestRedraw();
}

int QLaunchSettingsScreen::firstSelectableRow(const Category& cat) const {
    for (int i = 0; i < static_cast<int>(cat.rows.size()); ++i) {
        if (cat.rows[static_cast<std::size_t>(i)].type != RowType::Section) return i;
    }
    return 0;
}

int QLaunchSettingsScreen::nextSelectableRow(const Category& cat, int from, int dir) const {
    const int n = static_cast<int>(cat.rows.size());
    if (n <= 0) return 0;
    int cur = from + dir;
    while (cur >= 0 && cur < n) {
        if (cat.rows[static_cast<std::size_t>(cur)].type != RowType::Section) return cur;
        cur += dir;
    }
    return from;
}

float QLaunchSettingsScreen::rowHeight(const Row& row) const {
    if (row.type == RowType::Section) return 44.f;
    return row.description.empty() ? 64.f : 86.f;
}

float QLaunchSettingsScreen::rowYOffset(const Category& cat, int rowIdx) const {
    float y = kDetailPadTop;
    const int lim = std::min(rowIdx, static_cast<int>(cat.rows.size()));
    for (int i = 0; i < lim; ++i) {
        y += rowHeight(cat.rows[static_cast<std::size_t>(i)]);
    }
    return y;
}

void QLaunchSettingsScreen::ensureSidebarScrollVisible() {
    const float totalH = kSidebarPadTop * 2.f + static_cast<float>(m_cats.size()) * kSidebarRowH;
    const float maxScroll = std::max(0.f, totalH - kBodyH);
    const float itemTop = kSidebarPadTop + static_cast<float>(m_catSel) * kSidebarRowH;
    const float itemBot = itemTop + kSidebarRowH;
    if (itemTop - 16.f < m_sidebarScrollTarget) {
        m_sidebarScrollTarget = std::max(0.f, itemTop - 16.f);
    } else if (itemBot + 16.f > m_sidebarScrollTarget + kBodyH) {
        m_sidebarScrollTarget = std::min(maxScroll, itemBot + 16.f - kBodyH);
    }
    m_sidebarScrollTarget = std::clamp(m_sidebarScrollTarget, 0.f, maxScroll);
}

void QLaunchSettingsScreen::ensureDetailScrollVisible() {
    if (m_cats.empty()) return;
    const auto& cat = m_cats[static_cast<std::size_t>(m_catSel)];
    const float totalH = rowYOffset(cat, static_cast<int>(cat.rows.size())) + 24.f;
    const float maxScroll = std::max(0.f, totalH - kBodyH);
    if (m_rowSel < 0 || m_rowSel >= static_cast<int>(cat.rows.size())) {
        m_detailScrollTarget = 0.f;
        return;
    }
    const float itemTop = rowYOffset(cat, m_rowSel);
    const float itemBot = itemTop + rowHeight(cat.rows[static_cast<std::size_t>(m_rowSel)]);
    if (itemTop - 24.f < m_detailScrollTarget) {
        m_detailScrollTarget = std::max(0.f, itemTop - 24.f);
    } else if (itemBot + 24.f > m_detailScrollTarget + kBodyH) {
        m_detailScrollTarget = std::min(maxScroll, itemBot + 24.f - kBodyH);
    }
    m_detailScrollTarget = std::clamp(m_detailScrollTarget, 0.f, maxScroll);
}

void QLaunchSettingsScreen::rebuildCategories() {
    m_cats.clear();
    m_cats.reserve(9);

    // 1. Temas y apariencia (qLaunch Mod / HomeNX)
    {
        Category c;
        c.name = "Temas";

        c.rows.push_back({RowType::Section, "Apariencia de qLaunch Mod"});
        {
            Row r;
            r.type = RowType::Selector;
            r.label = "Tema de color del sistema";
            r.description = "Cambia entre Blanco sencillo y Negro sencillo estilo Nintendo Switch.";
            r.options = {"Blanco sencillo", "Negro sencillo"};
            r.intVal = (m_host.isDarkMode && m_host.isDarkMode()) ? 1 : 0;
            r.onChange = [this](Row& self) {
                if (m_host.setDarkMode) m_host.setDarkMode(self.intVal == 1);
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Sonidos al navegar cartuchos";
            r.description = "Reproduce jingles por juego al desplazarse por el carrusel de cartuchos.";
            r.boolVal = m_host.isCartridgeSoundsEnabled ? m_host.isCartridgeSoundsEnabled() : true;
            r.onChange = [this](Row& self) {
                if (m_host.setCartridgeSoundsEnabled) m_host.setCartridgeSoundsEnabled(self.boolVal);
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Jugadores online (OpenPak / Pando)";
            r.description = "Muestra el contador de jugadores activos sobre los cartuchos compatibles.";
            r.boolVal = m_host.isNextendoEnabled ? m_host.isNextendoEnabled() : true;
            r.onChange = [this](Row& self) {
                if (m_host.setNextendoEnabled) m_host.setNextendoEnabled(self.boolVal);
            };
            c.rows.push_back(std::move(r));
        }

        c.rows.push_back({RowType::Section, "Cambiar interfaz HOME (HomeNX)"});
        {
            Row r;
            r.type = RowType::Info;
            r.label = "qLaunch Mod";
            r.valueText = "Activo";
            r.description = "Menu clasico de Nintendo Switch con overlay curvo de cartuchos.";
            c.rows.push_back(std::move(r));
        }
        auto addThemeRow = [&](const char* label, const char* desc, const char* id, const char* disp) {
            Row r;
            r.type = RowType::Action;
            r.label = label;
            r.description = desc;
            r.valueText = "Cambiar";
            r.onTrigger = [this, id, disp]() {
                close(false);
                if (m_host.onSelectTheme) m_host.onSelectTheme(id, disp);
            };
            c.rows.push_back(std::move(r));
        };
        addThemeRow("XCI Flow (Carrusel 3D)", "Vista 3D tipo CoverFlow, Cajas y Canales Wii.",
                    switchu::frontend::kIdXciFlow, "XCIFlow");
        addThemeRow("PS Vita (LiveArea)", "Burbujas circulares y fondo animado estilo LiveArea.",
                    switchu::frontend::kIdPsVita, "PS Vita");
        addThemeRow("CardsNX (Tarjetas)", "Interfaz moderna con tarjetas de portada completas.",
                    switchu::frontend::kIdCards, "CardsNX");
        addThemeRow("HomeNX (Clasico)", "Cuadricula clasica personalizable de HomeNX / SwitchU.",
                    switchu::frontend::kIdHomeNx, "HomeNX");
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Abrir NXToggle";
            r.description = "Utilidad avanzada para alternar HomeNX y actualizar el frontend.";
            r.valueText = "Abrir";
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onOpenNxToggle) m_host.onOpenNxToggle();
            };
            c.rows.push_back(std::move(r));
        }
        m_cats.push_back(std::move(c));
    }

    // 2. Cartuchos XCI
    {
        Category c;
        c.name = "Cartuchos XCI";

        c.rows.push_back({RowType::Section, "Ranura virtual de cartucho"});
        const bool hasMounted = m_host.hasMountedCartridge ? m_host.hasMountedCartridge() : false;
        {
            Row r;
            r.type = RowType::Info;
            r.label = "Cartucho insertado";
            r.valueText = hasMounted
                ? (m_host.mountedCartridgeName ? m_host.mountedCartridgeName() : "Montado")
                : "Ninguno";
            c.rows.push_back(std::move(r));
        }
        if (hasMounted) {
            Row r;
            r.type = RowType::Action;
            r.label = "Expulsar cartucho actual";
            r.description = "Desmonta el archivo XCI actual con animacion de salida en la ranura superior derecha.";
            r.valueText = "Expulsar";
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onEjectCartridge) m_host.onEjectCartridge();
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Re-escanear microSD y USB";
            r.description = "Actualiza la lista de cartuchos XCI y aplicaciones instaladas.";
            r.valueText = "Escanear";
            r.onTrigger = [this]() {
                if (m_host.onRescanXci) m_host.onRescanXci();
                if (m_host.showToast) m_host.showToast("Escaneando cartuchos y aplicaciones...", false);
            };
            c.rows.push_back(std::move(r));
        }

        c.rows.push_back({RowType::Section, "Almacenamiento"});
        {
            Row r;
            r.type = RowType::Info;
            r.label = "Tarjeta microSD";
            r.valueText = m_host.sdStorageSummary ? m_host.sdStorageSummary() : "N/A";
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Info;
            r.label = "Almacenamiento USB";
            r.valueText = m_host.usbStorageSummary ? m_host.usbStorageSummary() : "No conectado";
            c.rows.push_back(std::move(r));
        }
        m_cats.push_back(std::move(c));
    }

    // 3. Internet
    {
        Category c;
        c.name = "Internet";

        std::string ssid = "No conectado";
        std::string ipStr = "No conectado";
        std::string macStr = "N/A";
        bool wifiEnabled = true;
        bool autoDl = true;
#ifdef __SWITCH__
        if (R_SUCCEEDED(nifmInitialize(NifmServiceType_User))) {
            u32 ip = 0;
            if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip != 0) {
                ipStr = formatIpv4(ip);
            }
            NifmNetworkProfileData prof{};
            if (R_SUCCEEDED(nifmGetCurrentNetworkProfile(&prof))) {
                char ssidBuf[33]{};
                std::memcpy(ssidBuf, prof.wireless_setting_data.ssid, 32);
                if (ssidBuf[0] != '\0') ssid = ssidBuf;
            }
            nifmExit();
        }
        setsysGetWirelessLanEnableFlag(&wifiEnabled);
        setsysGetAutomaticApplicationDownloadFlag(&autoDl);
        SetCalMacAddress mac{};
        if (R_SUCCEEDED(setcalInitialize())) {
            if (R_SUCCEEDED(setcalGetWirelessLanMacAddress(&mac))) {
                macStr = formatMac(mac.addr);
            }
            setcalExit();
        }
#endif
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Configuracion de internet";
            r.description = "Red actual: " + ssid;
            r.valueText = "Conectar";
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onNetConnect) m_host.onNetConnect();
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Comunicacion inalambrica (Wi-Fi)";
            r.description = "Activa o desactiva la radio Wi-Fi de la consola.";
            r.boolVal = wifiEnabled;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                setsysSetWirelessLanEnableFlag(self.boolVal);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Descarga automatica de programas";
            r.boolVal = autoDl;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                setsysSetAutomaticApplicationDownloadFlag(self.boolVal);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        c.rows.push_back({RowType::Section, "Estado de la conexion"});
        c.rows.push_back({RowType::Info, "Direccion IP", "", ipStr});
        c.rows.push_back({RowType::Info, "Direccion MAC", "", macStr});
        m_cats.push_back(std::move(c));
    }

    // 4. Pantalla y salida de TV
    {
        Category c;
        c.name = "Pantalla y TV";

        float brightness = 0.65f;
        bool autoBright = false;
        bool burnIn = false;
        int tvRes = 0;
        int rgbRange = 0;
        int albumDest = 0;
#ifdef __SWITCH__
        lblGetCurrentBrightnessSetting(&brightness);
        lblIsAutoBrightnessControlEnabled(&autoBright);
        SetSysBacklightSettings bl{};
        if (R_SUCCEEDED(setsysGetBacklightSettings(&bl))) {
            burnIn = (bl.auto_brightness_flags & 1u) != 0;
        }
        SetSysTvSettings tv{};
        if (R_SUCCEEDED(setsysGetTvSettings(&tv))) {
            tvRes = std::clamp(static_cast<int>(tv.tv_resolution), 0, 2);
            rgbRange = std::clamp(static_cast<int>(tv.rgb_range), 0, 2);
        }
        SetSysPrimaryAlbumStorage stg = SetSysPrimaryAlbumStorage_SdCard;
        setsysGetPrimaryAlbumStorage(&stg);
        albumDest = (stg == SetSysPrimaryAlbumStorage_SdCard) ? 0 : 1;
#endif
        c.rows.push_back({RowType::Section, "Brillo de pantalla"});
        {
            Row r;
            r.type = RowType::Slider;
            r.label = "Brillo de la pantalla";
            r.floatVal = std::clamp(brightness, 0.f, 1.f);
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                lblSetCurrentBrightnessSetting(self.floatVal);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Brillo automatico";
            r.description = "Ajusta el brillo de forma automatica segun la luz ambiental.";
            r.boolVal = autoBright;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                if (self.boolVal) lblEnableAutoBrightnessControl();
                else lblDisableAutoBrightnessControl();
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Reducir retencion de imagen";
            r.boolVal = burnIn;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                SetSysBacklightSettings s{};
                if (R_SUCCEEDED(setsysGetBacklightSettings(&s))) {
                    if (self.boolVal) s.auto_brightness_flags |= 1u;
                    else s.auto_brightness_flags &= ~1u;
                    setsysSetBacklightSettings(&s);
                }
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }

        c.rows.push_back({RowType::Section, "Salida de TV y capturas"});
        {
            Row r;
            r.type = RowType::Selector;
            r.label = "Resolucion de TV";
            r.options = {"Automatica", "1080p", "720p"};
            r.intVal = tvRes;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                SetSysTvSettings s{};
                if (R_SUCCEEDED(setsysGetTvSettings(&s))) {
                    s.tv_resolution = static_cast<s32>(self.intVal);
                    setsysSetTvSettings(&s);
                }
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Selector;
            r.label = "Gama RGB";
            r.options = {"Automatica", "Completa", "Limitada"};
            r.intVal = rgbRange;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                SetSysTvSettings s{};
                if (R_SUCCEEDED(setsysGetTvSettings(&s))) {
                    s.rgb_range = static_cast<s32>(self.intVal);
                    setsysSetTvSettings(&s);
                }
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Selector;
            r.label = "Ubicacion de capturas (Album)";
            r.options = {"Tarjeta microSD", "Memoria interna"};
            r.intVal = albumDest;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                setsysSetPrimaryAlbumStorage(self.intVal == 0
                    ? SetSysPrimaryAlbumStorage_SdCard
                    : SetSysPrimaryAlbumStorage_Nand);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        m_cats.push_back(std::move(c));
    }

    // 5. Sonido
    {
        Category c;
        c.name = "Sonido";

        bool autoMute = false;
        int tvAudioMode = 1;
#ifdef __SWITCH__
        setsysGetSpeakerAutoMuteFlag(&autoMute);
        SetSysAudioOutputMode mode = static_cast<SetSysAudioOutputMode>(1);
        setsysGetAudioOutputMode(SetSysAudioOutputModeTarget_Unknown0, &mode);
        tvAudioMode = std::clamp(static_cast<int>(mode), 0, 2);
#endif
        c.rows.push_back({RowType::Section, "Efectos del menu HOME (qLaunch Mod)"});
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Efectos de sonido del menu";
            r.description = "Activa los sonidos originales del HOME Menu de Nintendo Switch.";
            r.boolVal = m_host.isSoundsEnabled ? m_host.isSoundsEnabled() : true;
            r.onChange = [this](Row& self) {
                if (m_host.setSoundsEnabled) m_host.setSoundsEnabled(self.boolVal);
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Slider;
            r.label = "Volumen de efectos del menu";
            const int vol = m_host.getSoundVolume ? m_host.getSoundVolume() : 85;
            r.floatVal = std::clamp(static_cast<float>(vol) / 100.f, 0.f, 1.f);
            r.onChange = [this](Row& self) {
                if (m_host.setSoundVolume) {
                    m_host.setSoundVolume(static_cast<int>(std::lround(self.floatVal * 100.f)));
                }
            };
            c.rows.push_back(std::move(r));
        }

        c.rows.push_back({RowType::Section, "Audio de la consola"});
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Silenciar al desconectar auriculares";
            r.boolVal = autoMute;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                setsysSetSpeakerAutoMuteFlag(self.boolVal);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Selector;
            r.label = "Sonido del televisor";
            r.options = {"Mono", "Estereo", "Envolvente"};
            r.intVal = tvAudioMode;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                setsysSetAudioOutputMode(SetSysAudioOutputModeTarget_Unknown0,
                                         static_cast<SetSysAudioOutputMode>(self.intVal));
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        m_cats.push_back(std::move(c));
    }

    // 6. Controles y sensores
    {
        Category c;
        c.name = "Controles y sensores";

        float vibVol = 1.f;
        bool usbWired = false;
        bool nfcOn = true;
#ifdef __SWITCH__
        setsysGetVibrationMasterVolume(&vibVol);
        setsysGetUsbFullKeyEnableFlag(&usbWired);
        setsysGetNfcEnableFlag(&nfcOn);
#endif
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Cambiar el modo de sujecion o el orden";
            r.description = "Abre el menu oficial para vincular o reordenar Joy-Con y Pro Controller.";
            r.valueText = "Abrir";
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onControllerPairing) m_host.onControllerPairing();
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Buscar controles";
            r.description = "Hace vibrar los controles vinculados para localizarlos.";
            r.valueText = "Buscar";
            r.onTrigger = [this]() {
                if (m_host.onFindControllers) m_host.onFindControllers();
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Cambiar la asignacion de botones";
            r.valueText = "Abrir";
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onControllerRemapping) m_host.onControllerRemapping();
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Slider;
            r.label = "Intensidad de vibracion";
            r.floatVal = std::clamp(vibVol, 0.f, 1.f);
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                setsysSetVibrationMasterVolume(self.floatVal);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Comunicacion por cable (Pro Controller)";
            r.boolVal = usbWired;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                setsysSetUsbFullKeyEnableFlag(self.boolVal);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "NFC (amiibo)";
            r.boolVal = nfcOn;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                setsysSetNfcEnableFlag(self.boolVal);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        m_cats.push_back(std::move(c));
    }

    // 7. Modo de espera y energia
    {
        Category c;
        c.name = "Modo de espera";

        int handheldPlan = 3;
        int consolePlan = 0;
        bool mediaSleep = false;
        bool wakeOnAc = true;
#ifdef __SWITCH__
        SetSysSleepSettings sl{};
        if (R_SUCCEEDED(setsysGetSleepSettings(&sl))) {
            handheldPlan = std::clamp(static_cast<int>(sl.handheld_sleep_plan), 0, 5);
            consolePlan = std::clamp(static_cast<int>(sl.console_sleep_plan), 0, 5);
            mediaSleep = (sl.flags & (1u << 0)) != 0;
            wakeOnAc = (sl.flags & (1u << 1)) != 0;
        }
#endif
        c.rows.push_back({RowType::Section, "Espera automatica"});
        {
            Row r;
            r.type = RowType::Selector;
            r.label = "Espera automatica (en modo portatil)";
            r.options = {"1 min", "3 min", "5 min", "10 min", "30 min", "Nunca"};
            r.intVal = handheldPlan;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                SetSysSleepSettings s{};
                setsysGetSleepSettings(&s);
                s.handheld_sleep_plan = std::clamp(self.intVal, 0, 5);
                setsysSetSleepSettings(&s);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Selector;
            r.label = "Espera automatica (en televisor)";
            r.options = {"1 hora", "2 horas", "3 horas", "6 horas", "12 horas", "Nunca"};
            r.intVal = consolePlan;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                SetSysSleepSettings s{};
                setsysGetSleepSettings(&s);
                s.console_sleep_plan = std::clamp(self.intVal, 0, 5);
                setsysSetSleepSettings(&s);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Suspender al reproducir multimedia";
            r.boolVal = mediaSleep;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                SetSysSleepSettings s{};
                setsysGetSleepSettings(&s);
                if (self.boolVal) s.flags |= (1u << 0);
                else s.flags &= ~(1u << 0);
                setsysSetSleepSettings(&s);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Activar al desconectar corriente";
            r.boolVal = wakeOnAc;
            r.onChange = [](Row& self) {
#ifdef __SWITCH__
                SetSysSleepSettings s{};
                setsysGetSleepSettings(&s);
                if (self.boolVal) s.flags |= (1u << 1);
                else s.flags &= ~(1u << 1);
                setsysSetSleepSettings(&s);
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }

        c.rows.push_back({RowType::Section, "Opciones de energia"});
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Activar modo de espera";
            r.valueText = "Suspender";
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onSleep) m_host.onSleep();
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Reiniciar consola";
            r.valueText = "Reiniciar";
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onReboot) m_host.onReboot();
            };
            c.rows.push_back(std::move(r));
        }
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Apagar consola";
            r.valueText = "Apagar";
            r.danger = true;
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onShutdown) m_host.onShutdown();
            };
            c.rows.push_back(std::move(r));
        }
        m_cats.push_back(std::move(c));
    }

    // 8. Perfil de usuario
    {
        Category c;
        c.name = "Usuario";

        const std::string uname = (m_host.activeUserName && !m_host.activeUserName().empty())
            ? m_host.activeUserName() : "Usuario";
        c.rows.push_back({RowType::Info, "Perfil activo", "Usuario predeterminado al abrir juegos y cartuchos.", uname});
        {
            Row r;
            r.type = RowType::Action;
            r.label = "Cambiar perfil de usuario";
            r.description = "Abre el selector de perfiles para elegir otro usuario.";
            r.valueText = "Elegir";
            r.onTrigger = [this]() {
                close(false);
                if (m_host.onChangeProfile) m_host.onChangeProfile();
            };
            c.rows.push_back(std::move(r));
        }
        m_cats.push_back(std::move(c));
    }

    // 9. Consola (System info & clock)
    {
        Category c;
        c.name = "Consola";

        std::string fwStr = "N/A";
        std::string cfwStr = "StratosNX CFW";
        std::string emuStr = "SysNAND";
        std::string nickStr = "Nintendo Switch";
        std::string serialStr = "N/A";
        std::string tzStr = "N/A";
        bool autoClock = true;
#ifdef __SWITCH__
        SetSysFirmwareVersion fw{};
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) fwStr = fw.display_version;
        u64 cfg = 0;
        if (R_SUCCEEDED(splGetConfig(static_cast<SplConfigItem>(65000), &cfg))) {
            char buf[64]{};
            std::snprintf(buf, sizeof(buf), "Atmosphere %u.%u.%u",
                          static_cast<unsigned>((cfg >> 56) & 0xFFu),
                          static_cast<unsigned>((cfg >> 48) & 0xFFu),
                          static_cast<unsigned>((cfg >> 40) & 0xFFu));
            cfwStr = buf;
        }
        u64 emu = 0;
        if (R_SUCCEEDED(splGetConfig(static_cast<SplConfigItem>(65007), &emu)) && emu != 0) {
            emuStr = "Activo (EmuMMC)";
        }
        SetSysDeviceNickName nick{};
        if (R_SUCCEEDED(setsysGetDeviceNickname(&nick))) nickStr = nick.nickname;
        SetSysSerialNumber sn{};
        if (R_SUCCEEDED(setsysGetSerialNumber(&sn))) serialStr = sn.number;
        TimeLocationName tz{};
        if (R_SUCCEEDED(timeGetDeviceLocationName(&tz))) tzStr = tz.name;
        setsysIsUserSystemClockAutomaticCorrectionEnabled(&autoClock);
#endif
        c.rows.push_back({RowType::Section, "Informacion del sistema"});
        c.rows.push_back({RowType::Info, "Version del sistema", "", fwStr});
        c.rows.push_back({RowType::Info, "Custom Firmware", "", cfwStr});
        c.rows.push_back({RowType::Info, "Entorno de arranque", "", emuStr});
        c.rows.push_back({RowType::Info, "Apodo de la consola", "", nickStr});
        c.rows.push_back({RowType::Info, "Numero de serie", "", serialStr});
        c.rows.push_back({RowType::Info, "Zona horaria", "", tzStr});
        {
            Row r;
            r.type = RowType::Toggle;
            r.label = "Sincronizar reloj por internet";
            r.description = "Mantiene la hora y fecha actualizadas automaticamente.";
            r.boolVal = autoClock;
            r.onChange = [this](Row& self) {
#ifdef SWITCHU_MENU
                if (R_FAILED(switchu::menu::smi_cmd::setInternetTimeSync(self.boolVal))) {
                    self.boolVal = !self.boolVal;
                    if (m_host.showToast) m_host.showToast("No se pudo cambiar la sincronizacion horaria", true);
                }
#else
                (void)self;
#endif
            };
            c.rows.push_back(std::move(r));
        }
        m_cats.push_back(std::move(c));
    }
}

void QLaunchSettingsScreen::rebuildCurrentCategory() {
    const int savedCat = m_catSel;
    const int savedRow = m_rowSel;
    rebuildCategories();
    m_catSel = std::clamp(savedCat, 0, std::max(0, static_cast<int>(m_cats.size()) - 1));
    if (!m_cats.empty()) {
        const auto& cat = m_cats[static_cast<std::size_t>(m_catSel)];
        m_rowSel = std::clamp(savedRow, 0, std::max(0, static_cast<int>(cat.rows.size()) - 1));
        if (!cat.rows.empty() && cat.rows[static_cast<std::size_t>(m_rowSel)].type == RowType::Section) {
            m_rowSel = firstSelectableRow(cat);
        }
    }
}

void QLaunchSettingsScreen::triggerRowActivate(Row& row) {
    switch (row.type) {
        case RowType::Toggle:
            row.boolVal = !row.boolVal;
            if (row.onChange) row.onChange(row);
            if (m_host.playSfx) m_host.playSfx(row.boolVal ? "toggle_on" : "toggle_off");
            break;
        case RowType::Selector:
            if (!row.options.empty()) {
                row.intVal = (row.intVal + 1) % static_cast<int>(row.options.size());
                if (row.onChange) row.onChange(row);
                if (m_host.playSfx) m_host.playSfx("select");
            }
            break;
        case RowType::Action:
            if (m_host.playSfx) m_host.playSfx("select");
            if (row.onTrigger) row.onTrigger();
            break;
        case RowType::Slider:
            adjustRowHorizontal(row, +1);
            break;
        case RowType::Info:
        case RowType::Section:
        default:
            if (m_host.playSfx) m_host.playSfx("list_limit");
            break;
    }
    if (m_host.requestRedraw) m_host.requestRedraw();
}

void QLaunchSettingsScreen::adjustRowHorizontal(Row& row, int dir) {
    if (row.type == RowType::Slider) {
        const float next = std::clamp(row.floatVal + dir * 0.05f, 0.f, 1.f);
        if (std::abs(next - row.floatVal) > 0.001f) {
            row.floatVal = next;
            if (row.onChange) row.onChange(row);
            if (m_host.playSfx) m_host.playSfx("slider_tick");
        } else {
            if (m_host.playSfx) m_host.playSfx("list_limit");
        }
    } else if (row.type == RowType::Selector && !row.options.empty()) {
        const int n = static_cast<int>(row.options.size());
        const int next = std::clamp(row.intVal + dir, 0, n - 1);
        if (next != row.intVal) {
            row.intVal = next;
            if (row.onChange) row.onChange(row);
            if (m_host.playSfx) m_host.playSfx("settings_move");
        } else {
            if (m_host.playSfx) m_host.playSfx("list_limit");
        }
    } else if (row.type == RowType::Toggle) {
        const bool next = (dir > 0);
        if (next != row.boolVal) {
            row.boolVal = next;
            if (row.onChange) row.onChange(row);
            if (m_host.playSfx) m_host.playSfx(row.boolVal ? "toggle_on" : "toggle_off");
        } else if (dir < 0) {
            m_pane = Pane::Sidebar;
            if (m_host.playSfx) m_host.playSfx("settings_move");
        } else {
            if (m_host.playSfx) m_host.playSfx("list_limit");
        }
    } else if (dir < 0) {
        m_pane = Pane::Sidebar;
        if (m_host.playSfx) m_host.playSfx("settings_move");
    }
    if (m_host.requestRedraw) m_host.requestRedraw();
}

void QLaunchSettingsScreen::update(float dt, const nxui::Input& in) {
    if (!m_open && m_anim <= 0.001f) return;

    // 1. Advance smooth enter/exit transition
    if (m_closing) {
        m_anim = std::max(0.f, m_anim - dt / 0.17f);
        if (m_anim <= 0.001f) {
            m_anim = 0.f;
            m_open = false;
            m_closing = false;
        }
        if (m_host.requestRedraw) m_host.requestRedraw();
        return;
    } else if (m_anim < 1.f) {
        m_anim = std::min(1.f, m_anim + dt / 0.22f);
        if (m_host.requestRedraw) m_host.requestRedraw();
    }

    // 2. Smooth exponential scroll for both columns
    const float k = 1.f - std::exp(-14.f * dt);
    m_sidebarScroll += (m_sidebarScrollTarget - m_sidebarScroll) * k;
    if (std::abs(m_sidebarScroll - m_sidebarScrollTarget) < 0.2f) m_sidebarScroll = m_sidebarScrollTarget;
    m_detailScroll += (m_detailScrollTarget - m_detailScroll) * k;
    if (std::abs(m_detailScroll - m_detailScrollTarget) < 0.2f) m_detailScroll = m_detailScrollTarget;

    if (m_cats.empty()) return;
    using B = nxui::Button;

    // 3. Back / Close
    if (in.isDown(B::B)) {
        if (m_pane == Pane::Detail) {
            m_pane = Pane::Sidebar;
            if (m_host.playSfx) m_host.playSfx("back");
            if (m_host.requestRedraw) m_host.requestRedraw();
        } else {
            close(true);
        }
        return;
    }

    // 4. Vertical navigation with smooth repeat & authentic Switch boundary bump
    const bool upDown   = in.isDown(B::DUp)   || in.isDown(B::LStickU);
    const bool downDown = in.isDown(B::DDown) || in.isDown(B::LStickD);
    const bool upHeld   = in.isHeld(B::DUp)   || in.isHeld(B::LStickU);
    const bool downHeld = in.isHeld(B::DDown) || in.isHeld(B::LStickD);

    auto stepVertical = [&](int dir, bool allowLimitSfx) {
        if (m_pane == Pane::Sidebar) {
            const int n = static_cast<int>(m_cats.size());
            const int next = std::clamp(m_catSel + dir, 0, n - 1);
            if (next != m_catSel) {
                m_catSel = next;
                m_rowSel = firstSelectableRow(m_cats[static_cast<std::size_t>(m_catSel)]);
                m_detailScroll = 0.f;
                m_detailScrollTarget = 0.f;
                ensureSidebarScrollVisible();
                if (m_host.playSfx) m_host.playSfx("settings_move");
                if (m_host.requestRedraw) m_host.requestRedraw();
            } else if (allowLimitSfx && m_host.playSfx) {
                m_host.playSfx("list_limit");
            }
        } else {
            const auto& cat = m_cats[static_cast<std::size_t>(m_catSel)];
            const int next = nextSelectableRow(cat, m_rowSel, dir);
            if (next != m_rowSel) {
                m_rowSel = next;
                ensureDetailScrollVisible();
                if (m_host.playSfx) m_host.playSfx("settings_move");
                if (m_host.requestRedraw) m_host.requestRedraw();
            } else if (allowLimitSfx && m_host.playSfx) {
                m_host.playSfx("list_limit");
            }
        }
    };

    if (upDown) {
        stepVertical(-1, true);
        m_repeatDirV = -1;
        m_repeatTimerV = 0.28f;
    } else if (downDown) {
        stepVertical(+1, true);
        m_repeatDirV = +1;
        m_repeatTimerV = 0.28f;
    } else if ((m_repeatDirV < 0 && upHeld) || (m_repeatDirV > 0 && downHeld)) {
        m_repeatTimerV -= dt;
        if (m_repeatTimerV <= 0.f) {
            stepVertical(m_repeatDirV, false);
            m_repeatTimerV = 0.09f;
        }
    } else {
        m_repeatDirV = 0;
    }

    // 5. Horizontal navigation (Switch between Sidebar <-> Detail, or adjust Slider/Selector)
    const bool leftDown  = in.isDown(B::DLeft)  || in.isDown(B::LStickL);
    const bool rightDown = in.isDown(B::DRight) || in.isDown(B::LStickR);
    const bool leftHeld  = in.isHeld(B::DLeft)  || in.isHeld(B::LStickL);
    const bool rightHeld = in.isHeld(B::DRight) || in.isHeld(B::LStickR);

    auto& curCat = m_cats[static_cast<std::size_t>(m_catSel)];
    if (m_pane == Pane::Sidebar) {
        if (rightDown || in.isDown(B::A)) {
            if (!curCat.rows.empty()) {
                m_pane = Pane::Detail;
                m_rowSel = firstSelectableRow(curCat);
                ensureDetailScrollVisible();
                if (m_host.playSfx) m_host.playSfx(in.isDown(B::A) ? "select" : "settings_move");
                if (m_host.requestRedraw) m_host.requestRedraw();
            }
            return;
        }
        if (leftDown && m_host.playSfx) {
            m_host.playSfx("list_limit");
        }
    } else if (m_rowSel >= 0 && m_rowSel < static_cast<int>(curCat.rows.size())) {
        Row& row = curCat.rows[static_cast<std::size_t>(m_rowSel)];
        if (in.isDown(B::A)) {
            triggerRowActivate(row);
            return;
        }
        if (leftDown) {
            if (row.type == RowType::Slider || row.type == RowType::Selector) {
                adjustRowHorizontal(row, -1);
                m_repeatDirH = -1;
                m_repeatTimerH = 0.28f;
            } else {
                m_pane = Pane::Sidebar;
                if (m_host.playSfx) m_host.playSfx("settings_move");
                if (m_host.requestRedraw) m_host.requestRedraw();
            }
        } else if (rightDown) {
            if (row.type == RowType::Slider || row.type == RowType::Selector || row.type == RowType::Toggle) {
                adjustRowHorizontal(row, +1);
                m_repeatDirH = +1;
                m_repeatTimerH = 0.28f;
            } else if (m_host.playSfx) {
                m_host.playSfx("list_limit");
            }
        } else if (row.type == RowType::Slider && ((m_repeatDirH < 0 && leftHeld) || (m_repeatDirH > 0 && rightHeld))) {
            m_repeatTimerH -= dt;
            if (m_repeatTimerH <= 0.f) {
                adjustRowHorizontal(row, m_repeatDirH);
                m_repeatTimerH = 0.07f;
            }
        } else {
            m_repeatDirH = 0;
        }
    }

    // 6. Touchscreen support on both sidebar and detail panel + bottom bar back
    if (in.touchUp()) {
        const float tx = in.touchX(), ty = in.touchY();
        if (ty >= kFooterY && tx >= 920.f) {
            close(true);
            return;
        }
        if (ty > kHeaderH && ty < kFooterY) {
            if (tx < kSidebarW) {
                const float relY = (ty - kHeaderH) + m_sidebarScroll - kSidebarPadTop;
                const int idx = static_cast<int>(std::floor(relY / kSidebarRowH));
                if (idx >= 0 && idx < static_cast<int>(m_cats.size())) {
                    m_pane = Pane::Sidebar;
                    if (idx != m_catSel) {
                        m_catSel = idx;
                        m_rowSel = firstSelectableRow(m_cats[static_cast<std::size_t>(m_catSel)]);
                        m_detailScroll = 0.f;
                        m_detailScrollTarget = 0.f;
                        ensureSidebarScrollVisible();
                    }
                    if (m_host.playSfx) m_host.playSfx("settings_move");
                    if (m_host.requestRedraw) m_host.requestRedraw();
                }
            } else {
                const float relY = (ty - kHeaderH) + m_detailScroll;
                auto& cat = m_cats[static_cast<std::size_t>(m_catSel)];
                float y = kDetailPadTop;
                for (int i = 0; i < static_cast<int>(cat.rows.size()); ++i) {
                    const float h = rowHeight(cat.rows[static_cast<std::size_t>(i)]);
                    if (relY >= y && relY <= y + h) {
                        if (cat.rows[static_cast<std::size_t>(i)].type != RowType::Section) {
                            m_pane = Pane::Detail;
                            m_rowSel = i;
                            ensureDetailScrollVisible();
                            triggerRowActivate(cat.rows[static_cast<std::size_t>(i)]);
                        }
                        break;
                    }
                    y += h;
                }
            }
        }
    }
}

void QLaunchSettingsScreen::render(nxui::Renderer& r,
                                   nxui::Font* titleFont,
                                   nxui::Font* subFont,
                                   nxui::Font* badgeFont,
                                   nxui::Font* menuFont,
                                   float nowSec) const {
    if (!isActive() || m_anim <= 0.002f) return;

    const float t = arc::clamp01(m_anim);
    const float ease = m_closing ? (t * t) : arc::easeOutCubic(t);
    const float slideX = (1.f - ease) * 32.f;

    const bool dark = (m_host.isDarkMode && m_host.isDarkMode());

    // Authentic Nintendo Switch System Settings palette (Basic White / Basic Black)
    const nxui::Color bgMain = dark
        ? nxui::Color(0.176f, 0.176f, 0.184f, ease)
        : nxui::Color(0.922f, 0.922f, 0.922f, ease);
    const nxui::Color bgSidebar = dark
        ? nxui::Color(0.152f, 0.156f, 0.165f, ease)
        : nxui::Color(0.945f, 0.945f, 0.950f, ease);
    const nxui::Color cardFocus = dark
        ? nxui::Color(0.228f, 0.236f, 0.252f, ease)
        : nxui::Color(1.000f, 1.000f, 1.000f, ease);
    const nxui::Color ink = dark
        ? nxui::Color(0.95f, 0.96f, 0.98f, ease)
        : nxui::Color(0.16f, 0.17f, 0.19f, ease);
    const nxui::Color mutedInk = dark
        ? nxui::Color(0.64f, 0.67f, 0.72f, ease)
        : nxui::Color(0.42f, 0.44f, 0.48f, ease);
    const nxui::Color divider = dark
        ? nxui::Color(0.30f, 0.31f, 0.34f, 0.90f * ease)
        : nxui::Color(0.79f, 0.80f, 0.82f, 0.95f * ease);
    const nxui::Color headerLine = dark
        ? nxui::Color(0.85f, 0.87f, 0.90f, 0.35f * ease)
        : nxui::Color(0.18f, 0.19f, 0.21f, 0.55f * ease);
    const nxui::Color accentText = dark
        ? nxui::Color(0.08f, 0.88f, 0.84f, ease)
        : nxui::Color(0.14f, 0.36f, 0.82f, ease);
    const nxui::Color barAccent = dark
        ? nxui::Color(0.06f, 0.88f, 0.84f, ease)
        : nxui::Color(0.00f, 0.72f, 0.82f, ease);

    const float pulse = 0.5f + 0.5f * std::sin(nowSec * 5.2f);
    const nxui::Color focusBorder(
        0.04f + 0.14f * pulse,
        0.80f + 0.16f * pulse,
        0.86f + 0.10f * pulse,
        ease);

    // 1. Fullscreen official Switch System Settings surface
    r.drawRect({slideX, 0.f, 1280.f, 720.f}, bgMain);
    r.drawRect({slideX, kHeaderH, kSidebarW, kBodyH}, bgSidebar);

    // 2. Top Header: Gear icon + "Configuración de la consola" + thin horizontal divider
    drawGearIcon(r, slideX + 74.f, 46.f, 17.f, ink, bgMain);
    if (titleFont) {
        r.drawText("Configuracion de la consola", {slideX + 106.f, 30.f}, titleFont, ink, 0.96f);
    }
    r.drawRect({slideX + 32.f, kHeaderH, 1216.f, 1.5f}, headerLine);

    // Vertical column separator between left sidebar and right detail panel
    r.drawRect({slideX + kSidebarW, kHeaderH, 1.5f, kBodyH}, divider);

    // 3. Left Column: Scrollable Category Sidebar with vertical turquoise indicator
    r.pushClipRect({slideX, kHeaderH + 1.f, kSidebarW, kBodyH - 2.f});
    for (int i = 0; i < static_cast<int>(m_cats.size()); ++i) {
        const float y = kHeaderH + kSidebarPadTop + static_cast<float>(i) * kSidebarRowH - m_sidebarScroll;
        if (y + kSidebarRowH < kHeaderH - 10.f || y > kFooterY + 10.f) continue;

        const bool isActiveCat = (i == m_catSel);
        const bool isFocused = (m_pane == Pane::Sidebar && isActiveCat);
        const nxui::Rect rowRc{slideX + 26.f, y + 3.f, kSidebarW - 44.f, kSidebarRowH - 6.f};

        if (isFocused) {
            r.drawRoundedRect(rowRc, cardFocus, 4.f);
            r.drawRoundedRectOutline(rowRc.expanded(2.f), focusBorder.withAlpha(0.28f * ease), 6.f, 4.f);
            r.drawRoundedRectOutline(rowRc, focusBorder, 4.f, 3.6f);
        }

        // Classic Nintendo Switch vertical accent bar on active category
        if (isActiveCat) {
            r.drawRoundedRect({rowRc.x + 12.f, rowRc.y + 11.f, 4.5f, rowRc.height - 22.f}, barAccent, 2.f);
        }

        if (menuFont) {
            const nxui::Color txtCol = isActiveCat ? accentText : ink;
            constexpr float sc = 0.95f;
            const nxui::Vec2 sz = menuFont->measure(m_cats[static_cast<std::size_t>(i)].name);
            r.drawText(m_cats[static_cast<std::size_t>(i)].name,
                       {rowRc.x + 28.f, rowRc.y + (rowRc.height - sz.y * sc) * 0.5f},
                       menuFont, txtCol, sc);
        }
    }
    r.popClipRect();

    // 4. Right Column: Detail Panel with hairline dividers, toggles, selectors, sliders & descriptions
    if (!m_cats.empty() && m_catSel >= 0 && m_catSel < static_cast<int>(m_cats.size())) {
        const auto& cat = m_cats[static_cast<std::size_t>(m_catSel)];
        r.pushClipRect({slideX + kSidebarW + 2.f, kHeaderH + 1.f, 1280.f - kSidebarW - 2.f, kBodyH - 2.f});

        float curY = kHeaderH + kDetailPadTop - m_detailScroll;
        for (int i = 0; i < static_cast<int>(cat.rows.size()); ++i) {
            const auto& row = cat.rows[static_cast<std::size_t>(i)];
            const float h = rowHeight(row);

            if (curY + h >= kHeaderH - 12.f && curY <= kFooterY + 12.f) {
                const float x = slideX + kDetailX;
                const float w = kDetailW;

                if (row.type == RowType::Section) {
                    if (subFont) {
                        r.drawText(row.label, {x + 12.f, curY + 14.f}, subFont, mutedInk, 0.88f);
                    }
                    r.drawRect({x, curY + h - 1.f, w, 1.f}, divider);
                } else {
                    const bool isFocused = (m_pane == Pane::Detail && i == m_rowSel);
                    const nxui::Rect rc{x, curY + 2.f, w, h - 4.f};

                    if (isFocused) {
                        r.drawRoundedRect(rc, cardFocus, 4.f);
                        r.drawRoundedRectOutline(rc.expanded(2.f), focusBorder.withAlpha(0.28f * ease), 6.f, 4.f);
                        r.drawRoundedRectOutline(rc, focusBorder, 4.f, 3.6f);
                    } else {
                        // Hairline horizontal separator beneath each option (official Switch Settings look)
                        r.drawRect({x + 6.f, curY + h - 1.f, w - 12.f, 1.f}, divider);
                    }

                    // Label & optional brief description on the left
                    const nxui::Color lblCol = row.danger
                        ? nxui::Color(0.88f, 0.22f, 0.24f, ease)
                        : ink;
                    const float labelY = row.description.empty() ? (rc.y + (rc.height - 20.f) * 0.5f) : (rc.y + 14.f);
                    if (menuFont) {
                        r.drawText(row.label, {rc.x + 22.f, labelY}, menuFont, lblCol, 0.94f);
                    }
                    if (!row.description.empty() && subFont) {
                        std::string desc = row.description;
                        if (desc.size() > 64) desc = desc.substr(0, 62) + "..";
                        r.drawText(desc, {rc.x + 22.f, rc.y + 44.f}, subFont, mutedInk, 0.80f);
                    }

                    // Right-hand control rendering by row type
                    const float midY = rc.y + (row.description.empty() ? rc.height * 0.5f : 26.f);
                    if (row.type == RowType::Toggle && subFont) {
                        const char* stTxt = row.boolVal ? "Activado" : "Desactivado";
                        const nxui::Color stCol = row.boolVal ? accentText : mutedInk;
                        const nxui::Vec2 sz = subFont->measure(stTxt);
                        constexpr float sc = 0.90f;
                        const float swW = 46.f, swH = 24.f, swR = 12.f;
                        const float swX = rc.right() - 22.f - swW;
                        const float swY = midY - swH * 0.5f;
                        r.drawText(stTxt, {swX - 14.f - sz.x * sc, midY - sz.y * sc * 0.5f}, subFont, stCol, sc);
                        const nxui::Color track = row.boolVal
                            ? barAccent
                            : (dark ? nxui::Color(0.32f, 0.34f, 0.38f, ease) : nxui::Color(0.72f, 0.74f, 0.78f, ease));
                        r.drawRoundedRect({swX, swY, swW, swH}, track, swR);
                        const float knobCx = row.boolVal ? (swX + swW - swR) : (swX + swR);
                        r.drawCircle({knobCx, swY + swR}, 8.5f, nxui::Color(1.f, 1.f, 1.f, ease), 18);
                    } else if (row.type == RowType::Selector && subFont && !row.options.empty()) {
                        const int idx = std::clamp(row.intVal, 0, static_cast<int>(row.options.size()) - 1);
                        const std::string val = isFocused
                            ? ("<  " + row.options[static_cast<std::size_t>(idx)] + "  >")
                            : row.options[static_cast<std::size_t>(idx)];
                        constexpr float sc = 0.92f;
                        const nxui::Vec2 sz = subFont->measure(val);
                        r.drawText(val, {rc.right() - 22.f - sz.x * sc, midY - sz.y * sc * 0.5f},
                                   subFont, accentText, sc);
                    } else if (row.type == RowType::Slider && subFont) {
                        const float barW = 190.f;
                        const float barH = 6.f;
                        char pctBuf[16]{};
                        std::snprintf(pctBuf, sizeof(pctBuf), "%d%%",
                                      static_cast<int>(std::lround(std::clamp(row.floatVal, 0.f, 1.f) * 100.f)));
                        constexpr float sc = 0.88f;
                        const nxui::Vec2 psz = subFont->measure(pctBuf);
                        const float pctX = rc.right() - 22.f - psz.x * sc;
                        const float barX = pctX - 18.f - barW;
                        const float barY = midY - barH * 0.5f;
                        r.drawText(pctBuf, {pctX, midY - psz.y * sc * 0.5f}, subFont, accentText, sc);
                        r.drawRoundedRect({barX, barY, barW, barH},
                                          dark ? nxui::Color(0.32f, 0.34f, 0.38f, ease)
                                               : nxui::Color(0.76f, 0.78f, 0.80f, ease), 3.f);
                        const float fillW = std::max(6.f, barW * std::clamp(row.floatVal, 0.f, 1.f));
                        r.drawRoundedRect({barX, barY, fillW, barH}, barAccent, 3.f);
                        r.drawCircle({barX + fillW, midY}, 11.0f, barAccent, 22);
                        r.drawCircle({barX + fillW, midY}, 8.4f, nxui::Color(1.f, 1.f, 1.f, ease), 20);
                    } else if (row.type == RowType::Action && subFont) {
                        const std::string val = row.valueText.empty() ? ">" : (row.valueText + "  >");
                        constexpr float sc = 0.90f;
                        const nxui::Vec2 sz = subFont->measure(val);
                        const nxui::Color actCol = row.danger ? nxui::Color(0.88f, 0.22f, 0.24f, ease) : accentText;
                        r.drawText(val, {rc.right() - 22.f - sz.x * sc, midY - sz.y * sc * 0.5f},
                                   subFont, actCol, sc);
                    } else if (row.type == RowType::Info && subFont) {
                        std::string val = row.valueText;
                        if (val.size() > 30) val = val.substr(0, 28) + "..";
                        constexpr float sc = 0.90f;
                        const nxui::Vec2 sz = subFont->measure(val);
                        r.drawText(val, {rc.right() - 22.f - sz.x * sc, midY - sz.y * sc * 0.5f},
                                   subFont, mutedInk, sc);
                    }
                }
            }
            curY += h;
        }
        r.popClipRect();
    }

    // 5. Bottom Control Bar: Horizontal hairline + Switch handheld icon + (B) Volver / (A) Seleccionar
    r.drawRect({slideX + 32.f, kFooterY, 1216.f, 1.5f}, headerLine);
    drawHandheldGlyph(r, slideX + 56.f, 670.f, ink, bgMain);

    if (subFont && badgeFont) {
        const float cy = 684.f;
        const float txtY = 674.f;
        float rx = slideX + 1222.f;

        const char* aLbl = "Seleccionar";
        if (m_pane == Pane::Detail && !m_cats.empty() &&
            m_rowSel >= 0 && m_rowSel < static_cast<int>(m_cats[static_cast<std::size_t>(m_catSel)].rows.size())) {
            const auto rt = m_cats[static_cast<std::size_t>(m_catSel)].rows[static_cast<std::size_t>(m_rowSel)].type;
            if (rt == RowType::Slider || rt == RowType::Selector) aLbl = "Ajustar";
            else if (rt == RowType::Toggle) aLbl = "Cambiar";
        }
        const nxui::Vec2 aSz = subFont->measure(aLbl);
        rx -= aSz.x * 0.92f;
        r.drawText(aLbl, {rx, txtY}, subFont, ink, 0.92f);
        rx -= 20.f;
        drawPromptCircle(r, rx, cy, 11.5f, "A", badgeFont, ink, bgMain);
        rx -= 36.f;

        const char* bLbl = (m_pane == Pane::Detail) ? "Atras" : "Volver";
        const nxui::Vec2 bSz = subFont->measure(bLbl);
        rx -= bSz.x * 0.92f;
        r.drawText(bLbl, {rx, txtY}, subFont, ink, 0.92f);
        rx -= 20.f;
        drawPromptCircle(r, rx, cy, 11.5f, "B", badgeFont, ink, bgMain);
    }
}

} // namespace qlaunchmod
