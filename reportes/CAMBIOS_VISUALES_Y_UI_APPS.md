# Cambios Visuales y de Interfaz de Usuario — Apps Homebrew XCI Loader

Este archivo agrupa los cambios de interfaz gráfica, iconos, diseño visual y flujo de experiencia de usuario en `xci_loader.nro` y `xci_loader_v2.nro` / `XCI Loader NX.nro`.

---

## Resumen Rápido de Incidentes

| # | Fecha | Componente | Error / Síntoma | Causa Raíz | Estado |
| :-: | :--- | :--- | :--- | :--- | :--- |
| **E-25** | 2026-11-26 | `XCI Loader NX.nro` (`src_xci_loader/app_v2/main.c`, `vgc_v2_data.c`, `vgc_v2_data.h`) | 1) Al terminar de montar un `.xci`, la app intentaba cerrarse y regresar al Menú Home simultáneamente, quedando en ocasiones sin terminar de cerrarse; 2) En archivos `.xci` / Super-XCI grandes, la app regresaba al Home antes de que Horizon OS terminara de montar el cartucho virtual | 1) `SLOT_ANIM_INSERT_HOLD` salía de `while (appletMainLoop())` e invocaba `appletRequestExitToSelf()` + `envSetNextLoad("", "")` junto con `HomeButtonShortPressing`, compitiendo entre suspensión al Home y cierre de proceso; 2) `vgcV2MountGame()` daba el montaje por completado apenas el sysmódulo escribía `vgc_status.bin` (`150 ms` tras `vgc_mounted.bin`), sin esperar a que `fs.mitm`, `ncm` (`NcmStorageId_GameCard`) y `ns` terminaran de indexar y montar el GameCard | **Corregido en `C-26`, compilado y sincronizado en `SD_card_root\` y `D:\` (pendiente de prueba en consola)** |

---

## Registro Cronológico Detallado

### C-15 — Icono Personalizado `256×256` para `hbmenu` Incrustado en `xci_loader.nro` (2026-11-24 11:24)
- **Cambios aplicados:**
  - Diseñado icono temático **StarDust XCI Loader** (cartucho Nintendo Switch 3D en obsidiana con franja carmesí, estrella StarDust + emblema `XCI` en cian brillante y anillos orbitales cian/naranja sobre fondo espacial) y convertido con `Pillow` (`LANCZOS`) a JPEG baseline RGB JFIF `256×256` (`19,157 B`, `progressive=False`, `4:2:0`) en `src_xci_loader/app/icon.jpg`.
  - Re-empaquetado `xci_loader.nro` (`v3.1.0`) con `elf2nro --icon=src_xci_loader/app/icon.jpg --nacp=src_xci_loader/build/xci_loader.nacp` y verificada la integridad del bloque `ASET` embebido (`256×256` RGB JPEG, `19,157 B`).
- **Binario actualizado y sincronizado (`SD_card_root\` y `F:\` con SHA-256 idéntico):**
  - `switch\xci_loader\xci_loader.nro` (`310,029 B`, NACP `v3.1.0` + icono `ASET`): `SHA256 d7f9e8ba19f527bc4be93f41519d5994c7c2e010aea0c406b3bf5f8cf9cc5504`
- **Estado:** Verificado y desplegado en `F:\switch\xci_loader\xci_loader.nro`, listo para verse en `hbmenu` en la Prueba 15.

---

### C-16 — Creación de `StarDust XCI Loader v2` con Nueva UI Minimalista Estilo Wii / Carrusel Curvo de Cartuchos Switch (2026-11-24 12:50)
- **Componente:** `src_xci_loader/app_v2/` (`main.c`, `vgc_v2_data.h/.c`, `vgc_v2_render.h/.c`, `vgc_v2_font.h`, `gen_assets.py`, `icon_v2.jpg`, `build_v2.ps1`) y `switch/xci_loader_v2/xci_loader_v2.nro`.
- **Cambios aplicados (preservando intacta la versión 1 en `src_xci_loader/app/` y `switch/xci_loader/xci_loader.nro`):**
  1. **Reutilización completa de capa de datos y ejecución (`vgc_v2_data.h/.c`):**
     - Enlaza directamente contra `src_xci_loader/common/vgc_core.c`, `vgc_debug.c`, `vgc_usb_state.h` e incluye `../app/nanojpeg.h` sin modificar ningún archivo de v1.
     - Comparte el mismo escaneo de `sdmc:/games`, `sdmc:/xci`, `sdmc:/` y `sdmc:/atmosphere/vgc_usb_state.bin` (NTFS/exFAT con hot-plug automático y rechazo de FAT32), la caché binaria `VGCB` (`sdmc:/atmosphere/vgc_cache/covers/*.vgcc`) para carga instantánea de `control.nacp` e `icon_*.dat`, el protocolo de montaje `vgc_mounted.bin`/`vgc_cmd.bin`/`vgc_status.bin` y el regreso limpio al Menú Home (`vgcV2ReturnToHomeClean`).
  2. **Motor gráfico 60 FPS estilo Wii / Switch GameCards (`vgc_v2_render.h/.c` y `vgc_v2_font.h`):**
     - Escalable en 16:9 (`1280×720` nativo hardware-escalado por `vi` a `1920×1080`, con métricas proporcionales `scale = fb_h / 720.0f`).
     - Fondo claro minimalista (`#F2F4F7`→`#E8ECF2`) pre-renderizado en caché estática con separador curvo Wii en azul celeste (`#4FC3F7`), sombra suave y franja inferior gris claro (`#DFE4EA`), más flechas laterales minimalistas azul claro con respuesta visual.
     - Sprites pre-renderizados (`196×292` RGBA8888) de cartuchos físicos Nintendo Switch (carcasa gris oscuro/negro mate, encabezado rojo Nintendo Switch con logo Joy-Con, portada oficial `icon_*.dat` o arte fallback, código inferior y muesca triangular) dispuestos en arco curvo horizontal con amplia separación (`pitch ~203 px`), inclinación progresiva con interpolación bilineal 16.16 y cartucho central recto (`0°`) resaltado únicamente por un marco rectangular redondeado con brillo azul cian/neón (`#00E5FF`/`#38BDF8`), sin puntero ni cursor.
     - Badge azul neón luminoso en la esquina inferior derecha de cada cartucho con ícono blanco de alto contraste (`microSD` o `USB`), rotando solidariamente con cada cartucho.
     - Tipografía sans-serif proporcional anti-aliased (`Segoe UI`, soporte UTF-8 español) para el título del juego centrado en azul grisáceo oscuro, reloj digital de 7 segmentos (`HH:MM`) sincronizado al reloj local de Horizon OS (`TimeType_LocalSystemClock`) y píldora blanca flotante en el footer con únicamente `(A) Lanzar`, `(B) Atrás` y `(+) Salir`.
     - Controles fluidos a 60 FPS con animación exponencial en el arco (D-Pad / stick izquierdo / L-R / táctil), `A` para lanzar, `B` para volver atrás, `+` para salir (y atajos silenciosos `X`/`ZL+X` re-escanear y `Y` expulsar).
  3. **Empaquetado independiente (`build_v2.ps1` + `icon_v2.jpg`):**
     - Generado icono `256×256` baseline JPEG (`12,162 B`) y NACP `StarDust XCI Loader v2` (`v2.0.0`).
     - Compilado con `-Wall -Wextra -O3` (0 advertencias, 0 errores) y desplegado en `SD_card_root\switch\xci_loader_v2\xci_loader_v2.nro` y `F:\switch\xci_loader_v2\xci_loader_v2.nro`.
- **Binarios verificados (`SD_card_root\` y `F:\` con SHA-256 idéntico):**
  - `switch\xci_loader_v2\xci_loader_v2.nro` (`442,298 B`, NACP `v2.0.0` + icono `ASET`): `SHA256 7e8d6a25d3e3b8f3274cc69563f1a94056e1ce51ff7ec23e5d0bca6f628d45b4`
  - `switch\xci_loader\xci_loader.nro` (v1 intacta, sin modificaciones): `SHA256 d7f9e8ba19f527bc4be93f41519d5994c7c2e010aea0c406b3bf5f8cf9cc5504`
- **Estado:** Compilado sin advertencias ni errores, verificado y sincronizado en `SD_card_root\` y `F:\`; listo para probarse en consola real junto a v1 en `hbmenu`.

---

### C-18 — Etiquetas Minimalistas en Píldora (`Update vX.Y.Z` y `DLC ✓`) en `xci_loader_v2.nro` (`v2.1.0`) (2026-11-24 17:17)
- **Componentes:**
  - `src_xci_loader/app_v2/vgc_v2_data.h` y `src_xci_loader/app_v2/vgc_v2_data.c`
  - `src_xci_loader/app_v2/vgc_v2_render.c`
  - `src_xci_loader/app_v2/gen_assets.py` y `src_xci_loader/app_v2/vgc_v2_font.h`
  - `src_xci_loader/app_v2/build_v2.ps1`
- **Objetivo:** Agregar exclusivamente para el juego seleccionado en el carrusel v2 dos etiquetas minimalistas en forma de píldora centradas una junto a la otra entre el título del juego y el reloj digital (izquierda: píldora blanca translúcida con borde sutil azul neón mostrando la versión de actualización, ej. `Update v2.2.0`; derecha: píldora azul neón brillante con texto blanco y check vectorial `DLC ✓` visible únicamente cuando el juego cuenta con DLC), reutilizando los metadatos existentes del proyecto y manteniendo intactos el carrusel, los cartuchos, los indicadores microSD/USB y la barra inferior.
- **Cambios aplicados:**
  1. **Detección de versión de actualización y DLC (`vgc_v2_data.h`, `vgc_v2_data.c`):**
     - Añadidos a `VgcV2GameEntry`: `update_version[32]`, `has_installed_update`, `has_dlc` y `dlc_count`.
     - Implementada `enrichCatalogWithInstalledUpdatesAndDlc()` al final de `vgcV2CatalogRescan()`: consulta en `ncm` (`NcmStorageId_SdCard` y `NcmStorageId_BuiltInUser`) los `NcmContentMetaType_Patch (0x81)` —leyendo el `display_version` real desde el Control NCA del parche instalado— y `NcmContentMetaType_AddOnContent (0x82)` deduplicados por ID, con verificación cruzada/respaldo en `ns` (`nsListApplicationContentMetaStatus` + `nsGetApplicationControlData2`/`nsGetApplicationControlData` compatible con FW 19.0.0–23.0.1) y normalización limpia `vX.Y.Z` (`formatCleanVersionTag`).
     - Añadido soporte automático para **Super-XCIs** multi-contenido (Base + Update + DLC empaquetados en un solo `.xci`): cuando la partición `secure` contiene `>= 2` `.cnmt.nca`, `extractControlNcaMetadataAndCover()` detecta Patch (`0x800`) y DLC embebidos, prioriza el `display_version` del Patch Control NCA y guarda los flags en `VgcCoverCacheFile::reserved` manteniendo 100 % compatibilidad binaria con la caché `VGCB` de v1.
     - Reutilización de `g->version` / `control.nacp` y caché `VGCB` existentes como base cuando no hay actualización externa instalada, más traza diagnóstica `[XCI-APP-V2][META]` en `vgc_debug.log`.
  2. **Renderizado minimalista de píldoras y ajuste vertical fino (`vgc_v2_render.c`, `gen_assets.py`, `vgc_v2_font.h`):**
     - Regenerado `vgc_v2_font.h` (`439,349 B`) añadiendo las fuentes anti-aliased `g_font_badge` (`Segoe UI 18px`) y `g_font_badge_b` (`Segoe UI Semibold 18px`).
     - Implementadas `drawPillOuterGlow()` y `drawSelectedGameMetaPills()`:
       - Píldora izquierda (`Update vX.Y.Z`): fondo blanco translúcido degradado (`RGBA 255,255,255,224 -> 242,248,254,212`), sombra/halo sutil celeste, borde fino azul neón (`1.45 px`) y texto azul grisáceo oscuro (`#405062`).
       - Píldora derecha (`DLC ✓`, solo si `g->has_dlc`): resplandor exterior azul neón con pulso sutil, relleno degradado azul neón vibrante (`#24CCFF -> #0894F6`), borde luminoso cian-blanco, texto blanco `"DLC"` y marca de verificación `✓` dibujada vectorialmente con `drawLineCapsuleAA`.
       - Centrado dinámico horizontal del conjunto (ambas píldoras con separación `12 px` cuando hay DLC, o solo la píldora `Update` centrada cuando no hay DLC).
     - Reajuste vertical limpio entre el cartucho central y la curva Wii (`y=576`): título en `y=464`, píldoras en `y=479..511` (`h=32`), reloj de 7 segmentos en `y=524..558` (`h=34`). Sin tocar carrusel, cartuchos, badges microSD/USB, curva Wii ni barra inferior.
  3. **Compilación (`build_v2.ps1`):** NACP actualizado a `v2.1.0`; compilación limpia con `-O3 -Wall -Wextra` (`0` errores, `0` advertencias).
- **Binario compilado, sincronizado y verificado (`SD_card_root\` y `F:\` con SHA-256 idéntico):**
  - `switch\xci_loader_v2\xci_loader_v2.nro` (`487,354 B`, NACP `v2.1.0`): `SHA256 c2d66c9963365c1f4a35debe7b9cd346ff433b4c3486b6ad2bf360fd7265c8a7`
- **Estado:** Compilado sin errores ni advertencias, copiado y verificado en `F:\switch\xci_loader_v2\xci_loader_v2.nro` (junto con verificación SHA-256 de `package3`, `exefs.nsp`, `xci_loader.nro`, `kips=0`, `boot2.flag=True`, `fusee.bin=112,160 B`); listo para probar en consola real.

---

### C-26 / E-25 — `XCI Loader NX` v2: Regreso al Menú Home Sin Cerrar la App y Verificación Real de Fin de Montaje en Horizon OS para Archivos Grandes (2026-11-26 05:02)
- **Componentes:**
  - `src_xci_loader/app_v2/vgc_v2_data.h`, `src_xci_loader/app_v2/vgc_v2_data.c`, `src_xci_loader/app_v2/main.c` → `SD_card_root/switch/XCI Loader NX/XCI Loader NX.nro` y `D:\switch\XCI Loader NX\XCI Loader NX.nro`
- **Síntoma reportado en consola:**
  1. Al finalizar el montaje de un `.xci`, `XCI Loader NX` intentaba regresar al Home y cerrarse al mismo tiempo, provocando que en ocasiones la app no terminara de cerrarse limpiamente.
  2. Con archivos `.xci` / Super-XCI grandes, la app regresaba al Menú Home antes de que el cartucho virtual terminara de montarse en Horizon OS.
- **Causa raíz:**
  1. Tras `SLOT_ANIM_INSERT_HOLD`, `main.c` rompía `while (appletMainLoop())` (`return_to_home = true; break;`) y `vgcV2ReturnToHomeClean()` combinaba `appletPerformSystemButtonPressingIfInFocus(AppletSystemButtonType_HomeButtonShortPressing)` con `appletRequestExitToSelf()` y `envSetNextLoad("", "")`, generando una condición de carrera entre la transición al Menú Home y el cierre del proceso.
  2. `vgcV2MountGame()` retornaba éxito en cuanto el sysmódulo escribía `vgc_status.bin` (`150 ms` después de publicar `vgc_mounted.bin`), cuando `fs.mitm`, `ncm` (`NcmStorageId_GameCard`) y `ns` aún seguían indexando NCAs y registrando el GameCard de archivos grandes.
- **Solución aplicada:**
  1. **Regreso al Home sin cerrar la app (`vgcV2ReturnToHomeOnly()` en `vgc_v2_data.c` y `main.c`):**
     - Eliminado el cierre/salida tras montar: `SLOT_ANIM_INSERT_HOLD` vuelve a `SLOT_ANIM_IDLE` y llama únicamente a `appletPerformSystemButtonPressingIfInFocus(AppletSystemButtonType_HomeButtonShortPressing)` sin `break`, sin `appletRequestExitToSelf()` y sin `envSetNextLoad("", "")`.
     - Al reanudar la app desde el Menú Home (`raw_dt > 0.5f`), resincroniza `vgc_mounted.bin` para mantener coherente el estado visual del cartucho montado.
  2. **Verificación activa de montaje completo en Horizon OS (`waitForHorizonMountComplete()` en `vgc_v2_data.c`):**
     - Ampliado el tiempo de espera de `vgc_status.bin` de `8 s` a `15 s` (`300 × 50 ms`).
     - Antes de confirmar el montaje y regresar al Home, verifica hasta `25 s` (`250 × 100 ms`) en 3 etapas: (a) `FsDeviceOperator` (`fsDeviceOperatorIsGameCardInserted` + `fsDeviceOperatorGetGameCardHandle` == `expected_handle`), (b) `ncmOpenContentMetaDatabase(NcmStorageId_GameCard)` + `ncmContentMetaDatabaseListApplication` confirmando la aplicación montada, y (c) `nsListApplicationContentMetaStatus` confirmando entrada en `NcmStorageId_GameCard` (con respaldo tras `2.5 s` si `ncm` ya está listo), más `250 ms` de estabilización para `qlaunch`, con traza `[XCI-APP-V2][MOUNT-VERIFY]` en `vgc_debug.log`.
     - Mientras el hilo asíncrono de montaje sigue trabajando tras la animación de inserción, se mantiene el indicador `"Montando cartucho virtual..."` en pantalla.
- **Binario recompilado (0 errores, 0 advertencias) y sincronizado en `SD_card_root\` y `D:\`:**
  - `switch\XCI Loader NX\XCI Loader NX.nro` (`571,771 B`): `SHA256 A5CC870C82D73FC62BC7101A0744E15EC6D0D5BE62F477E84B05627EE63A506B`
- **Estado:** Compilado y desplegado en `SD_card_root\` y `D:\`; pendiente de validación en consola real con archivos `.xci` grandes.
