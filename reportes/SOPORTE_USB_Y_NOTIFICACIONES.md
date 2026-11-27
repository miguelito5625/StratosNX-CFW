# Soporte USB Mass Storage, Escritura exFAT y Sistema de Notificaciones

Este archivo documenta la implementación del driver USB Host (`usb:hs`) en `ams_mitm` (NTFS/exFAT lectura y escritura, rechazo de FAT32), el montaje `usb0:` en `XCI Loader NX` y el sistema de notificaciones nativas y vía Ultrahand para conexión/desconexión USB y arranque.

---

## Resumen Rápido de Incidentes

| # | Fecha | Componente | Error / Síntoma | Causa Raíz | Estado |
| :-: | :--- | :--- | :--- | :--- | :--- |
| **E-18** | 2026-11-24 | `Loader` (`fs_code.cpp`), `ams_mitm` (USB/VGC), sysmódulo y apps `xci_loader` v1/v2 (Prueba 15) | Los `.xci` en microSD arrancan en v1 y v2, pero al lanzar un `.xci` por USB (`Super Mario Bros. Wonder`, SSD RTL9210 exFAT) aparece en el Menú Home con carátula real y al iniciar llega solo hasta `ns` `Logo` (`type=2`) sin que `Loader` abra ExeFS ni el juego abra RomFS; además `vgc_debug.log` se fragmentaba en la raíz y `/switch/...` | 1) En `fs_code.cpp`, si el juego de GameCard tenía actualización/parche registrado (`@SdCardContent://...`), `path` no coincidía con `@Gc...56474301:` y se saltaba la ruta VGC hacia `fsp-ldr` real; 2) `OpenVirtualNcaReader` y `cmd 606/610` no detectaban ni desempaquetaban TitleKeys (`.tik`) en XCI convertidos con `RightsId != 0`; 3) `VirtualGameCardStorage` reabría/caminaba el árbol exFAT/NTFS en cada apertura de NCA, la caché USB (`8×16 KB`) sufría thrashing y `BotSendScsiCommand`/`ScsiReadBlocks` no reintentaban `CHECK CONDITION` ni validaban `xfer_len == bytes`; 4) Doble escritura de `vgc_mounted.bin` (app + sysmódulo) durante hot-swap y `fopen` sin reintento en `vgc_debug.c` | **Corregido (`C-17`, compilado, empaquetado y desplegado en `F:\`, listo para Prueba 16 en consola)** |
| **E-26** | 2026-11-26 | `ams_mitm` (`fsmitm_usb.cpp`, `fs_mitm_service.cpp`) + `XCI Loader NX.nro` (`vgc_v2_data.c`) | Al intentar mover un `.xci` de microSD a USB con `[Y] Mover`, la app se cerró con `2168-0002` (`Data Abort` en `0x68`) dentro de `mkdir("usb0:/games")` | `usb0:` solo estaba montado en `fs.mitm` como `IStorage` de solo lectura (cmd `206`), sin dispositivo POSIX registrado en `devoptab`; `mkdir()` de `newlib/libnx` no verifica `FindDevice() == -1` y desreferencia `devoptab_list[-1]` (`NULL + 0x68`) | **Resuelto en `C-27` (motor exFAT R/W + `IFileSystem` en `fs.mitm` y montaje `fsdevMountDevice("usb0")` en `XCI Loader NX`)** |
| **E-28** | 2026-11-27 | Sysmódulo `4200000000000562` (`osd_banner.h`, `main.c`) + Ultrahand `2.5.4` | Tras `C-32`, `fsmitm_usb.cpp` y el sysmódulo detectaron correctamente `'NEXUS_USB'` (`exFAT`, `238.5 / 128.5 / 110.0 GB`, `seq=1..8` sin duplicados), pero ninguna notificación era visible en pantalla | Ultrahand `2.5.4` (`420000000007E51A`, `ovlmenu.ovl`) se ejecuta desde el arranque reteniendo permanentemente la capa `vi:m` superior (`Z = max_z`) en todos los `ViLayerStack`s (`0, 1, 2, 3, 4, 5, 6, 10`), impidiendo la visibilidad de una segunda capa gestionada `vi:m` del sysmódulo `4200000000000562` | **Resuelto en `C-33`: notificaciones USB y de arranque migradas al mismo motor nativo global de Ultrahand (`config/ultrahand/notifications/*.notify` + iconos `50×50` `.rgba`), con respaldo automático `vi:m`** |

---

## Registro Cronológico Detallado

### C-14 — Soporte USB Mass Storage Nativo (NTFS y exFAT, Rechazo de FAT32) + Hot-Plug Dinámico + UI v3.1 con Iconos SD/USB (2026-11-24 11:05–11:22)
- **Objetivo (`promt.txt`):**
  1. Detectar unidades USB en formato **NTFS** y **exFAT**, rechazando explícitamente **FAT32** (sin XCI cortados `.xc0`/`.xc1` en USB).
  2. Mostrar todos los juegos `.xci` juntos (microSD + USB) en `xci_loader.nro` con un pequeño icono en cada juego que identifique si proviene de **microSD (`SD`)** o **USB (`USB`)**.
  3. Avisar claramente al usuario si conecta un USB en **FAT32** (mostrando únicamente los juegos de la microSD).
  4. Detectar conexión y desconexión USB (**hot-plug**) en tiempo real y actualizar automáticamente el catálogo.
  5. Mantener la depuración completa activa en `sdmc:/atmosphere/logs/vgc_debug.log`.
- **Arquitectura elegida (propietario único de `usb:hs` en `ams_mitm`):**
  - El `libusbhsfs.a` instalado en `devkitPro` era la compilación ISC (sin NTFS) y su propia documentación advierte que no es apto para sysmodules/MITM (`1 MiB`/dispositivo); además, tras pulsar `[A]` en `xci_loader.nro` la app sale al Menú Home mientras el juego sigue ejecutándose.
  - Por ello se implementó un **driver USB Host (`usb:hs`) BOT/SCSI + MBR/GPT/SFD + exFAT + NTFS de solo lectura** integrado directamente en `ams_mitm` (que cuenta con `12 MB` de heap, `hosversionSet()` activo y acceso inicial sin restricciones a `usb:hs`), preservando intacto el límite de `896 KB` del sysmódulo `4200000000000562`.
- **Cambios aplicados:**
  1. **Protocolo compartido (`src_xci_loader/common/vgc_usb_state.h`):**
     - Estructura binaria `VgcUsbStateFile` (`sdmc:/atmosphere/vgc_usb_state.bin`, magic `'VBSU'`, `generation`, `device_connected`, `has_fat32_usb`, `has_usable_usb`, `fat32_device_name`, hasta `8` volúmenes y `64` archivos `.xci`).
  2. **Motor USB en `ams_mitm` (`stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.hpp/.cpp`, `fsmitm_module.cpp`, `fs_mitm_service.hpp/.cpp`, `fsmitm_vgc.hpp/.cpp`):**
     - Hilo `ams.mitm.vgc_usb` arrancado desde `MitmModule::ThreadFunction` que espera de forma segura a `NotifyQlaunchReady()` + `2 s` antes de `usbHsInitialize()` (cero bloqueos de arranque).
     - Transporte BOT/SCSI (`INQUIRY`, `TEST UNIT READY`/`REQUEST SENSE`, `READ CAPACITY (10/16)`, `READ (10/16)` con buffers DMA alineados a `4 KB`, caché LRU `8 × 16 KB` y recuperación ante stall/reset).
     - Clasificador MBR/EBR, GPT (omitiendo ESP/MSR) y SFD: monta **NTFS** (fixup USA, `$MFT` fragmentado, `$INDEX_ROOT` + `$INDEX_ALLOCATION`, `$ATTRIBUTE_LIST`, `$DATA` en extents fusionados) y **exFAT** (`NoFatChain` + cadena FAT), y **rechaza explícitamente FAT32/FAT16/FAT12** marcando `has_fat32_usb = 1` y publicando `fat32_device_name` sin listar archivos.
     - Escanea `/`, `/games` y `/xci` (estrictamente `.xci` completos, nunca `.xc0`) y publica atómicamente `vgc_usb_state.bin` (`generation++`) con respaldo periódico de eventos `usb:hs` (hot-plug y hot-unplug). Si se desconecta un USB con un XCI montado, expulsa automáticamente `vgc_mounted.bin` e invalida el índice NCA.
     - `fs_mitm_service.cpp` (`fsp-srv cmd 206 OpenDataStorageByPath`) sirve rutas `@Usb0:/...` como `IStorage` virtual directo con ID de dominio `0x3E00..0x3FFF`.
     - `fsmitm_vgc.cpp` (`ReadXciBytes` y `VirtualGameCardStorage`) detecta rutas `usb*:` y lee directamente por extents USB para montaje NCM/NS, arranque `Loader` (`ExeFS`) y ejecución `RomFS` directa desde USB sin instalación.
     - Trazas completas `[mitm][USB]` activas en `sdmc:/atmosphere/logs/vgc_debug.log`.
  3. **Núcleo VGC y Sysmódulo (`src_xci_loader/common/vgc_core.h/.c` y `src_xci_loader/sysmodule/main.c`):**
     - `vgcIsUsbPath()` y soporte en `vgcOpen`/`vgcReadAbsoluteBytes`/`vgcClose` para abrir rutas `usb*:` mediante `fsp-srv cmd 206` (`@Usb*:`) sin intentar splits `.xc0` en USB.
     - `sysmodule/main.c` cierra el handle local `vgcClose(&g_vgc_ctx)` tras escribir `vgc_mounted.bin` (cero handles colgados ante desconexión USB) y muestra toast `"CARTUCHO XCI USB MONTADO"` cuando procede de USB.
  4. **Interfaz Gráfica v3.1 (`src_xci_loader/app/gui_render.h` y `src_xci_loader/app/main.c`):**
     - Mini iconos pixel-art `guiDrawMiniSdIcon` (cian `SD`) y `guiDrawMiniUsbIcon` (naranja `USB`) + `guiDrawSourceBadge` visibles en **cada tarjeta de la Galería 4×2**, **cada fila de la Vista Técnica**, la **Hero Cover**, la **Ficha Técnica** y la **Barra de Ranura Activa**.
     - **Indicador USB en vivo en la cabecera** (`USB: N XCI (NTFS/exFAT)` / `USB: FAT32 RECHAZADO!` / `USB: SIN DISPOSITIVO`) y contador `CATALOGO: N (X SD | Y USB)`.
     - **Aviso destacado de USB FAT32** en cabecera, barra de ranura, encabezado rojo del panel de juegos y barra de estado inferior, mostrando únicamente los juegos de la microSD cuando el USB está en FAT32.
     - **Hot-plug automático en tiempo real** dentro de `appletMainLoop()` (sondeo ligero de 12 bytes de `generation` cada `~250 ms`), actualizando el catálogo, preservando la selección y registrando `[XCI-APP][USB]` en `vgc_debug.log`.
- **Binarios compilados y sincronizados (`SD_card_root\` y `F:\` verificados con SHA-256 idéntico):**
  - `ams_mitm.kip` (`497,960 B`): `SHA256 2f72467e445ebbea57b85a46b0df4fb356cd681f18b638e10ec5f8267357d188`
  - `atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`): `SHA256 b7a475af1af88758292145a05125c98e1af9a771fd2196f607d85e75a9d00952`
  - `atmosphere\contents\4200000000000562\exefs.nsp` (`127,790 B`): `SHA256 7505f9ef371d67624a2d4c1b414217c0fe7a7e78663ee1328255ada1b87fd2ad`
  - `switch\xci_loader\xci_loader.nro` (`290,872 B`, NACP `v3.1.0`): `SHA256 bc48bcdde7f06b19b0eebf36578d6aad1a817e3de8f1e5023b3700d34dcb7528`
- **Estado:** Compilado sin errores, empaquetado limpio, `0` KIPs sueltos en `F:\atmosphere\kips\`, `vgc_menu.nro` ausente, `boot2.flag` activo y desplegado en `F:\`; **pendiente de validación en consola real con memorias USB NTFS, exFAT y FAT32 (Prueba 15)** (servidor Wi-Fi `vgc_log_server.py` sigue desactivado).

---

### E-18 y C-17 — Diagnóstico de Fallo de Carga USB en `xci_loader` v1/v2 y Correcciones en `Loader`, Motor USB/NCA (`ams_mitm`), Sysmódulo y Apps (2026-11-24 13:10–14:00)
- **Componentes afectados:**
  - `nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.hpp`, `fsmitm_usb.cpp`, `fsmitm_vgc.hpp`, `fsmitm_vgc.cpp`, `fs_mitm_service.cpp`
  - `nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fs/fs_game_card.cpp`, `fs_code.cpp`
  - `nintSwitch/atmosfork/atmosphere/stratosphere/loader/source/ldr_content_management.cpp`, `ldr_process_creation.cpp`
  - `src_xci_loader/common/vgc_debug.c`, `src_xci_loader/sysmodule/main.c`, `src_xci_loader/app/main.c`, `src_xci_loader/app_v2/vgc_v2_data.c`
- **Evidencia de logs (Prueba 15 en `F:\atmosphere\logs\vgc_debug.log`, `F:\vgc_debug.log` y `F:\switch\*\vgc_debug.log`):**
  - El SSD USB (`VID=0BDA PID=9210` Realtek RTL9210 `'KXG60ZNV 256G KIOXIA'`, MBR exFAT, `clus=524288 B`) se montó correctamente en `usb0:`, detectando `usb0:/games/Super Mario Bros. Wonder [010015100B514000][v0].xci` (`Secure Offset: 0xF600`, `Size: 3,769,036,800 B` = XCI convertido con únicamente partición `secure`).
  - Tanto `xci_loader` v1 como `xci_loader_v2` montaron el XCI por USB, extrajeron portada/NACP reales (`66A9C5A9C0F45087.vgcc`), cacharon los 3 NCAs de metadatos y el juego apareció en el Menú Home (`ns`/`ncm` OK).
  - Al intentar iniciar el juego desde el Menú Home, `ncm` ejecutó `618 GetProgramId` (×3) y `610 GetRightsId` (`rc=0x0`), y `ns` montó la sección `Logo` (`type=2`, sin cifrar) dos veces, pero **nunca llegó ninguna llamada `cmd 10 type=0` (`Code`/ExeFS) de `Loader` a `fs.mitm`** ni ninguna llamada `cmd 200` (`RomFS`) del proceso del juego (mismo punto de corte observado antes en `E-16`, mientras `F:\emuMMC\RAW1\Nintendo\Contents\registered` contiene 93 NCAs instalados).
  - Además, aparecieron logs secundarios dispersos en `F:\vgc_debug.log`, `F:\switch\xci_loader\vgc_debug.log` y `F:\switch\xci_loader_v2\vgc_debug.log` por fallos momentáneos de bloqueo SD en `vgc_debug.c`.
- **Causas raíz identificadas y correcciones aplicadas:**
  1. **Bypass de `Loader` en `fs_code.cpp` cuando existe parche/actualización o ruta no-`@Gc*56474301:` para un juego en `StorageId::GameCard`:**
     - En `fs_code.cpp::OpenCodeFileSystemImpl`, si `storage_id == ncm::StorageId::GameCard` pero `lr::RegisteredLocationResolver` entrega una ruta que no empieza por `@Gc...56474301:` (por ejemplo, `@SdCardContent://...` de un update/parche instalado en SD/NAND), la ruta VGC se saltaba por completo y `fsp-ldr::OpenCodeFileSystem` fallaba silenciosamente sin cartucho físico.
     - **Solución:** Se añadió `impl::OpenCodeFileSystemWithPatchViaFreshFsp` (`fsp-srv cmd 7 OpenFileSystemWithPatch(pid, 0 [Code])`) y `impl::VgcLoaderDiagLog` en `fs_game_card.cpp`/`fs_code.cpp`. Si `storage_id == StorageId::GameCard` y `fsp-ldr` real falla, `Loader` ahora cae automáticamente a `fs.mitm cmd 7` (coherente con el `RomFS` servido por `cmd 200`) y registra trazas `[ldr][VGC]` exclusivas de `StorageId::GameCard` en `ldr_content_management.cpp` y `ldr_process_creation.cpp` (cero sobrecarga para títulos digitales normales).
  2. **Detección y desempaquetado de TitleKeys (`.tik`) en XCIs convertidos (`RightsId != 0`) en `fsmitm_vgc.cpp` y `fs_mitm_service.cpp`:**
     - `OpenVirtualNcaReader` abría NCAs sin verificar `RightsId` ni `HasValidInternalKey()` (la sección `2` `Logo` no está cifrada, por eso `ns` lograba montarla aun con TitleKey faltante mientras `Code`/`RomFS`/`es` fallaban).
     - **Solución:** `OpenVirtualNcaReader` ahora inspecciona `RightsId` e `ikey`, registra `rid=%d ikey=%d tik=%d`, busca un `.tik` común coincidente en la partición `secure` del XCI montado (`tik[0x281] == 0`, `tik[0x2A0..0x2AF] == rid`), desempaqueta la TitleKey con `splEsInitialize()` + `splEsUnwrapAesWrappedTitlekey(tik + 0x180, spl_gen, sealed)` + `splEsExit()`, la cachea por `RightsId` (limpiada al desmontar) y aplica `reader->SetExternalDecryptionKey(...)`. Asimismo, `cmd 606` y `cmd 610` registran `kgen`/`rid`/`tik` exactos y devuelven `RightsId = 0` cuando la clave se resolvió desde `.tik` embebido para evitar bloqueos de `es` por falta de ticket en NAND.
  3. **Robustez, caché y rendimiento del controlador USB Mass Storage (`fsmitm_usb.hpp/.cpp` y `fsmitm_vgc.cpp`):**
     - `VirtualGameCardStorage` reabría el XCI USB y volvía a recorrer directorios y cadenas FAT/NTFS en cada apertura de NCA (23+ aperturas solo al montar/iniciar). Se implementó una caché compartida LRU de 4 archivos abiertos (`OpenUsbFileCached`, clave `usbN:/rel` + `volume_generation`, rutas de hasta `512 B`) usada por `VirtualGameCardStorage` mediante `std::shared_ptr<const usb::UsbOpenFile>`.
     - Se duplicó la caché de bloques USB de `8×16 KB` (`128 KB`) a `16×16 KB` (`256 KB`) para evitar *thrashing* en lecturas IVFC/FAT/HFS0.
     - En `BotSendScsiCommand`: se rastrea `data_rc` separado de la lectura CSW, se manejan paquetes bulk-IN fragmentados con `ep_in_max_pkt` y se reintenta hasta 3 veces ante error de transporte/CSW en lugar de devolver buffers corruptos silenciosamente.
     - En `ScsiReadBlocks`: se valida `xfer_len == bytes`, se registra `SCSI sense` (`sk`/`asc`), se reintenta hasta 3 veces con pausa de `50 ms` ante `CHECK CONDITION` (`sk=0x02` Not Ready / `sk=0x06` Unit Attention, frecuente en puentes USB NVMe Realtek RTL9210) y se loguea `[mitm][USB][ERR]` ante cualquier fallo.
     - Se movieron buffers grandes (`segs[8][256]`, `buf[4096]`) al heap en `OpenUsbFileLocked`/`ExFatListDirLocked` para proteger la pila de hilos IPC; se aceptaron entradas secundarias exFAT benignas `(type & 0xC0) == 0xC0`; se resolvió `$DATA` en NTFS cuando el índice reporta `< 0x10000`; y se agregó escaneo de 1 nivel de subcarpetas dentro de `/games` y `/xci`.
  4. **Eliminación de carrera hot-swap en `vgc_mounted.bin` y unificación estricta del log (`vgc_debug.c`, sysmódulo y apps v1/v2):**
     - En `src_xci_loader/common/vgc_debug.c`: añadido bucle de 20 reintentos de `5 ms` (`100 ms` máx.) en `openUnifiedLogFile()` y deshabilitado el fallback relativo `"vgc_debug.log"` en Switch para evitar archivos de log dispersos.
     - En `src_xci_loader/sysmodule/main.c`: escritura atómica de `vgc_mounted.bin` vía `vgc_mounted.tmp` -> `rename` y pausa de estabilización hot-swap subida de `300 ms` a `400 ms` (manteniendo intactos `INNER_HEAP_SIZE = 0xE0000` y `hosversionSet()`).
     - En `src_xci_loader/app/main.c` (`v3.1.1`) y `src_xci_loader/app_v2/vgc_v2_data.c` (`v2.0.0`): eliminada la pre-escritura duplicada de `vgc_mounted.bin` antes de enviar `vgc_cmd.bin` cuando el sysmódulo está activo (`vgc_boot_ok.flag`), dejando al sysmódulo como único escritor atómico (con fallback seguro si el sysmódulo no responde en `2.5 s`), y ampliado el límite de sonda Control NCA de `16 MB` a `32 MB`.
- **Binarios recompilados, empaquetados desde `package3` oficial `1.12.2-master-4e3f37038` y verificados bit-a-bit idénticos entre `SD_card_root\` y `F:\`:**
  - `loader.kip` (`212,708 B`): `SHA256 c9aa7033bb94d1c9afe65dc9e422e7b9153d49d9f66ee4bd11c08a2d36d5b49a`
  - `ncm.kip` (`212,044 B`): `SHA256 2ce63adc86a275679bfb780af78e91448f25d3ddb43412a73ae78badfd95f7da`
  - `sm.kip` (`32,200 B`): `SHA256 89cf706ab4e202e07338206e6d8761589863704aaf563735fc6c19a14b980227`
  - `ams_mitm.kip` (`502,608 B`): `SHA256 9c090c87675c8e4ea55d7822873caae4a4912c936818407b1f94c1bf0797d67e`
  - `atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`): `SHA256 54dbc24dc4b75a16453ef02513b7c899df618c769db9902a71b9f058c831a3c1`
  - `atmosphere\contents\4200000000000562\exefs.nsp` (`128,036 B`): `SHA256 be2231c2b2414e87783257c49e7d4eac8b86255967c8738b75434afb907516d6`
  - `switch\xci_loader\xci_loader.nro` (`310,029 B`, NACP `v3.1.1`): `SHA256 48cc310cf41a67a5a2ccfbe88e7bd3e183a6e10b3d6c08e114ccc861f7744fb7`
  - `switch\xci_loader_v2\xci_loader_v2.nro` (`442,298 B`, NACP `v2.0.0`): `SHA256 61d29a535ad7b0773e5fa7a30b47f60e688e92219223e13c94ef04f7e1e39703`
- **Limpieza y verificación final en `F:\`:** Verificada la ausencia de logs dispersos (`F:\atmosphere\logs\vgc_debug.log` es el único archivo de log) y de archivos temporales de estado (`vgc_mounted.bin`, `vgc_cmd.bin`, `vgc_status.bin`); confirmado `boot2.flag = True`, `0` KIPs en `F:\atmosphere\kips\`, `fusee.bin` oficial (`112,160 B`) y `vgc_menu.nro = False`.
- **Estado:** Todos los componentes compilados, empaquetados y sincronizados en `SD_card_root\` y `F:\` con SHA-256 verificado; **listo para Prueba 16 en consola real**. Si algún `.xci` convertido careciera de `.tik` embebido con `RightsId != 0` e `ikey=0`, el nuevo `vgc_debug.log` ahora registrará explícitamente `[mitm][NCA][WARN]` y las trazas `[ldr][VGC]`.

---

### C-27 / E-26 — Motor exFAT Lectura/Escritura + `IFileSystem` USB en `fs.mitm` y Montaje `usb0:` en `XCI Loader NX` (2026-11-26 18:00)
- **Componentes:**
  - `nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.hpp/.cpp`, `fs_mitm_service.cpp` → `ams_mitm.kip` → `SD_card_root/atmosphere/package3`
  - `src_xci_loader/app_v2/vgc_v2_data.h/.c`, `vgc_v2_render.h/.c`, `main.c` → `SD_card_root/switch/XCI Loader NX/XCI Loader NX.nro`
- **Síntoma / Evidencia de logs (`01795736244_054ff2ed8bc6a000.log`):**
  - Al pulsar `[Y] Mover` sobre un `.xci` en microSD hacia USB, la app se cerró con `Result: 0x4A8 (2168-0002)` (`Data Abort`, `Address: 0x68`, `X0=0xFFFFFFFF`) en `vgcV2ExecuteMoveJob` → `mkdir("usb0:/games")`.
- **Causa raíz:**
  - `fsmitm_usb.cpp` exponía los archivos USB únicamente en modo solo lectura vía `fsp-srv cmd 206` (`IStorage`). `XCI Loader NX` no tenía `usb0:` registrado en `devoptab`, y `mkdir()` de `newlib/libnx` desreferencia `devoptab_list[-1]` (`NULL + 0x68`) cuando `FindDevice()` devuelve `-1`.
- **Solución aplicada (Opción A — movimiento completo `microSD ↔ USB`):**
  1. **Transporte SCSI Write + motor exFAT R/W en `fsmitm_usb.cpp`:**
     - Añadidos `BotSendScsiWriteCommand`, `ScsiWriteBlocks` (`WRITE(10)`/`WRITE(16)`), `ScsiSyncCache` (`SYNCHRONIZE CACHE(10)`), `DiskWriteBytesLocked`, `VolWriteBytesLocked` e invalidación coherente de caché LRU y caché de archivos abiertos.
     - Implementado motor completo exFAT R/W conforme a especificación: lectura/actualización de *Allocation Bitmap* (`0x81`), consulta real de espacio libre (`ExFatGetFreeSpaceLocked`), asignación/liberación de clústeres con encadenado FAT, creación de directorios/archivos con `NameHash` y `EntrySetChecksum`, escritura incremental, renombrado atómico sin copia de datos, borrado de entradas y actualización automática de `vgc_usb_state.bin` al renombrar o eliminar `.xci`.
     - Expuesto `VgcUsbFileSystem` (`ams::fs::fsa::IFileSystem` / `IFile` / `IDirectory`) mediante `OpenUsbVolumeFileSystem()` interceptado en `FsMitmService::OpenFileSystemWithId` (`cmd 10`) para rutas `@UsbN:/`.
  2. **Montaje POSIX `usb0:` y protección `devoptab` en `XCI Loader NX` (`vgc_v2_data.c`):**
     - `syncUsbDevoptabs()` abre `@UsbN:/` vía `fsOpenFileSystemWithId` y lo monta en `devoptab` con `fsdevMountDevice("usb0", usb_fs)` (desmontando limpiamente al desconectar USB o salir).
     - `isPosixDeviceRegistered()` (`FindDevice()`/`devoptab_list`) protege todas las llamadas POSIX (`mkdir`, `fopen`, `stat`, `statvfs`, `remove`).
- **Binarios recompilados y verificados:**
  - `ams_mitm.kip` (`532,740 B`): `SHA256 dec6c05399bcc05c403ff355184131b646febe5742a7da0eab976e763389ca43`
  - `SD_card_root\atmosphere\package3` (`8,388,608 B`, 8/8 KIPs verificados): `SHA256 4ae8364993b5c5bd0a530cce6b2b5ef42f26ec8766f1b6be3cd388abf9c5b7a6`
  - `SD_card_root\switch\XCI Loader NX\XCI Loader NX.nro` (`657,787 B`): `SHA256 1362C6DB8F20AA7897C68FD0F273E25A2A387551B6255F3731111094C9949082`
- **Estado:** Compilado, verificado y desplegado vía FTP en `192.168.1.24:5000`; requiere reinicio de consola para cargar el nuevo `package3`.

---

### C-32 — Sistema de Notificaciones Nativas de Nintendo Switch para Conexión y Desconexión USB (2026-11-27 11:10)
- **Componentes:**
  - `src_xci_loader/common/vgc_usb_notify.h` (protocolo binario de eventos USB `vgc_usb_notify.bin` y helper `vgcUsbFormatGb`)
  - `nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp` → `ams_mitm.kip` → `SD_card_root/atmosphere/package3`
  - `src_xci_loader/sysmodule/gen_osd_font.py`, `osd_font.h`, `osd_banner.h`, `main.c` → `SD_card_root/atmosphere/contents/4200000000000562/exefs.nsp`
  - `src_xci_loader/app_v2/main.c`, `vgc_v2_data.c` → `SD_card_root/switch/XCI Loader NX/XCI Loader NX.nro`
- **Arquitectura implementada:**
  1. **Productor de eventos USB, etiquetas y espacio real en `ams_mitm` (`fsmitm_usb.cpp`):**
     - Extracción de la etiqueta real del volumen en **exFAT** (entrada `0x83` del directorio raíz), **NTFS** (MFT `3` `$Volume` atributo `0x60` `$VOLUME_NAME`), **FAT32/FAT16/12** (`ATTR_VOLUME_ID` raíz + VBR) y **ext2/3/4** (superbloque `+0x438`), con respaldo automático al nombre hardware SCSI INQUIRY / `VID:PID`.
     - Cálculo real y optimizado (`64 KB` SCSI directo + `__builtin_popcountll`) de espacio **total, utilizado y libre** en **exFAT** (bitmap `0x81`) y nuevo motor para **NTFS** (MFT `6` `$Bitmap`, también expuesto en `VgcUsbFileSystem::DoGetFreeSpaceSize`/`DoGetTotalSpaceSize`), más verificación real de acceso al directorio raíz antes de confirmar el montaje.
     - Detección ampliada de formatos incompatibles (`FAT32`, `FAT16/12`, `ext2`, `ext3`, `ext4`, `HFS+`, `APFS`, `Linux`, `Desconocido`) y errores de acceso en particiones `exFAT`/`NTFS` dañadas.
     - Publicación atómica en buffer circular `sdmc:/atmosphere/vgc_usb_notify.bin` (`magic='NBSU'`, secuencia monotónica `seq`, emparejamiento 1:1 `notified_connected` + etiqueta persistida `notify_label` por dispositivo para garantizar desconexión con nombre exacto y cero duplicados), preservando 100 % la compatibilidad binaria de `vgc_usb_state.bin`.
  2. **Presentador nativo del sistema Nintendo Switch en el sysmódulo `4200000000000562` (`osd_banner.h`, `osd_font.h`, `main.c`):**
     - Renderizador de tarjetas de notificación estilo Horizon OS (`544×104` `RGBA4444` en capa gestionada `vi:m` sobre todos los `ViLayerStack`s, dentro del límite `INNER_HEAP_SIZE = 0xE0000` / `896 KB`), adaptable automáticamente al tema Claro/Oscuro real del sistema (`setsysGetColorSetId()`), con fuente proporcional antialiasing UTF-8 (`osd_font.h` en `.rodata`, `22.6 KB`, cero heap), iconos vectoriales semánticos, barra de uso de capacidad y animación suave de entrada/salida.
     - **Al conectar exFAT/NTFS accesible:** muestra formato, nombre/etiqueta y `Total / Usado / Libre (GB)` + barra de uso.
     - **Al conectar otro formato (o fallo de acceso):** muestra notificación de error indicando incompatibilidad y recomendando `exFAT o NTFS`.
     - **Al desconectar USB:** muestra notificación nativa con el nombre/etiqueta del dispositivo retirado y actualiza el estado interno anti-duplicados (`g_usb_tracked[]` + `g_usb_last_seq`).
     - Cola FIFO no reentrante (`OSD_QUEUE_CAP = 8`) con polling continuo de `vgc_cmd.bin` y `vgc_usb_notify.bin` (cabecera rápida de `16 B`) y limpieza de `vgc_usb_notify.bin` residual al arranque.
  3. **Eliminación de notificaciones propias de USB en `XCI Loader NX` (`app_v2/main.c`, `vgc_v2_data.c`):**
     - Suprimidos el toast `"USB desconectado"`, el aviso de progreso hot-plug `"Actualizando dispositivos USB..."`, el banner de error `"USB en FAT32 no compatible"` y el toast de filtro USB sin unidad conectada; el catálogo, filtros L/R, barras de almacenamiento y transferencias siguen operando en segundo plano sin ventanas ni notificaciones propias.
- **Verificación automatizada realizada:**
  - Compilación limpia (`0` errores) de `ams_mitm.kip`, `vgc_sysmodule.elf` (`hosversionSet`, `setsysGetColorSetId`, `osdShowNotification`, `pollUsbNotifyFile` verificados) y `XCI Loader NX.nro`.
  - `_Static_assert` en `aarch64-none-elf-gcc` confirmando `12/12` tamaños y offsets exactos (`VgcUsbNotifyEvent = 128 B`, `VgcUsbNotifyFile = 1,040 B`).
  - Pruebas de ajuste tipográfico (`19/19` cadenas dentro de `448 px` sin desbordamiento), conteo de bits de bitmaps y simulación de deduplicación/ráfagas plug-unplug (`100 % PASS`).
- **Binarios compilados y verificados bit a bit entre `SD_card_root/` y `D:\`:**
  - `ams_mitm.kip` (`541,536 B`): `SHA256 0A1F3C990DD2EF8821415541778D8A1F66C387298B6856365F0EAAC75198D42F`
  - `atmosphere/package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`, `MATCH=True`): `SHA256 187F153D755CE358936EB52B687626A105F3E5366D913715309A49622F9F9ED7`
  - `atmosphere/contents/4200000000000562/exefs.nsp` (`152,427 B`, `MATCH=True`): `SHA256 71E87DC861A382790A5958F352C20EEA80D5BF3392290964DC66C21EA3F3E6E5`
  - `switch/XCI Loader NX/XCI Loader NX.nro` (`665,979 B`, `MATCH=True`): `SHA256 F124FAFE414B585FA4B6EC680894B9610168C615F174B6D76FFD9D4CD8CC2184`
- **Limpieza verificada en `D:\`:** Eliminados `D:\atmosphere\logs\dns_mitm_startup.log` y `D:\atmosphere\logs\vgc_debug.log` (`0` logs/reportes restantes en todos los directorios objetivo; `0` KIPs sueltos; configuraciones y carátulas intactas).
- **Estado:** Compilado, verificado y desplegado en `SD_card_root/` y microSD `D:\`; listo para pruebas en consola real (`HOS 23.0.1` + `Atmosphère 1.12.2`).

---

### C-33 / E-28 — Notificaciones USB y de Arranque mediante el Motor Global de Ultrahand (Estilo *"Ultrahand is started"*) (2026-11-27 11:58)
- **Componentes:**
  - `src_xci_loader/sysmodule/osd_banner.h`, `src_xci_loader/sysmodule/main.c` → `SD_card_root/atmosphere/contents/4200000000000562/exefs.nsp`
  - Iconos `50×50` RGBA8888 (`10,000 B`): `SD_card_root/config/ultrahand/assets/notifications/{VgcUsbOk,VgcUsbErr,VgcUsbEject,VgcSys}.rgba`
- **Síntoma y evidencia de logs de Prueba 1 (`D:\atmosphere\logs\vgc_debug.log`, `193` líneas, `0` crashes/fatals/erpt):**
  - El productor USB (`fsmitm_usb.cpp`) y el canal `vgc_usb_notify.bin` operaron al 100 % en hardware real:
    - Etiqueta real extraída: `'NEXUS_USB'` (`KXG60ZNV 256G KIOXIA`, MBR, `exFAT`).
    - Espacio real calculado: `Total: 238.5 GB · Usado: 128.5 GB · Libre: 110.0 GB`.
    - Eventos `seq=1..8` (conexión y desconexión) recibidos por el sysmódulo `4200000000000562` en `~70 ms`, sin duplicados y descartando correctamente un rebote transitorio de conexión (`id=1342308352` con fallo de SCSI INQUIRY).
  - Sin embargo, el usuario no veía ninguna notificación en pantalla (ni `SYSMODULO XCI LOADER OK` ni los avisos USB).
- **Causa raíz confirmada por desensamblado de `D:\switch\.overlays\ovlmenu.ovl` (`Ultrahand 2.5.4`):**
  - En la consola estaba activo Ultrahand `2.5.4` (`420000000007E51A` con `boot2.flag`, `notifications=true`, `switch_2_style=true`, `D:\config\ultrahand\flags\NOTIFICATIONS.flag`).
  - Al iniciar (`0x4e0e8..0x4e264` en `ovlmenu.ovl`), Ultrahand crea y retiene de forma permanente su capa gestionada `vi:m` a `Z = max_z` en los 8 `ViLayerStack`s (`0, 1, 2, 3, 4, 5, 6, 10`), dejando invisible cualquier segunda capa `vi:m` creada por otro sysmódulo sobre los planos hardware limitados de `nvdisp`.
  - A la vez, el desensamblado de `0x1b740..0x1bc1c` de `ovlmenu.ovl` confirmó el protocolo exacto de **API Notifications** de Ultrahand `2.5.4` (el mismo motor global que presenta *"Ultrahand is started"* sobre cualquier pantalla de Horizon OS): archivos JSON `sdmc:/config/ultrahand/notifications/{APP_ID}-{ID}.notify` con claves `title`, `text`, `font_size` (`8..48`), `priority`, `duration` (`500..30000 ms`), `alignment`, `split_type`, `show_time` (`"true"`/`"false"`), iconos `50×50` RGBA8888 en `sdmc:/config/ultrahand/assets/notifications/{APP_ID}.rgba`, y borrado automático tras el consumo.
- **Solución aplicada:**
  1. **Integración nativa con el motor de notificaciones de Ultrahand (`osd_banner.h`, `main.c`):**
     - `osdIsUltrahandNotifyActive()` verifica en vivo que el proceso `0x420000000007E51A` esté ejecutándose (protegido por `hosversionAtLeast(5, 0, 0)`), que exista `ovlmenu.ovl`, que exista `NOTIFICATIONS.flag` y que `notifications=false` no esté desactivado en `config.ini` (sin modificar ninguna configuración del usuario).
     - `osdUltrahandSend()` escribe archivos JSON escapados de forma atómica (`.tmp` → `rename()` → `.notify` con hasta 8 reintentos) y despacha instantáneamente sin bloquear el bucle principal del sysmódulo:
       - **USB exFAT/NTFS conectado:** `VgcUsbOk` · Título `"USB conectado (exFAT|NTFS)"` · Texto `"<Nombre> | Total: X GB | Usado: Y GB | Libre: Z GB"` (`5500 ms`).
       - **USB formato incompatible / error de acceso:** `VgcUsbErr` · Título `"USB no compatible (<FMT>)"` / `"Error de acceso USB (<FMT>)"` · Texto `"<Nombre> - Formato no compatible. Usa exFAT o NTFS."` (`6000 ms`).
       - **USB desconectado:** `VgcUsbEject` · Título `"USB desconectado"` · Texto `"<Nombre> - Dispositivo desconectado."` (`4000 ms`).
       - **Arranque / Cartucho XCI:** `VgcSys` · `"SYSMODULO XCI LOADER OK"` (esperando hasta `3.5 s`–`6.5 s` si Ultrahand está en `boot2` para aparecer limpiamente tras *"Ultrahand is started"*).
     - `osdUltrahandEnsureIcons()` genera automáticamente los 4 iconos `50×50` RGBA8888 si faltan (y se pre-despliegan además en `SD_card_root/` y `D:\`); `osdUltrahandCleanupTempFiles()` limpia únicamente `Vgc*.tmp` huérfanos al arranque.
     - Si Ultrahand no está activo o sus notificaciones API están desactivadas, el sysmódulo recurre automáticamente al respaldo directo `osdShowNotificationDirectVi()` (ahora con trazas completas de `Result` en `vgc_debug.log`).
- **Verificación automatizada realizada:**
  - Compilación limpia (`-Wall -Wextra`, `0` errores, `0` warnings) de `vgc_sysmodule.elf` (`INNER_HEAP_SIZE = 896 KB`, símbolos `hosversionSet`, `setsysGetFirmwareVersion`, `osdUltrahandSend`, `osdShowNotification`, `pollUsbNotifyFile` verificados).
  - Validación con `json.loads()` de los 7 escenarios de notificación contra las reglas exactas de `ovlmenu.ovl 2.5.4` y generación verificada de los 4 iconos `50×50` (`10,000 B` cada uno).
- **Binarios y recursos verificados bit a bit (SHA-256 100 % coincidente entre `SD_card_root/` y `D:\`):**
  - `atmosphere/contents/4200000000000562/exefs.nsp` (`155,139 B`): `SHA256 2573CDF70A14D22892A75A866138A8718C6EBA73EB7180A584A6A55F9EAC01E5`
  - `config/ultrahand/assets/notifications/VgcUsbOk.rgba` (`10,000 B`): `SHA256 6DBF4B70859ACA86FFC1687AB3423349CEA1646F91B0E2B5005B5A7F10C9B2F4`
  - `config/ultrahand/assets/notifications/VgcUsbErr.rgba` (`10,000 B`): `SHA256 FD284F510B7419F9465B573CE1341FD96270B6687D2E5AA761DB864DB5847A63`
  - `config/ultrahand/assets/notifications/VgcUsbEject.rgba` (`10,000 B`): `SHA256 B3CBC85FE04621088F35A45025AA752CDDD17FF7F8EDD13A5E97126C28382DDF`
  - `config/ultrahand/assets/notifications/VgcSys.rgba` (`10,000 B`): `SHA256 182D7F95DF69E1AC7ACE1836485D8E1BC0B7B608B029997440ABC9DABE7FA317`
  - `atmosphere/package3` (`8,388,608 B`, sin cambios respecto a C-32): `SHA256 187F153D755CE358936EB52B687626A105F3E5366D913715309A49622F9F9ED7`
  - `switch/XCI Loader NX/XCI Loader NX.nro` (`665,979 B`, sin cambios respecto a C-32): `SHA256 F124FAFE414B585FA4B6EC680894B9610168C615F174B6D76FFD9D4CD8CC2184`
- **Limpieza verificada en `D:\`:** Eliminados únicamente `D:\atmosphere\logs\dns_mitm_startup.log` y `D:\atmosphere\logs\vgc_debug.log` (`0` logs/reportes restantes en todos los directorios objetivo; `0` KIPs sueltos en `D:\atmosphere\kips\`; configuraciones de CardsNX, SwitchU y Ultrahand intactas).
- **Estado:** Compilado, verificado y desplegado en `SD_card_root/` y microSD `D:\`; listo para validación en consola real (`HOS 23.0.1` + `Atmosphère 1.12.2` + `Ultrahand 2.5.4`).
