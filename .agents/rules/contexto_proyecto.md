---
trigger: always_on
description: Contexto oficial del proyecto StarDust XCI Loader (VGC) y regla obligatoria de registro de cambios, errores y soluciones en HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md.
---

# Contexto del Proyecto: StarDust CFW Pack — XCI Loader (Virtual GameCard)

## 1. Objetivo y Plataforma
- **Meta:** Cargar y montar archivos `.xci` (y splits `.xc0`/`.xc1` FAT32) desde la microSD en **StarDust CFW Pack** sin instalar los gigabytes del juego, con confirmación visual al arranque (`SYSMODULO XCI LOADER OK`) y un único log unificado (`sdmc:/atmosphere/logs/vgc_debug.log`).
- **Consola de pruebas:** Nintendo Switch Mariko V2 (`XKW40005748132`), **Horizon OS `23.0.1`**, **Atmosphère `1.12.2-master-4e3f37038`**, `EmuMMC RAW`.
- **MicroSD montada habitualmente en:** `D:\` (anteriormente `F:\`; verificar siempre que `D:\atmosphere\package3` exista antes de sincronizar y seguir la regla obligatoria `despliegue_microsd_y_limpieza_logs.md`).
- **Documentación maestra:**
  - Plan técnico unificado: `PLAN_IMPLEMENTACION_XCI_LOADER.md`
  - Historial vivo de cambios, errores y soluciones: `HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md`

## 2. Mapa de Componentes y Rutas Clave
- **Código del sysmódulo y app Homebrew:** `src_xci_loader/`
  - `src_xci_loader/common/vgc_core.h/.c` — Analizador XCI/HFS0 y lector lógico FAT32.
  - `src_xci_loader/common/vgc_debug.h/.c` — Logger unificado (`sdmc:/atmosphere/logs/vgc_debug.log`, rotación 2 MB).
  - `src_xci_loader/sysmodule/main.c` y `osd_banner.h` — Sysmódulo `4200000000000562` (heap `896 KB`, `hosversionSet()`, OSD `480x64`, `GPIO 15`).
  - `src_xci_loader/app/main.c` — Aplicación `xci_loader.nro` / `vgc_menu.nro`.
- **Código de Atmosphère `fs.mitm`:** `C:\Users\exbinario\Documents\desarrollo\antigravity\nintSwitch\atmosfork\atmosphere\stratosphere\ams_mitm\source\fs_mitm\` (`fs_mitm_service.hpp/.cpp`, `fsmitm_vgc.hpp/.cpp`, `fs_shim.h/.c`).
- **Base oficial de Atmosphère 1.12.2:** `C:\Users\exbinario\Downloads\atmosphere-1.12.2-master-4e3f37038+hbl-2.4.5+hbmenu-3.6.1\atmosphere\` (`package3`, `reboot_payload.bin`).
- **Directorio de despliegue local:** `SD_card_root/` (sincronizar siempre con `D:\` limpiando previamente logs anteriores según `despliegue_microsd_y_limpieza_logs.md`).

## 3. Reglas Técnicas Críticas (No Romper)
1. **Siempre inicializar `hosversionSet()` en el sysmódulo (`__appInit()`):** Llamar a `setsysInitialize()` → `setsysGetFirmwareVersion(&fw)` → `hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro))` → `setsysExit()`. Sin esto, `hosversionGet() == 0` hace que `pmdmntGetProcessId()` envíe `cmd 3` (`HookToCreateProcess`) y suspenda `qlaunch` en pantalla negra.
2. **Memoria acotada en FW 23.0.1 (`pool_partition = 2`):** Mantener `INNER_HEAP_SIZE <= 0xE0000` (`896 KB`) en el sysmódulo y no forzar `custom_overlay_memory_MB=10` en Ultrahand.
3. **Empaquetado limpio de `package3`:** Partir siempre del `package3` oficial de Atmosphère `1.12.2-master-4e3f37038`, actualizar tamaño en `0x204`, `kip_meta` (Program ID, offset, tamaño y SHA-256) en `0x550` y verificar el SHA-256 del KIP incrustado. Mantener `fusee.bin` oficial `1.12.2` (`112,160 B`).
4. **Configuración INI limpia:** En `atmosphere/config/system_settings.ini`, mantener todas las claves de `[atmosphere]` juntas (`enable_am_debug_mode = u8!0x0`, `enable_log_manager = u8!0x0`) y `[lm]` al final (`enable_sd_card_logging = u8!0x0`) sin partir secciones.
5. **Reenvío seguro en `fs.mitm`:** Todo comando o ruta no-VGC debe devolver `sm::mitm::ResultShouldForwardToSession()`. Nunca devolver `R_SUCCEED()` con objetos `sf::Out` nulos.
6. **Formato XCI estricto:** `PackageId` (`0x110`) son **8 bytes**; `ValidDataEndAddress` (`0x118`) son **4 bytes**; `RomSize` (`0x10D`): `0xFA=1GB, 0xF8=2GB, 0xF0=4GB, 0xE0=8GB, 0xE1=16GB, 0xE2=32GB`. Validar siempre límites HFS0 y usar `fseeko`/`ftello`.
7. **Compilación en Windows:** Añadir `C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Program Files\Git\usr\bin` a `$env:PATH` al compilar `ams_mitm` o `src_xci_loader`.

## 4. REGLA OBLIGATORIA: Registro Continuo en `HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md`
**Alcance estricto del historial:** En `HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md` **SOLO** debes guardar cambios, errores y soluciones relacionados con **Atmosphère** (`package3`, `ams_mitm.kip`, `sm.kip`, `ncm.kip`, `loader.kip`, `libstratosphere`, archivos `.ini` del CFW) y **todo lo necesario para lograr cargar y ejecutar archivos `.xci` sin instalarlos** (sysmódulo `4200000000000562`, `vgc_core`/`vgc_debug`, `xci_loader.nro` / `xci_loader_v2.nro` y scripts de empaquetado/despliegue del CFW).
- **NO registrar** en `HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md`:
  - Herramientas externas de PC ni temas ajenos al CFW/cargador (por ejemplo, `NSCB_XCI_Merger`, descarga/configuración de utilidades de fusión de XCI/NSP en PC, gestión de claves externas u otros temas no relacionados).
  - **Cambios visuales o estéticos de las apps Homebrew v1 y v2 (`xci_loader.nro` / `xci_loader_v2.nro`)**, tales como nombres mostrados en `hbmenu` (NACP), carátulas/iconos, estilos gráficos, colores, tipografías, etiquetas/píldoras, animaciones o ajustes de interfaz (UI) que no alteren la lógica de carga/montaje de `.xci`.

Cada vez que realices cualquiera de las siguientes acciones dentro de ese alcance:
- Aplicar un cambio de código, configuración o empaquetado en Atmosphère o en el cargador XCI (`package3`, `ams_mitm.kip`, `sm.kip`, `ncm.kip`, `loader.kip`, `exefs.nsp`, `xci_loader.nro`, `xci_loader_v2.nro`, archivos `.ini` del CFW).
- Analizar un error de compilación o un fallo en consola (logs `vgc_debug.log`, `fatal_reports`, `crash_reports`, `erpt_reports`, pantalla negra).
- Implementar o validar una solución o prueba en hardware para cargar/ejecutar `.xci` sin instalación.

**DEBES actualizar `HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md` antes de finalizar tu respuesta**, agregando:
1. Una nueva fila en la tabla **Resumen Rápido de Incidentes** (si hubo error/solución).
2. Una nueva sección cronológica numerada (`C-XX` o `E-XX`) al final del archivo con: **Fecha**, **Componente**, **Síntoma / Evidencia de logs**, **Causa raíz**, **Solución aplicada** (con rutas y hashes SHA-256 si se recompilaron binarios) y **Estado**.
3. Si el usuario pide explícitamente diagnosticar *"antes de modificar algo"*, primero reporta el diagnóstico sin editar archivos y agrega la entrada al historial en cuanto el usuario autorice aplicar los cambios.
