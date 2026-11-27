# Integración de XCI Loader en CardsNX / HomeNX (Reemplazo de Menú HOME)

Este archivo documenta la integración del motor VGC y la página `XCI` dentro de **CardsNX / HomeNX / SwitchU**, incluyendo las tarjetas con forma de cartucho Switch, montaje inline y corrección de concurrencia.

---

## Resumen Rápido de Incidentes

| # | Fecha | Componente | Error / Síntoma | Causa Raíz | Estado |
| :-: | :--- | :--- | :--- | :--- | :--- |
| **E-27** | 2026-11-26 | `CardsNX` (`XciManager.cpp`, `CardsActivity.cpp`) | Al pulsar `A` para montar un XCI en la página `XCI` de CardsNX, no aparecía el estado visual de carga sobre la carátula | `XciManager::mount()` retenía `m_mutex` durante todo `vgcV2MountGame()`, bloqueando al hilo principal de renderizado en `drawCardExtras()` → `m_xci.isMounted(g)` hasta terminar el montaje | **Resuelto en `C-30` (`m_mountedMutex` dedicado + `mount`/`unmount` fuera de `m_mutex`, recompilado y sincronizado en `SD_card_root\` y `D:\`)** |

---

## Registro Cronológico Detallado

### C-28 — Integración Completa de XCI Loader NX en CardsNX (HomeNX / Reemplazo de Menú HOME) y Despliegue en `SD_card_root` (2026-11-26 20:52)
- **Componentes:**
  - `repohomenx/projects/cards/src/vgc/` (`vgc_core.h/.c`, `vgc_debug.h/.c`, `vgc_usb_state.h`, `nanojpeg.h`, `vgc_v2_data.h/.c`)
  - `repohomenx/projects/cards/src/XciManager.hpp/.cpp` (puente thread-safe con el motor VGC)
  - `repohomenx/projects/cards/src/Library.hpp`, `Settings.hpp`, `CardsActivity.hpp/.cpp`, `main.cpp`, `romfs/lang.tsv`
  - `repohomenx/projects/menu/src/main.cpp` (`__nx_fs_num_sessions = 2`, soporte de `frontend.txt = cards` también en `HomeNX.nro`)
  - `repohomenx/projects/manager/src/ReleaseUpdater.cpp` (protección contra sobrescritura por actualizaciones upstream de HomeNX)
  - `repohomenx/xmake.lua` y `repohomenx/packages/l/libcurl/xmake.lua`
- **Cambios aplicados:**
  1. **Página dedicada `XCI` (`kXci`) dentro de CardsNX (tanto como reemplazo de HOME en `switchu-menu` como en `CardsNX.nro` y `HomeNX.nro`):**
     - Escaneo asíncrono de microSD (`/games`, `/xci`, `/`, `.xci` y splits `.xc0`/`.xc1`) + USB NTFS/exFAT (`sdmc:/atmosphere/vgc_usb_state.bin`), con lista rápida persistente (`sdmc:/config/CardsNX/xci_list.json`) para mantener arranque rápido del Menú HOME.
     - Detección automática de hot-plug USB (~1.2 s) y avisos ante USB en FAT32 no soportado.
     - Carátulas híbridas: soporte completo de box-art/fondos/logos de CardsNX (SteamGridDB/GameTDB/eShop vía `Title ID` real del XCI sin colisionar IDs gracias a `xciId()` `0xFE...`) con respaldo offline automático desde Control NCA / caché `VGCB`.
     - Montaje y lanzamiento directo desde la tarjeta (`A`: monta vía sysmódulo `4200000000000562` + verificación `waitForHorizonMountComplete` en `fs.mitm`/`ncm`/`ns` y lanza el título), además de **Montar cartucho**, **Expulsar cartucho**, **Mover microSD ↔ USB exFAT** (tecla `Y` o menú `+`, copia segura `.part` + validación espacio/FAT32/colisión/cabecera `HEAD` + cancelación `B` + bloqueo de suspensión/HOME), **Filtro Todos / microSD / USB** (botón de orden, toque en píldora o menú `+`), **Re-escanear**, **Actualizar portadas XCI** y **Detalles del XCI**.
     - Protección de integridad: nunca ofrece desinstalar títulos de consola (`nsDeleteApplicationCompletely`) en tarjetas XCI y bloquea cambio/expulsión si el juego montado está abierto.
  2. **Entorno de compilación local en Windows (sin modificar `C:\devkitPro\devkitA64` ni `libnx`):**
     - Inicializados los submódulos de `repohomenx` (`lib/Atmosphere-libs`, `lib/espeak-ng`, `lib/libnxtc`), instalados `xmake`, `cmake` y MSYS2 portátil con `uam`, `deko3d` y `portlibs` de Switch, y añadido override local `packages/l/libcurl/xmake.lua` para resolver `curlpp` contra `mbedtls`/`libnx`.
  3. **Despliegue completo en `SD_card_root/` con CardsNX preactivado como HOME (`SD_card_root/config/SwitchU/frontend.txt = cards`):**
     - `SD_card_root/atmosphere/contents/0100000000001000/exefs.nsp` (`690,323 B`): `SHA256 178CA3069E11A1ECEAE1569FFA2D9A8626EB31BFAEBF3D6AF15EFD689F4A9D6F`
     - `SD_card_root/switch/SwitchU/bin/menu/main` (`10,951,690 B`): `SHA256 7EDB3D980F37F76A4BACDE9338EC9C7EB6F9909E778399AEFABD835BDC53BBAB`
     - `SD_card_root/switch/SwitchU/bin/menu/main.npdm` (`964 B`): `SHA256 5D9EFE4E476B23F963F5CDE05DEE7FC591A216BDD8653FB50CAA2F17D42FB9CF`
     - `SD_card_root/switch/SwitchU/bin/homenx-loader.nro` (`164,693 B`): `SHA256 F4CFD3C1E06CA64797D69D4757604C45DB748FEA3752CAD2B3B844F6D0ED7591`
     - `SD_card_root/switch/HomeNX/HomeNX.nro` (`50,163,571 B`): `SHA256 32860AFB1BC654394027E3F4304BC49A45B5610D99D6986009CA28B0D6FEBB9D`
     - `SD_card_root/switch/NXToggle/NXToggle.nro` (`10,237,893 B`): `SHA256 6EB3D4AEA422F2AF3CE9133D3E754E2566024B89B5F18782C61B6CDC1C53B064`
     - `SD_card_root/switch/CardsNX/CardsNX.nro` (`13,440,974 B`): `SHA256 FCC315812B38E2030E6A7196E58F629929D9C7D478E6E8DCF8FE654D1BE98ED9`
     - `SD_card_root/switch/Homebrew-Manager/Homebrew Manager.nro` (`10,159,386 B`): `SHA256 B60D51F63363A4BE24BCBED5B07A13BBEF581E8E9D92F7800DC0A62EE0464018`
- **Estado:** Compilado sin errores, desplegado en `SD_card_root/` y sincronizado en la microSD (`D:\`) con verificación SHA-256 100% coincidente (incluyendo `package3`, sysmódulo `4200000000000562` con `boot2.flag` y `system_settings.ini`); pendiente de validación en consola real (`HOS 23.0.1` + `Atmosphère 1.12.2`).

---

### C-29 — Cartuchos Switch en Página XCI de CardsNX, Montaje Inline sin Modal y Retorno de HOME a XCI (2026-11-26 22:02)
- **Componentes:**
  - `repohomenx/projects/cards/src/CardsActivity.hpp`, `CardsActivity.cpp`
  - `repohomenx/projects/cards/src/vgc/vgc_v2_data.c`
  - `repohomenx/projects/cards/romfs/lang.tsv`
- **Cambios aplicados:**
  1. **Tarjetas con forma de cartucho Nintendo Switch en la página `XCI` (`drawXciCartridge()`):**
     - Desactivado `glassCard()` para entradas XCI (`g.isXci()`), unificando todos los XCI bajo una carcasa física gris oscuro mate con bisel, ventana de etiqueta rebajada, banda roja superior `"NINTENDO SWITCH"` con logo vectorial Joy-Con y carátula encajada debajo (resolución offline subida a `256 px`).
     - **Esquina superior derecha:** badge oscuro semitransparente con el tamaño del archivo (ej. `7.44 GB`), alineado frente a la píldora `USB` / `SD` (con punto verde cuando está montado) sin tapar la carátula.
     - **Borde inferior centrado del cartucho:** versión instalada (ej. `v3.0.3`) y, si hay DLC instalado, badge compacto `DLC ✓` con palomita vectorial cian/verde; eliminados los badges `UPD`/`DLC` sobre el arte.
  2. **Estado visual de montaje inline sobre la carátula (sin ventanas modales ni pop-ups):**
     - `startXciMount()` ya no abre `Task::XciMount`; reporta etapas reales (`STAGE:2`, `STAGE:3` desde `vgcV2MountGame`) y renderiza `drawXciMountOverlay()` directamente sobre la carátula seleccionada (círculo translúcido oscuro, anillo circular cian animado a 60 FPS, icono de cartucho, `"Montando XCI..."` y porcentaje), reflejando también `"Montando cartucho..."` y porcentaje en el botón inferior.
  3. **Retorno de botón HOME directamente a la página `XCI`:**
     - `launchMountedXci()`, `play()` (al reanudar) y `handleHome()` guardan `lastGame = idText(g.id)` (`0xFE...`) y `lastPage = kXci` en `settings.json`.
     - `CardsActivity::onCreate()` detecta el regreso desde un juego XCI (`lastWasXci` o `m_startSuspended` coincidiendo con `m_xci.mountedTitleId()`) y posiciona el Menú HOME directamente en la página `XCI` sobre el cartucho en ejecución.
- **Binarios recompilados (0 errores) y desplegados en `SD_card_root/` y `D:\`:**
  - `switch/SwitchU/bin/menu/main` (`10,959,602 B`): `SHA256 0354631C926DA5A7D523F02EC56153A3B3216BF75DEBF9A47FF9E742AD3FC33C`
  - `switch/CardsNX/CardsNX.nro` y `switch/SwitchU/bin/cardsnx.nro` (`13,449,582 B`): `SHA256 EEC8A87FA9B8B79D324483569010AB144D094B1DEC91875BDECA05053F72E487`
  - `switch/HomeNX/HomeNX.nro` (`50,171,763 B`): `SHA256 ABD4A48C6EA61AF0559464613158ED20EA78C74218AC15B275BA8B539DA99675`
  - `switch/SwitchU/cards/lang.tsv` (`229,571 B`): `SHA256 35DB158C61433CF37C4E20F93B9B20E5D0AA1482A1C1C381BBC8D8D392347927`
- **Estado:** Compilado, verificado por SHA-256 y sincronizado en `SD_card_root/` y microSD `D:\`.

---

### C-30 / E-27 — Corrección de Bloqueo de `m_mutex` en `XciManager` que Ocultaba el Overlay Inline de Montaje en CardsNX (2026-11-26 22:20)
- **Componentes:**
  - `repohomenx/projects/cards/src/XciManager.hpp`, `XciManager.cpp`
  - `repohomenx/projects/cards/src/CardsActivity.cpp`
- **Síntoma:**
  - Al pulsar `A` para montar un `.xci` desde la página `XCI` de CardsNX, no se visualizaba el anillo de progreso ni el estado `"Montando XCI..."` sobre la carátula seleccionada.
- **Causa raíz:**
  - `XciManager::mount()` ejecutaba `vgcV2MountGame()` manteniendo bloqueado `m_mutex` durante todo el montaje (varios segundos). En cada fotograma, `CardsActivity::drawCardExtras()` y `drawPanel()` consultaban `m_xci.isMounted(g)` sobre ese mismo `m_mutex`, congelando el hilo principal de renderizado hasta que terminaba `vgcV2MountGame()`.
- **Solución aplicada:**
  1. Separado `m_mountedMutex` exclusivo para `m_mountedTitleId` y `m_mountedPath` (`isMounted`, `isPathMounted`, `mountedPath`, `mountedTitleId`, `refreshMountedState`).
  2. `XciManager::mount()` y `XciManager::unmount()` ejecutan `vgcV2MountGame()` / `vgcV2UnmountGame()` sobre un `VgcV2Catalog` temporal fuera de `m_mutex`, evitando cualquier bloqueo en el hilo de renderizado; además, `mount()` soporta fallback directo desde `Game` (`fallbackTitleId`/`fallbackPackageId`) si el usuario monta antes de concluir el escaneo inicial.
  3. En `CardsActivity.cpp`, `updateXci()` solicita redibujado continuo durante `m_xciMountJob.valid()`, preserva la selección sobre `m_xciMountPath` si termina un escaneo en paralelo, y renderiza la pista del anillo con `drawRoundedRectOutline` suavizado por GPU.
- **Binarios recompilados (0 errores) y verificados por SHA-256 en `SD_card_root/` y `D:\`:**
  - `switch/SwitchU/bin/menu/main` (`10,960,783 B`): `SHA256 CBD4B6FB02DFE18D5631D2BAE871C5A26DC34EF8201FDF77AF389DF0F5EC4AF3`
  - `switch/CardsNX/CardsNX.nro` y `switch/SwitchU/bin/cardsnx.nro` (`13,449,582 B`): `SHA256 CDA83A7F51CAFE0691E2D27EF74CFDCAEEB420D6AA271E9E553419B07D6DEFBF`
  - `switch/HomeNX/HomeNX.nro` (`50,171,763 B`): `SHA256 093DF7D0854FDB926B36EE7CABBE9356C8D207DA8D4A60F00799979D636166A0`
- **Estado:** Resuelto, compilado y sincronizado en `SD_card_root/` y microSD `D:\` (verificación 100 % coincidente).
