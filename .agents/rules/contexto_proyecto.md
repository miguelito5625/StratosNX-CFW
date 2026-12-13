---
trigger: always_on
description: Contexto oficial del proyecto StratosNX CFW — XCI Loader (VGC) y reglas técnicas críticas.
---

# Contexto del Proyecto: StratosNX CFW — XCI Loader (Virtual GameCard)

## 1. Objetivo y Plataforma
- **Meta:** Cargar y montar archivos `.xci` (y splits `.xc0`/`.xc1` FAT32) desde la microSD en **StratosNX CFW** sin instalar los gigabytes del juego, con confirmación visual al arranque (`SYSMODULO XCI LOADER OK`) y un único log unificado (`sdmc:/atmosphere/logs/vgc_debug.log`).
- **Consola de pruebas:** Nintendo Switch Mariko V2 (`XKW40005748132`), **Horizon OS `23.0.1`** (soporte básico hasta `23.6.0`), **Atmosphère `1.12.3-master-48d32d177`**, `EmuMMC RAW`.
- **MicroSD montada habitualmente en:** `D:\` (anteriormente `F:\`; verificar siempre que `D:\atmosphere\package3` exista antes de sincronizar y seguir la regla obligatoria `despliegue_microsd_y_limpieza_logs.md`).
- **Documentación maestra:**
  - Plan técnico unificado: `PLAN_IMPLEMENTACION_XCI_LOADER.md`

## 2. Mapa de Componentes y Rutas Clave
- **Código del sysmódulo y app Homebrew:** `src_xci_loader/`
  - `src_xci_loader/common/vgc_core.h/.c` — Analizador XCI/HFS0 y lector lógico FAT32.
  - `src_xci_loader/common/vgc_debug.h/.c` — Logger unificado (`sdmc:/atmosphere/logs/vgc_debug.log`, rotación 2 MB).
  - `src_xci_loader/sysmodule/main.c` y `osd_banner.h` — Sysmódulo `4200000000000562` (heap `896 KB`, `hosversionSet()`, OSD `480x64`, `GPIO 15`).
  - `src_xci_loader/app/main.c` — Aplicación `xci_loader.nro` / `vgc_menu.nro`.
- **Código de Atmosphère `fs.mitm` y `libstratosphere` (integrado en este repositorio):** `repoatmosphere/` (`repoatmosphere/stratosphere/ams_mitm/source/fs_mitm/`, `repoatmosphere/libraries/libstratosphere/source/`). **NO** editar ni usar la copia externa antigua `atmosfork/`; todo el desarrollo y control de versiones de Atmosphère se hace dentro de `repoatmosphere/` en `StratosNX-CFW`.
- **Base oficial de Atmosphère 1.12.3:** `tools/official_base/atmosphere-1.12.3-master-48d32d177/package3` (respaldo oficial `atmosphere-1.12.3-master-48d32d177+hbl-2.4.5+hbmenu-3.6.1`).
- **Directorio de despliegue local:** `SD_card_root/` (sincronizar siempre con `D:\` limpiando previamente logs anteriores según `despliegue_microsd_y_limpieza_logs.md`).

## 3. Reglas Técnicas Críticas (No Romper)
1. **Siempre inicializar `hosversionSet()` en el sysmódulo (`__appInit()`):** Llamar a `setsysInitialize()` → `setsysGetFirmwareVersion(&fw)` → `hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro))` → `setsysExit()`. Sin esto, `hosversionGet() == 0` hace que `pmdmntGetProcessId()` envíe `cmd 3` (`HookToCreateProcess`) y suspenda `qlaunch` en pantalla negra.
2. **Memoria acotada en FW 23.0.1 (`pool_partition = 2`):** Mantener `INNER_HEAP_SIZE <= 0xE0000` (`896 KB`) en el sysmódulo y no forzar `custom_overlay_memory_MB=10` en Ultrahand.
3. **Empaquetado limpio de `package3`:** Partir siempre del `package3` oficial de Atmosphère `1.12.3-master-48d32d177`, actualizar los encabezados `FSS0` (`0x40..`) y `kip_meta` (`0x400..`: Program ID, offset, tamaño y SHA-256) y verificar los 8 hashes SHA-256 incrustados mediante `tools/repack_package3_vgc.py`. Mantener `fusee.bin` oficial `1.12.3` (`112,288 B`).
4. **Configuración INI limpia:** En `atmosphere/config/system_settings.ini`, mantener todas las claves de `[atmosphere]` juntas (`enable_am_debug_mode = u8!0x0`, `enable_log_manager = u8!0x0`) y `[lm]` al final (`enable_sd_card_logging = u8!0x0`) sin partir secciones.
5. **Reenvío seguro en `fs.mitm`:** Todo comando o ruta no-VGC debe devolver `sm::mitm::ResultShouldForwardToSession()`. Nunca devolver `R_SUCCEED()` con objetos `sf::Out` nulos.
6. **Formato XCI estricto:** `PackageId` (`0x110`) son **8 bytes**; `ValidDataEndAddress` (`0x118`) son **4 bytes**; `RomSize` (`0x10D`): `0xFA=1GB, 0xF8=2GB, 0xF0=4GB, 0xE0=8GB, 0xE1=16GB, 0xE2=32GB`. Validar siempre límites HFS0 y usar `fseeko`/`ftello`.
7. **Compilación en Windows:** Añadir `C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Program Files\Git\usr\bin` a `$env:PATH` al compilar `ams_mitm` o `src_xci_loader`.
