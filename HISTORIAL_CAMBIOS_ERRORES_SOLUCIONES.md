# Historial de Cambios, Errores y Soluciones Aplicadas — StarDust XCI Loader (VGC)

Este archivo registra cronológicamente **todos los cambios implementados, los errores encontrados (de compilación y de ejecución en consola real) y las soluciones aplicadas** durante el desarrollo del cargador XCI sin instalación para **StarDust CFW Pack** (**Atmosphère `1.12.2-master-4e3f37038` / Horizon OS `23.0.1`**, consola Mariko V2 `XKW40005748132`).

> **Regla del proyecto (`.agents/rules/contexto_proyecto.md`):** Este historial registra **únicamente** cambios, errores y soluciones relacionados con **Atmosphère** y **todo lo necesario para lograr cargar y ejecutar archivos `.xci` sin instalarlos** (excluyendo herramientas externas de PC o temas ajenos al CFW/cargador). Cada nuevo cambio significativo dentro de este alcance debe agregarse al final de este documento con fecha, componente, evidencia de logs/hashes y estado.

---

## Resumen Rápido de Incidentes

| # | Fecha | Componente | Error / Síntoma | Causa Raíz | Estado |
| :-: | :--- | :--- | :--- | :--- | :--- |
| **E-01** | 2026-11-23 | Compilación `ams_mitm` | `make` fallaba por ausencia de `uname` y `sed` | Faltaba `C:\Program Files\Git\usr\bin` en `$env:PATH` | **Resuelto** |
| **E-02** | 2026-11-23 | Empaquetado `package3` | `build_package3.py` fallaba con `ModuleNotFoundError: No module named 'lz4'` | Python del entorno no tenía módulo `lz4` | **Resuelto** |
| **E-03** | 2026-11-23 | Arranque CFW (`am` `0100000000000023`) | Fatal error `0x25A0B (2011-0301)` (`ResultSessionClosed`) antes de la pantalla de bloqueo | Sección `[lm]` insertada en medio de `[atmosphere]` en `system_settings.ini` + mezcla de `package3`/sysmodules/temas antiguos de StarDust en FW `23.0.1` | **Resuelto** |
| **E-04** | 2026-11-23 | Arranque CFW (Prueba 2) | Pantalla negra tras notificación de inicio de Ultrahand (sin crash report) | Combinación de reserva fija `custom_overlay_memory_MB=10` de Ultrahand + heap `2.5 MB` en sysmódulo + bug oculto E-05 (`hosversionGet() == 0`) | **Mitigado / Resuelto en E-05** |
| **E-05** | 2026-11-23 | Sysmódulo `4200000000000562` (Prueba 3) | Pantalla negra permanente aun sin Ultrahand; log imprimía `PID=72057594037932032` (`0x0100000000001000`) | `__appInit()` no llamaba a `hosversionSet()`, haciendo que `libnx` enviara `cmd 3` (`HookToCreateProcess`) en vez de `cmd 2` (`GetProcessId`), suspendiendo `qlaunch` al nacer | **Resuelto y validado en consola (`HOS=23.0.1`, `PID=132`, OSD OK)** |
| **E-06** | 2026-11-23 | Analizador XCI / `fs.mitm` | Discrepancias de formato XCI (`RomSize`, `ValidDataEndAddress`, `PackageId` 16 B) y `R_SUCCEED()` con `out` nulo en `OpenDataStorageByPath*` | Errores detectados por auditoría (`PLAN_IMPLEMENTACION_XCI_LOADER_CORREGIDO.md`) e inspección de código fuente | **Resuelto** |
| **E-07** | 2026-11-23 | Analizador XCI / `vgc_core.c` (Prueba 4) | Montaje cancelado en `xci_loader.nro` con `err=-6` (`VGC_ERR_OUT_OF_BOUNDS`) | Los XCI trimeados (`Chicken Run` y `Harvest Moon`) recortan `0x200` B de padding final de la partición `secure` al límite exacto de los 4 NCAs | **Resuelto y validado en vivo (Prueba 5)** |
| **E-08** | 2026-11-23 | `fs.mitm` (Prueba 5 vía Wi-Fi) | XCI montados y `GPIO 15 LOW` OK, pero cero líneas `[mitm]` de `ns`/`ncm` en log en vivo | `OpenDeviceOperator` (cmd `400`) solo envolvía sesiones si `vgc_mounted.bin` existía al arranque y `OpenGameCardDetectionEventNotifier` (cmd `501`) no estaba interceptado | **Resuelto y validado en Prueba 6 (`ns` despertó y llamó 200/202/203)** |
| **E-09** | 2026-11-23 | `sm.kip`, `ncm.kip`, `fs.mitm` (Pruebas 6–9) | `ns` llama `200/202/203`, muestra *"No se ha podido leer la tarjeta de juego. Extráela y vuelve a insertarla."* y queda consultando `200` cada 1 s; `ncm` nunca aparecía en `[mitm]` | Bloqueado en pruebas 7–9 por **E-11** (`atmosphere/kips/ams_mitm.kip` obsoleto de las `21:38` anulando `package3`); al eliminar el KIP suelto en Prueba 10, `ns` avanzó a `222` y `220` | **Resuelto en Prueba 10 (`ns` superó `203` y avanzó a `222`/`220`)** |
| **E-10** | 2026-11-23 | `xci_loader.nro` (`hbloader` `050000baddad0000`) | Crash report `0x2A8 (2168-0001)` `Instruction Abort` en `PC=0x0` al regresar al Menú Home tras pulsar `A` | `envSetExitFuncPtr(NULL)` hacía saltar a `crt0` a dirección `0x0` al salir de `main()` | **Resuelto y validado en consola (Pruebas 9 y 10: cero crash reports)** |
| **E-11** | 2026-11-23 | Despliegue KIP (`atmosphere/kips/`) y `VgcLog` (Prueba 9) | Ninguno de los cambios nuevos de `ams_mitm.kip` (`Ncm`, `610/618`, `217..222`, `1007/1008`, `[mitm][DIAG]`, `[mitm][TRACE]`) se ejecutó en pruebas 7–9; líneas perdidas en `vgc_debug.log` | Existía un `atmosphere/kips/ams_mitm.kip` obsoleto (`458,196 B`, `21:38:34`) que `fusee.bin` cargaba sobre `package3` + `VgcLog`/`NcmDiagLog` sin mutex ni reintento ante `ResultTargetLocked` | **Resuelto y validado en consola (Prueba 10)** |
| **E-12** | 2026-11-23 | `fs.mitm` (`IDeviceOperator 222 GetGameCardCardHeader`, Prueba 10) | Al montar un XCI de Switch 1, Horizon OS `23.0.1` muestra *"No es posible ejecutar juegos de Nintendo Switch 2 en esta consola"* tras llamar `203 -> 222 -> 202 -> 220 -> 202 -> 222` | `GetGameCardCardHeader` devuelve `GameCardCardHeader` (`0x600 B`: `0x000..0x0FF` `Signature`, `0x100..0x1FF` `Header`), pero leía el XCI desde `0x100` en vez de `0x000`, copiando el relleno `0xFF` de `0x200..0x2FF` en `out[0x100..0x1FF]` y dejando `Flags2` (`out[0x11D]`) en `0xFF` (`IsSecondCardHeader = 1`) | **Resuelto y validado en consola (Prueba 11: superó `222`, `205` y montó `31 OpenGameCardFileSystem`)** |
| **E-13** | 2026-11-24 | `fs.mitm` (`cmd 8/10/206/213/610/618`) y `xci_loader.nro` (Prueba 12) | `ns` montó `secure` (`cmd 31`), halló `<hash>.cnmt.nca` y lo redirigió a `@Sdcard:/atmosphere/vgc_cache/...`, pero `fs` devolvió **`rc=0xFDE99002 / 0x85299002` (`2002-5320`)**; idéntico error `2002-5320` en `xci_loader.nro` (`fsGetProgramId` / `ControlMount`), causando *"No se ha podido leer la tarjeta. Extráela y vuelve a insertarla."* | El `fs` real de Horizon OS rechaza con `2002-5320` abrir/leer desde `@Sdcard:` cualquier NCA con `DistributionType == GameCard (0x01)` (los archivos extraídos en `vgc_cache` estaban bit-exactos: SHA-256 = `39f200de...` coincidente con el nombre) | **Resuelto y validado en consola (Prueba 13: ambos `.xci` visibles en Menú Home con icono y título reales)** |
| **E-14** | 2026-11-24 | Despliegue Homebrew (`switch/`) | La aplicación *StarDust XCI Loader* aparecía **2 veces** en `hbmenu` | Existían simultáneamente la copia heredada `switch/vgc_menu.nro` y `switch/xci_loader/xci_loader.nro` con el mismo NACP | **Resuelto y validado en consola (Prueba 13)** |
| **E-15** | 2026-11-24 | `xci_loader.nro` (`src_xci_loader/app/main.c`, Prueba 12) | Al regresar automáticamente al Menú Home tras pulsar `A` (y cerrar el aviso de tarjeta), Horizon OS mostraba *"Se ha cerrado el programa a causa de un error"* (sin crash report) | `main.c` invocaba `svcExitProcess()` directamente en modo Applet (`Album`), terminando el proceso sin pasar por `appletExit()` ni notificar cierre normal a `am` | **Resuelto y validado en consola (Prueba 13: regreso al Home limpio, `HomeBtn_rc=0x0`, 0 crashes)** |
| **E-16** | 2026-11-24 | `Loader` (`0100000000000001`), `sm`, `libstratosphere` (`fs_code.cpp`) y `fs.mitm` (Prueba 13) | **Hito Fase A validado** (ambos `.xci` aparecen en el Menú Home con icono/título reales), pero al pulsar el icono del juego para iniciarlo el juego no arranca | Tras completar `ns`/`ncm` (`GetProgramId`/`GetRightsId`/`OpenFileSystemWithId(Logo)` -> `rc=0x0`), `loader.kip` llama a `fsp-ldr::OpenCodeFileSystem` contra el `fs` real sin cartucho físico; además `AM` (`0x010000000000001E`) quedaba `allow=0` en arranque y faltaba interceptar `RomFS`/`RightsId` de procesos retail (`fsp-srv` `2/7/9/200..212/606`) con IDs de dominio libres de colisiones | **Resuelto y validado en consola (Prueba 14: ambos `.xci` arrancaron y cargaron RomFS sin instalación + hot-swap OK)** |
| **E-17** | 2026-11-24 | `xci_loader.nro` (`src_xci_loader/app/nanojpeg.h` y `main.c`) | Aun cuando `ControlMount=0x0` leía el Control NCA en Prueba 13, la app no mostraba las carátulas JPEG reales (`icon_*.dat`) y caía al arte procedural | En `nanojpeg.h:429`, `njDecodeScan()` asignaba `g_nj.error = NJ_OK` (`0`) en lugar del centinela `NJ_FINISHED`, haciendo que el bucle `while (!g_nj.error)` siguiera leyendo hasta `0xFF 0xD9` (EOI) y devolviera `NJ_SYNTAX_ERR`/`NJ_UNSUPPORTED` en el 100 % de los JPEG; además faltaba `setInitialize()`/fallback de idioma NACP y límite `4 MB` en Control NCA | **Resuelto y validado en consola (Prueba 15: carátulas reales OK en v1 y v2)** |
| **E-18** | 2026-11-24 | `Loader` (`fs_code.cpp`), `ams_mitm` (USB/VGC), sysmódulo y apps `xci_loader` v1/v2 (Prueba 15) | Los `.xci` en microSD arrancan en v1 y v2, pero al lanzar un `.xci` por USB (`Super Mario Bros. Wonder`, SSD RTL9210 exFAT) aparece en el Menú Home con carátula real y al iniciar llega solo hasta `ns` `Logo` (`type=2`) sin que `Loader` abra ExeFS ni el juego abra RomFS; además `vgc_debug.log` se fragmentaba en la raíz y `/switch/...` | 1) En `fs_code.cpp`, si el juego de GameCard tenía actualización/parche registrado (`@SdCardContent://...`), `path` no coincidía con `@Gc...56474301:` y se saltaba la ruta VGC hacia `fsp-ldr` real; 2) `OpenVirtualNcaReader` y `cmd 606/610` no detectaban ni desempaquetaban TitleKeys (`.tik`) en XCI convertidos con `RightsId != 0`; 3) `VirtualGameCardStorage` reabría/caminaba el árbol exFAT/NTFS en cada apertura de NCA, la caché USB (`8×16 KB`) sufría thrashing y `BotSendScsiCommand`/`ScsiReadBlocks` no reintentaban `CHECK CONDITION` ni validaban `xfer_len == bytes`; 4) Doble escritura de `vgc_mounted.bin` (app + sysmódulo) durante hot-swap y `fopen` sin reintento en `vgc_debug.c` | **Corregido (`C-17`, compilado, empaquetado y desplegado en `F:\`, listo para Prueba 16 en consola)** |
| **E-19** | 2026-11-25 | `ams_mitm` (`fs.mitm`), `vgc_core`, `xci_loader_v2.nro`, `xci_loader.nro` y sysmódulo (Prueba 16 con 12 `.xci` USB) | 1) En `xci_loader_v2` se repetía 10 veces la carátula/nombre de *Super Mario Bros. Wonder*; 2) Al ejecutar juegos Super-XCI `(1G+1U)` (*Animal Crossing* `01006F8002326000` y *Super Mario 3D World* `010028600EBDA000`) el juego crasheaba al arrancar (`2168-0002 Data Abort` en `0x0`); 3) *Super Mario Party Jamboree* falló escribiendo `vgc_cmd.bin` y no actualizó Home; 4) *Super Smash Bros. Ultimate `(1G+1U+94D)`* tiene `198` archivos y `8,304 B` de string table en `secure` HFS0 (superando los límites `64`/`128` y `4 KB`/`8 KB`) | 1) Los 10 Super-XCI fusionados comparten `package_id = 0x66A9C5A9C0F45087` y la caché `covers/%016llX.vgcc` usaba solo `package_id`; 2) En Super-XCI `(1G+1U)`, `Loader` montaba el ExeFS del Patch NCA (`dist=0`), mientras `fs.mitm cmd 200` (`FindNcaInMountedXci`) devolvía el primer Program NCA (Base `v1.0.0`, `dist=1`) sin aplicar la capa BKTR del Patch (`CreateWithPatch`); 3) Escritura directa de `vgc_cmd.bin` sin temp+rename ni reintentos; 4) Límites fijos de `64`/`128` archivos HFS0 en `vgc_core` y `fsmitm_vgc` (además se verificó que el archivo 13 en `D:\games` era un update `.nsp` de Odyssey, ignorado correctamente) | **Resuelto y validado en consola (Prueba 17: 14/14 carátulas únicas, Smash `dlc=1(94)`, Animal Crossing ejecutado con `bktr=1` y 0 crash reports)** |
| **E-20** | 2026-11-25 | `libstratosphere` (`fs_code.cpp`, `fs_game_card.cpp`), `fs.mitm` (`fsmitm_vgc`, `fs_mitm_service`), sysmódulo `4200000000000562` y apps `xci_loader` v1/v2 (Prueba 17) | El 1.er montaje (*Animal Crossing*) funcionó y arrancó con `bktr=1`, pero al cambiar a un 2.º juego en caliente (*Mario Kart 8 Deluxe* y *Super Mario Party Jamboree*) en ocasiones no quedaba montado o no permitía iniciar; *Mario Kart 8 Deluxe* mostraba su icono en el Menú Home pero aparecía desmontado / no arrancaba | 1) **Handshake de expulsión roto en hot-swap:** el sysmódulo esperaba solo `400 ms` mientras el watcher de `fs.mitm` consultaba cada `200 ms`; 2) **Handle estático (`0x56474301`) e identidad colisionada** (`DeviceId`/`PackageId`); 3) **`GPIO 15` pulsado en mitad del montaje + `PollRealEvent()` activo**; 4) **`vgc_status.bin` sin escritura atómica** (`fopen("wb")` truncando `vgc_mounted.bin`); 5) **Coherencia `Loader` ↔ `fs.mitm` ante updates en SD** | **Validado parcialmente en Prueba 18 (`0` timeouts de `vgc_status.bin`, handles `0x56474301..03` y `DeviceId`/`PackageId` únicos OK); resto resuelto en E-21** |
| **E-21** | 2026-11-25 | `ams_mitm` (`fsmitm_vgc`, `fs_mitm_service`), `libstratosphere` (`fs_game_card`, `ncm_content_manager_impl`), sysmódulo `4200000000000562` y `xci_loader_v2.nro` (Prueba 18) | En Prueba 18 (`476` líneas, `0` crashes/fatals): 1) En los 2 hot-swaps (`L279`, `L424`) el sysmódulo agotaba los `2000 ms` esperando `ACK` de expulsión; 2) *Mario Kart 8 Deluxe `(1G+1U+1D)`* montaba `0x56474302` pero no arrancaba desde Home Menu; 3) En el 3.er montaje (*Jamboree*, `0x56474303`), el log se cortaba en `L476` tras abrir el 1.er CNMT; 4) Contención excesiva de E/S en SD y USB (`VgcOnUnhandledMitmCommand` abría `vgc_mounted.bin` en cada comando y `hbmenu` disparaba indexado USB de 12 NCAs) | 1) **Máquina de 2 estados de `ns` en `GameCardDetectionEvent`:** estando en estado `Inserted`, al recibir la señal `mounted=0`, `ns` **nunca** llama a `IsGameCardInserted` (`cmd 200`), sino que inactiva directamente `ncm` (`InactivateContentStorage(GameCard)` cerrando `OpenGameCardFileSystem`); el ACK de `C-21` solo se escribía en `cmd 200 -> false`, por lo que nunca se disparaba; además, `VirtualGameCardStorage::Read()` no invalidaba handles obsoletos y `GPIO 15` seguía despertando al driver físico Lotus; 2) **`FsMitmService::GetRightsId` (`cmd 606`)** solo buscaba `ContentType::Program`, fallando en el DLC `0100152000023001` (`PublicData`) y en Patch IDs (`...800`) de *Mario Kart 8 Deluxe `(1G+1U+1D)`* y reenviando la consulta al `fs` real sin cartucho físico; 3) **`VgcOnUnhandledMitmCommand`** hacía E/S SD en cada comando no manejado + `VgcLog()` retenía mutex hasta `50 ms` en hilos trabajadores IPC de `fs.mitm` | **Validado en Prueba 19 (ACK real de expulsión en `25–50 ms` OK, *Animal Crossing* y *MK8 base.xci* arrancan OK)** |
| **E-22** | 2026-11-25 | `ns` / `es` (tickets huérfanos en EmuMMC) + `ams_mitm` (Pruebas 19A–22) | Error **`2016-0375`** (`Module 16 = ns`, Desc `375`, `0x2EE10`) al iniciar *Mario Kart 8 Deluxe `(1G+1U+1D)`*, *SUPER MARIO ODYSSEY `(1G+1U)`* y *Mario Strikers `(1G+1U)`* | La traza selectiva `C-24` (Prueba 21) demostró que `es` conservaba **tickets huérfanos** de instalaciones NSP previas, haciendo que `ns` pidiera `OpenFile('/<RightsId>.tik') -> 0x202` sobre Super-XCI sin titlerights; al recrear una EmuMMC limpia (Prueba 22), **`2016-0375` desapareció al 100 %** y *Odyssey* + *Mario Strikers* arrancan y funcionan normalmente | **Resuelto y validado en consola (Prueba 22: 0 errores `2016-0375`, *Odyssey* y *Strikers* OK)** |
| **E-23** | 2026-11-25 | `libstratosphere` (`sf_cmif_domain_manager.cpp`), `ams_mitm` (`fs_mitm_service.cpp`) y `xci_loader_v2.nro` (`vgc_v2_data.c`) (Prueba 20) | 1) **Congelamiento silencioso de la consola** durante el montaje de *MK8* (`L230` en Prueba 20; mismo patrón en `L476` de Prueba 18); 2) **`XCI Loader v2` mostraba `v1.0.0`** en Super-XCI con parche | 1) Colisión de IDs bajos de dominio en `EntryManager::AllocateSpecificEntries()` entre `IFile`/`IDirectory` virtuales y objetos ancla del `fs` real; 2) `vgc_v2_data.c` degradaba `v4.0.0` a `v1.0.0` con NACP residual de `ns` y saltaba Control NCAs de parches | **Resuelto y validado en consola (Pruebas 21 y 22: 0 congelamientos, versiones Super-XCI OK)** |
| **E-24** | 2026-11-25 | `ams_mitm` (`fs_mitm_service.cpp`, `fsmitm_vgc.cpp`) (Prueba 22 en EmuMMC limpia) | *Mario Kart 8 Deluxe `(1G+1U+1D)`* (`0100152000022000`) ya supera `ns`, crea proceso (`TurboS.nss`) y monta RomFS `v4.0.0` (`bktr=1`), pero crashea con **`2168-0006` (`0xCA8`)** en `ContentsThread` → `nn::fs::QueryMountAddOnContentCacheSize` recibiendo FS **`2002-2520` (`0x13B002`, `GameCardAccessFailed`)** | Al montar un DLC (Add-On Content `0x0100152000023001`), `nn::fs` llama `fsp-srv cmd 202` (`OpenDataStorageByDataId`) con **`storage_id = 0` (`ncm::StorageId::None`)** para que `fs` resuelva la ruta vía `lr`; el handler de `fs.mitm` solo interceptaba `storage_id == StorageId::GameCard (2)`, dejando pasar `cmd 202` al `fs` real, que intentó leer `@GcS56474301://a3e030a3...nca` de la ranura física vacía | **Corregido en `C-25`, compilado, empaquetado y verificado bit a bit en `SD_card_root\` y `D:\` (listo para Prueba 23)** |
| **E-25** | 2026-11-26 | `XCI Loader NX.nro` (`src_xci_loader/app_v2/main.c`, `vgc_v2_data.c`, `vgc_v2_data.h`) | 1) Al terminar de montar un `.xci`, la app intentaba cerrarse y regresar al Menú Home simultáneamente, quedando en ocasiones sin terminar de cerrarse; 2) En archivos `.xci` / Super-XCI grandes, la app regresaba al Home antes de que Horizon OS terminara de montar el cartucho virtual | 1) `SLOT_ANIM_INSERT_HOLD` salía de `while (appletMainLoop())` e invocaba `appletRequestExitToSelf()` + `envSetNextLoad("", "")` junto con `HomeButtonShortPressing`, compitiendo entre suspensión al Home y cierre de proceso; 2) `vgcV2MountGame()` daba el montaje por completado apenas el sysmódulo escribía `vgc_status.bin` (`150 ms` tras `vgc_mounted.bin`), sin esperar a que `fs.mitm`, `ncm` (`NcmStorageId_GameCard`) y `ns` terminaran de indexar y montar el GameCard | **Corregido en `C-26`, compilado y sincronizado en `SD_card_root\` y `D:\` (pendiente de prueba en consola)** |
| **E-26** | 2026-11-26 | `ams_mitm` (`fsmitm_usb.cpp`, `fs_mitm_service.cpp`) + `XCI Loader NX.nro` (`vgc_v2_data.c`) | Al intentar mover un `.xci` de microSD a USB con `[Y] Mover`, la app se cerró con `2168-0002` (`Data Abort` en `0x68`) dentro de `mkdir("usb0:/games")` | `usb0:` solo estaba montado en `fs.mitm` como `IStorage` de solo lectura (cmd `206`), sin dispositivo POSIX registrado en `devoptab`; `mkdir()` de `newlib/libnx` no verifica `FindDevice() == -1` y desreferencia `devoptab_list[-1]` (`NULL + 0x68`) | **Resuelto en `C-27` (motor exFAT R/W + `IFileSystem` en `fs.mitm` y montaje `fsdevMountDevice("usb0")` en `XCI Loader NX`)** |
| **E-27** | 2026-11-26 | `CardsNX` (`XciManager.cpp`, `CardsActivity.cpp`) | Al pulsar `A` para montar un XCI en la página `XCI` de CardsNX, no aparecía el estado visual de carga sobre la carátula | `XciManager::mount()` retenía `m_mutex` durante todo `vgcV2MountGame()`, bloqueando al hilo principal de renderizado en `drawCardExtras()` → `m_xci.isMounted(g)` hasta terminar el montaje | **Resuelto en `C-30` (`m_mountedMutex` dedicado + `mount`/`unmount` fuera de `m_mutex`, recompilado y sincronizado en `SD_card_root\` y `D:\`)** |
| **E-28** | 2026-11-27 | Sysmódulo `4200000000000562` (`osd_banner.h`, `main.c`) + Ultrahand `2.5.4` | Tras `C-32`, `fsmitm_usb.cpp` y el sysmódulo detectaron correctamente `'NEXUS_USB'` (`exFAT`, `238.5 / 128.5 / 110.0 GB`, `seq=1..8` sin duplicados), pero ninguna notificación era visible en pantalla | Ultrahand `2.5.4` (`420000000007E51A`, `ovlmenu.ovl`) se ejecuta desde el arranque reteniendo permanentemente la capa `vi:m` superior (`Z = max_z`) en todos los `ViLayerStack`s (`0, 1, 2, 3, 4, 5, 6, 10`), impidiendo la visibilidad de una segunda capa gestionada `vi:m` del sysmódulo `4200000000000562` | **Resuelto en `C-33`: notificaciones USB y de arranque migradas al mismo motor nativo global de Ultrahand (`config/ultrahand/notifications/*.notify` + iconos `50×50` `.rgba`), con respaldo automático `vi:m`** |

---

## Registro Cronológico Detallado

### C-01 — Implementación Inicial del Subsistema XCI Loader (2026-11-23 ~11:45)
- **Cambios aplicados:**
  - Se redactó el plan inicial `PLAN_IMPLEMENTACION_XCI_LOADER.md`.
  - Se amplió `fsmitm_vgc.hpp/.cpp` y `fs_mitm_service.cpp` en `nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/` con la tabla completa de `IVgcDeviceOperator` (`200, 202, 203, 205, 206, 207, 208, 211, 212, 217, 218, 219, 220`), búsqueda HFS0 y redirección `@Gc*:/` → `@Sdcard:/atmosphere/vgc_cache/` en `OpenFileSystemWithIdObsolete` (8), `OpenFileSystemWithId` (10) y `OpenDataStorageByPath` (206).
  - Se creó el código fuente completo en `src_xci_loader/`:
    - `common/vgc_debug.h/.c`: archivo único de log `sdmc:/atmosphere/logs/vgc_debug.log`.
    - `common/vgc_core.h/.c`: parser XCI/HFS0 con soporte para `.xci` y splits `.xc0`/`.xc1`.
    - `sysmodule/main.c` y `osd_banner.h`: sysmódulo `4200000000000562` con banner OSD (`vi:m`) y control de `GPIO 15`.
    - `app/main.c`: aplicación Homebrew desplegada en `switch/xci_loader/xci_loader.nro` y `switch/vgc_menu.nro`.
- **Errores de compilación resueltos durante C-01:**
  - **E-01 (`make` en `ams_mitm`):** Fallo porque `uname` y `sed` no estaban en `PATH` en Windows PowerShell.  
    - **Solución:** Añadir `C:\Program Files\Git\usr\bin` a `$env:PATH` antes de ejecutar `make -j8`.
  - **E-02 (`build_package3.py`):** Fallo con `ModuleNotFoundError: No module named 'lz4'`.  
    - **Solución:** Script Python directo que inyecta `ams_mitm.kip` en el offset oficial (`0x1e3540`), actualiza el tamaño en el header FSS0 (`0x204`), actualiza la entrada PK31 `kip_meta` (`0x550`: Program ID, offset relativo, tamaño y SHA-256), rellena con `0xCC` hasta `0x400000` y verifica el SHA-256 incrustado.

---

### E-03 — Prueba 1 en Consola: Crash Fatal de `am` (`0100000000000023`) con `0x25A0B (2011-0301)` antes de la Pantalla de Bloqueo (2026-11-23 11:59)
- **Evidencia en logs (`F:\`):**
  - `F:\atmosphere\logs\vgc_debug.log` (11:59:57): confirmó que nuestro sysmódulo `4200000000000562` arrancó sin fallos, configuró `GPIO 15` en `INPUT`, creó `vgc_boot_ok.flag` y quedó esperando `qlaunch`.
  - `F:\atmosphere\fatal_reports\01795456798_0100000000000023.log` y `F:\atmosphere\crash_reports\01795456799_0100000000000023.log` (11:59:59):
    - Proceso: `am` (`Program ID: 0100000000000023`)
    - Firmware: `23.0.1 (Atmosphère 1.12.2-master-4e3f37038)`
    - Resultado: `0x25A0B (2011-0301)` = `sf::hipc::ResultSessionClosed`.
  - `F:\config\sys-patch\log.ini`: confirmó que `sys-patch v1.6.3.0-b962f75` parcheó correctamente `fs`, `ldr`, `es`, `ns` en FW `23.0.1` (`0.079 s`).
- **Causas raíz detectadas:**
  1. En `atmosphere/config/system_settings.ini`, la sección `[lm]` había quedado insertada en la línea 19 **en mitad** de `[atmosphere]`, dejando claves críticas (`power_menu_reboot_function`, `dmnt_*`, `enable_hbl_*`, `enable_dns_mitm`, `add_defaults_to_dns_hosts`) huérfanas bajo `[lm]`.
  2. Se había inyectado `ams_mitm.kip` (compilado sobre Atmosphère `1.12.2` oficial) dentro del `package3` base del repositorio StarDust (con tamaños distintos de `Loader`, `NCM`, `ProcessManager`, `sm` y un `fusee.bin` distinto de `110,528 B`).
  3. Habían quedado activos en `F:\atmosphere\contents\` y `exefs_patches\` un tema antiguo de `qlaunch` (`0100000000001000`), `MissionControl` antiguo (`010000000000bd00` con `boot2.flag` haciendo MITM a `btdrv`/`btm`), `SysFtp` y parches `bluetooth_patches`/`btm_patches`/`hid_patches`/`SaltyNX_Fixes` incompatibles con FW `23.0.1`.
- **Solución aplicada (2026-11-23 12:12–12:14):**
  1. Reescrito `system_settings.ini` con todas las claves de `[atmosphere]` agrupadas correctamente (`enable_am_debug_mode = u8!0x0`, `enable_log_manager = u8!0x0`) y `[lm]` al final (`enable_sd_card_logging = u8!0x0`) para mantener `vgc_debug.log` como único log.
  2. Reconstruido `atmosphere/package3` desde el `package3` oficial de `Atmosphère 1.12.2-master-4e3f37038` + `ams_mitm.kip` VGC, y actualizados `StarDust/payloads/fusee.bin` y `bootloader/payloads/fusee.bin` al `fusee.bin` oficial (`112,160 B`, `SHA256: 1ef8e019fcd6...`).
  3. Eliminados de `SD_card_root` y `F:\` el tema `0100000000001000`, `MissionControl`, sysmodules antiguos y `exefs_patches` heredados, manteniendo solo `4200000000000562`, `420000000000000B` (`sys-patch`) y `420000000007E51A` (`nx-ovlloader`).
- **Resultado:** El error fatal `2011-0301` desapareció por completo en las pruebas siguientes (`fatal_reports/` y `crash_reports/` vacíos).

---

### E-04 — Prueba 2 en Consola: Pantalla Negra tras Notificación de Ultrahand (2026-11-23 12:17)
- **Evidencia en logs (`F:\`):**
  - `fatal_reports/` y `crash_reports/` vacíos.
  - `F:\atmosphere\erpt_reports\69924d57-ed82-934f-54ab-a513ed854a41` (`12:17:06`): solo `2162-0004` (`AbortFlag: false`, `ElapsedTimeSincePowerOn: 0`, apagado forzado previo).
  - `F:\atmosphere\logs\vgc_debug.log` (`12:17:07`): sysmódulo inició y quedó esperando `qlaunch`; nunca registró el banner OSD.
  - `F:\config\ultrahand\config.ini` (`12:17:13`): tenía `[memory] custom_overlay_memory_MB=10` (reserva fija de `10 MB` en FW `23.0.1`), combinado con `INNER_HEAP_SIZE = 0x280000` (`2.5 MB`) en nuestro sysmódulo y una mezcla de `nx-ovlloader 2.0.2` con `ovlmenu.ovl` de StarDust.
- **Solución aplicada (2026-11-23 12:27–12:28):**
  1. Desactivado temporalmente Ultrahand eliminando `flags/boot2.flag` de `420000000007E51A` (en `SD_card_root` y `F:\`) y eliminada la directiva `custom_overlay_memory_MB=10` de `F:\config\ultrahand\config.ini`.
  2. Reducido el consumo de RAM del sysmódulo `4200000000000562`: `INNER_HEAP_SIZE` bajado de `0x280000` (`2.5 MB`) a `0xE0000` (`896 KB`), `__nx_nv_transfermem_size` de `0x80000` a `0x40000` (`256 KB`) y banner OSD ajustado a `480x64` (ahorro neto de `1.6 MB` en `pool_partition = 2`).
  3. Añadidas trazas de diagnóstico en `vgc_debug.log` para imprimir `pmdmnt_rc` y el `PID` detectado de `qlaunch`.

---

### E-05 — Prueba 3 en Consola: Pantalla Negra Permanente sin Ultrahand — Bug Crítico `hosversionGet() == 0` en `pmdmntGetProcessId` (2026-11-23 12:30 / Diagnosticado 20:54)
- **Evidencia en logs (`F:\atmosphere\logs\vgc_debug.log`, `12:30:11`):**
  ```text
  [VGC-LOG][181638984] [BOOT][SYSMODULE] Iniciando sysmodulo XCI Loader (Title ID 4200000000000562, Heap=896KB, pmdmnt_rc=0x00000000)...
  [VGC-LOG][181896265] [BOOT][HARDWARE] GPIO 15 en modo INPUT (Ranura vacia inicial, sin senal de insercion).
  [VGC-LOG][182230121] [BOOT][OK] SYSMODULO XCI LOADER OK - Servicio cargado correctamente al arranque.
  [VGC-LOG][182358038] [BOOT][OSD] Esperando a que el Menu Home (qlaunch) este activo para mostrar confirmacion visual...
  [VGC-LOG][182488049] [BOOT][OSD] Menu Home (qlaunch) detectado activo (PID=72057594037932032). Esperando 3s para mostrar banner...
  ```
- **Causa raíz confirmada por desensamblado de `vgc_sysmodule.elf` (`aarch64-none-elf-objdump`):**
  ```asm
  54c4:  bl    7e20 <hosversionGet>
  54c8:  mov   w2, #0x4ffff        // HOS 4.255.255
  54d0:  cmp   w0, w2
  54d8:  cset  w3, ls              // hosversionGet() == 0 <= 0x4ffff -> w3 = 1
  54e0:  add   w3, w3, #0x2        // cmd_id = 3 (HookToCreateProcess en HOS 5.0.0+)
  ```
  - Al sobrescribir `__appInit()` en el sysmódulo sin llamar a `setsysInitialize()` → `setsysGetFirmwareVersion(&fw)` → `hosversionSet(...)`, `hosversionGet()` devolvió `0`.
  - `libnx` asumió HOS `< 5.0.0` y envió el comando IPC **`3`** (`HookToCreateProcess(0x0100000000001000)`) en lugar del comando **`2`** (`GetProcessId`).
  - `ProcessManager` instaló un *debug hook* de creación sobre `qlaunch`, **suspendiendo `qlaunch` indefinidamente al lanzarse** (pantalla negra sin crash report). Además, `viInitialize` y `nvdrv` tampoco recibían la versión correcta de HOS.
- **Solución aplicada (2026-11-23 20:58–21:01):**
  - En `src_xci_loader/sysmodule/main.c`:
    - Añadida inicialización de versión real de Horizon OS en `__appInit()` mediante `setsysInitialize()` → `setsysGetFirmwareVersion(&fw)` → `hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro))` → `setsysExit()` (símbolos verificados con `aarch64-none-elf-nm`).
    - Registrada la versión real de HOS (`HOS=%u.%u.%u`) y `setsys_rc` en `vgc_debug.log`.
    - Guardia en `isQlaunchRunning()`: solo llama a `pmdmntGetProcessId()` si `hosversionAtLeast(5, 0, 0)` y valida `pid != 0 && pid < 0x100000ULL`.

---

### E-06 — Correcciones de Auditoría Técnica (`PLAN_IMPLEMENTACION_XCI_LOADER_CORREGIDO.md`) (2026-11-23 20:58–21:01)
- **Problemas detectados y corregidos:**
  1. **Layout de cabecera XCI (`vgc_core.h`, `vgc_core.c`):**
     - `valid_data_end_block` en `0x118` corregido de `uint64_t` (8 B) a `uint32_t` (4 B) + `uint32_t reserved_or_t2` (`0x11C..0x11F`).
     - Tabla de códigos `RomSize` (`0x10D`) corregida a `0xFA=1GB, 0xF8=2GB, 0xF0=4GB, 0xE0=8GB, 0xE1=16GB, 0xE2=32GB` (verificada contra `Harvest Moon Home Sweet Home Special Edition.xci`: `0xF8 = 2 GB`, `HFS0` en `0xF000`, `4` particiones).
     - Validación estricta de límites y desbordamientos en `root_hfs0_offset`, `string_table_offset`, particiones/archivos HFS0 y segmentos FAT32 `.xc0/.xc1`, usando `fseeko`/`ftello` de 64 bits.
     - Separación entre `package_id` (8 B) y detección de `.cnmt.nca`.
  2. **Logger unificado (`vgc_debug.c`):** Añadida rotación automática al alcanzar `2 MB` (`vgc_debug.log` → `vgc_debug.log.1`).
  3. **Aplicación Homebrew (`app/main.c` v2.1.0):** Escaneo acotado a `sdmc:/games` y `sdmc:/xci`, despliegue de estado real (`XCI_VALID` / `INVALIDO`, `RomSize`, `PkgID`, particiones, NCAs, `CNMT`) y bloqueo de montaje sobre archivos inválidos.
  4. **Seguridad en `fs.mitm` (`fs_mitm_service.cpp`, `fsmitm_vgc.cpp`):**
     - `OpenDataStorageByPath` (cmd `206`) y `OpenDataStorageByPathForBatchRead` (cmd `213`) corregidos para devolver siempre `sm::mitm::ResultShouldForwardToSession()` en rutas no-`@Gc` (en vez de `R_SUCCEED()` con `out` nulo).
     - `GetGameCardDeviceId` (cmd `218`) y `GetGameCardDeviceIdForProdCard` (cmd `212`) corregidos para leer exactamente **8 bytes** de `PackageId` (`0x110..0x117`), no 16 bytes.
- **Binarios compilados y desplegados en `SD_card_root` y `F:\` (hashes verificados):**
  - `atmosphere/package3` (`8,388,608 B`, `SHA256: 49df59a0d4ebe070...`)
  - `atmosphere/kips/ams_mitm.kip` (`455,636 B`, `SHA256: ca2dc537b20aa3fa...`)
  - `atmosphere/contents/4200000000000562/exefs.nsp` (`116,204 B`, `SHA256: 933e489601944555...`)
  - `switch/xci_loader/xci_loader.nro` y `switch/vgc_menu.nro` (`254,008 B`, `SHA256: ed3e1b875567e9c9...`)
- **Estado:** Validado en Prueba 4 (arranque limpio y OSD confirmado).

---

### E-07 y C-02 — Prueba 4 en Consola: Arranque + OSD OK, Fallo `err=-6` en XCI Trimeados y Sistema de Envío de Logs en Tiempo Real por Wi-Fi (2026-11-23 21:19–21:28)
- **Evidencia en logs (`F:\atmosphere\logs\vgc_debug.log`, `21:19:03`):**
  - Arranque limpio 100% verificado en hardware real (`fatal_reports/` y `crash_reports/` vacíos):
    - `HOS=23.0.1`, `setsys_rc=0x00000000`, `pmdmnt_rc=0x00000000`
    - `Menu Home (qlaunch) detectado activo (PID=132)`
    - `Banner en pantalla activo: 'SYSMODULO XCI LOADER OK'` en el **intento 1**
    - `Aplicacion StarDust XCI Loader iniciada por el usuario` (`2 archivos XCI encontrados`)
  - Error al intentar montar (`[XCI-APP][WARN]`):
    - `Montaje cancelado: el XCI seleccionado no supero la validacion HFS0 (err=-6).` (`VGC_ERR_OUT_OF_BOUNDS`).
- **Causa raíz de E-07:**
  - Al inspeccionar ambos archivos en `F:\games\`, se comprobó que son XCI **trimeados** al límite exacto `(ValidDataEndAddress + 1) * 0x200`:
    - `Chicken Run Eggstraction.xci`: tamaño físico `0x6149AA00`, los 4 NCAs internos terminan exactamente en `0x6149AA00`, pero la entrada `secure` del HFS0 raíz declara fin en `0x6149AC00` (`+0x200 B` de relleno final).
    - `Harvest Moon Home Sweet Home Special Edition.xci`: tamaño físico `0x57EB5600`, los 4 NCAs internos terminan exactamente en `0x57EB5600`, pero `secure` declara fin en `0x57EB5800` (`+0x200 B` de relleno final).
- **Solución aplicada (E-07 + C-02):**
  1. **Soporte para XCI trimeados (`src_xci_loader/common/vgc_core.c` y `fsmitm_vgc.cpp`):**
     - En `vgcOpen()` (`vgc_core.c`): si una partición inicia dentro del archivo y su `data_size` excede el tamaño físico en `<= 1 MB` de relleno final recortado, se recorta `part_size` a `total_xci_size - part_start` manteniendo estricta la validación de cada archivo NCA dentro del HFS0 interno.
     - En `VirtualGameCardStorage::Read()` (`fsmitm_vgc.cpp`): si una lectura toca el relleno final recortado más allá del EOF físico, se rellenan los bytes faltantes con ceros (`0x00`) en lugar de abortar con `ResultUnexpectedInLocalFileSystemA()`.
  2. **Sistema de envío de logs en tiempo real por Wi-Fi (C-02):**
     - **Servidor Python en segundo plano en la PC (`tools/vgc_log_server.py`):** escucha en `0.0.0.0:5620` (UDP + TCP), escribe inmediatamente cada línea recibida en `logs_live/switch_vgc_live.log`, verificado con prueba UDP sobre `192.168.1.18:5620` y confirmado permitido en Firewall (`python.exe`, perfil `Public` de Wi-Fi).
     - **Cliente Wi-Fi en el sysmódulo (`src_xci_loader/sysmodule/net_logger.h` + `main.c`):** una vez arrancado `qlaunch` y cerrado el banner OSD, detecta la IP Wi-Fi mediante `nifmGetCurrentIpAddress()`, inicializa `socketInitialize` con configuración mínima (`~32 KB` en `bsd:u`), lee `sdmc:/atmosphere/config/vgc_netlog.ini` (`host=192.168.1.18`, `port=5620`) y retransmite por UDP en tiempo real todo el contenido de `sdmc:/atmosphere/logs/vgc_debug.log` (incluyendo logs previos de arranque, `[XCI-APP]` y `[mitm]`).
- **Binarios compilados y desplegados en `SD_card_root` y `F:\` (hashes verificados):**
  - `atmosphere/package3` (`8,388,608 B`, `SHA256: 8384a22a6536faa3...`)
  - `atmosphere/kips/ams_mitm.kip` (`455,644 B`, `SHA256: d752523e9dfa580d...`)
  - `atmosphere/contents/4200000000000562/exefs.nsp` (`125,503 B`, `SHA256: 256862e3e6d82bba...`)
  - `atmosphere/config/vgc_netlog.ini` (`245 B`, `SHA256: a3e7eeca322573ad...`)
  - `switch/xci_loader/xci_loader.nro` y `switch/vgc_menu.nro` (`254,008 B`, `SHA256: 2c77ea8202845e4f...`)
- **Estado:** Servidor receptor en vivo ejecutándose en `192.168.1.18:5620`; listo para Prueba 5 (montaje de XCI trimeado + recepción de logs en tiempo real por Wi-Fi).

---

### C-03 — Eliminación de Entrada Duplicada en Homebrew Menu (`vgc_menu.nro`) (2026-11-23 21:29)
- **Síntoma:** La aplicación **StarDust XCI Loader** aparecía dos veces en el Homebrew Menu (`hbmenu`).
- **Causa raíz:** El mismo binario `.nro` (con el mismo título NACP `"StarDust XCI Loader"`) estaba desplegado en dos rutas escaneadas por `hbmenu`: `switch/xci_loader/xci_loader.nro` y la copia heredada `switch/vgc_menu.nro`.
- **Solución aplicada:** Se eliminó `switch/vgc_menu.nro` en `SD_card_root` y en `F:\`, dejando únicamente la ruta estándar `switch/xci_loader/xci_loader.nro`.
- **Estado:** Resuelto.

---

### E-08 y C-04 — Prueba 5 en Vivo por Wi-Fi: Intercepción Permanente de `OpenDeviceOperator` (cmd 400), Notificador Virtual `cmd 501` y Regreso Automático al Menú Home (2026-11-23 21:32–21:39)
- **Evidencia en vivo (`logs_live/switch_vgc_live.log`, recibida desde `192.168.1.24` → `192.168.1.18:5620`):**
  - El envío en tiempo real por Wi-Fi funcionó correctamente al primer intento.
  - Tanto `Harvest Moon Home Sweet Home Special Edition.xci` como `Chicken Run Eggstraction.xci` superaron la validación HFS0 (E-07 resuelto), pre-cachearon 3 NCAs en `vgc_cache`, conmutaron `GPIO 15` a `LOW` y mostraron el banner OSD `CARTUCHO XCI MONTADO OK`.
  - Sin embargo, no apareció ninguna traza `[mitm]` de `fs.mitm` porque `ns` ya había abierto `IDeviceOperator` al arrancar antes de existir `vgc_mounted.bin`, y esperaba el evento de `OpenGameCardDetectionEventNotifier` (`cmd 501`).
- **Solución aplicada:**
  1. **`fs.mitm` (`fs_shim.h/.c`, `fs_mitm_service.hpp/.cpp`, `fsmitm_vgc.hpp/.cpp`):**
     - `OpenDeviceOperator` (`cmd 400`) ahora envuelve siempre a `Ns` y `Ncm` desde el arranque (reenviando todo de forma transparente al `fs` real mientras no exista `vgc_mounted.bin`).
     - Añadido `OpenGameCardDetectionEventNotifier` (`cmd 501`) con `VirtualGameCardEventNotifier`: crea un `os::SystemEvent` interproceso compartido con un hilo vigilante de `8 KB` (`ams.mitm.vgc_ev`) que detecta cambios en `vgc_mounted.bin` cada `200 ms` (y reenvía también eventos físicos reales) para despertar inmediatamente a `ns`/`ncm` en cualquier revisión de placa (incluida Mariko V2).
  2. **Aplicación Homebrew (`src_xci_loader/app/main.c` v2.3.0):**
     - Tras confirmar el montaje al pulsar **`[A]`**, espera `400 ms`, llama a `envSetExitFuncPtr(NULL)` y sale del proceso de `hbl`/Album para regresar automáticamente al **Menú Home (`qlaunch`)**.
- **Binarios compilados y sincronizados en `SD_card_root` y `F:\` (hashes verificados):**
  - `atmosphere/package3` (`8,388,608 B`, `SHA256: 8ddb208472b49d94...`)
  - `atmosphere/kips/ams_mitm.kip` (`458,196 B`, `SHA256: 9d900a5a63afe3dc...`)
  - `switch/xci_loader/xci_loader.nro` (`254,008 B`, `SHA256: d55b2755c57121de...`)
- **Estado:** Validado en Prueba 6 (`VirtualGameCardEventNotifier` despertó inmediatamente a `ns` y el regreso al Menú Home funcionó automáticamente).

---

### E-09 — Prueba 6 en Vivo por Wi-Fi: `ncm` Bypasseaba `fs.mitm` (`IsMitmDisallowed`) y Comandos Faltantes (`610`, `618`, `1007`, `1008`) (2026-11-23 21:43–22:02)
- **Evidencia en vivo (`logs_live/switch_vgc_live.log`, `21:43:37–21:43:42` desde `192.168.1.24`):**
  ```text
  [mitm] GameCardDetectionEventNotifier: cambio detectado (mounted=1, xci='sdmc:/games/Harvest Moon Home Sweet Home Special Edition.xci') -> senalizando ns/ncm
  [mitm] fsp-srv 400 OpenDeviceOperator (cliente program_id=0x010000000000001F) -> VirtualDeviceOperator
  [mitm] IDeviceOperator 200 IsGameCardInserted -> true
  [mitm] IDeviceOperator 202 GetGameCardHandle -> 0x56474301
  [mitm] IDeviceOperator 203 GetGameCardUpdatePartitionInfo(handle=0x56474301)
  [mitm] IDeviceOperator 200 IsGameCardInserted -> true  (x7 en bucle de reintentos de ~1s)
  ```
  - `ns` (`0x010000000000001F`) despertó instantáneamente y obtuvo el handle virtual `0x56474301`, pero tras `203 GetGameCardUpdatePartitionInfo` cayó en un bucle de reintentos sin llegar a `OpenGameCardFileSystem` (`cmd 31`), y **`ncm` (`0x0100000000000002`) nunca apareció en `[mitm]`**.
- **Causas raíz detectadas en `atmosfork`:**
  1. **`sm` bloqueaba MITM para `ncm` (`stratosphere/sm/source/impl/sm_service_manager.cpp`):** `IsMitmDisallowed()` incluía `ncm::SystemProgramId::Ncm` (para evitar deadlock al arranque entre `ams_mitm` → `ncm::Initialize()` y `ncm` → `fsp-srv`). Además, `ncm` (`ncm_main.cpp:169`) cachea su sesión global `fsp-srv` en el arranque temprano antes de existir `fs.mitm`. Al activar `StorageId::GameCard` (`ncm_content_manager_impl.cpp:353`), `ncm` consultaba directamente al `fs` real (ranura física vacía) devolviendo `ResultGameCardCardNotInserted` a `ns`.
  2. **Comandos `fsp-srv` de GameCard no interceptados en `fs.mitm`:** `1007 RegisterUpdatePartition`, `1008 OpenRegisteredUpdatePartition`, `610 GetRightsIdAndKeyGenerationByPath`, `618 GetProgramId` y `213 OpenDataStorageByPathForBatchRead` (rutas `@Gc*`) pasaban al `fs` real sin redirección.
  3. **Ancla de `DomainObjectId` para `ncm` en `OpenGameCardFileSystem`/`OpenGameCardStorage`:** si un cliente como `ncm` no tiene permiso de `OpenSdCardFileSystem`, faltaba el respaldo con `fsOpenDeviceOperatorFwd` para garantizar siempre un `DomainObjectId` válido.
- **Solución aplicada:**
  1. **`sm.kip` (`stratosphere/sm/source/impl/sm_service_manager.cpp`):** En `GetServiceHandleImpl`, si `mitm_info != nullptr` y el servicio es `"fsp-srv"`, permite MITM únicamente al proceso inicial dueño de `"ncm"` (`GetServiceInfo("ncm")->owner_process_id == process_id`). Cero riesgo de deadlock al arranque porque en boot ni `"ncm"` ni `fs.mitm` están registrados aún.
  2. **`libstratosphere` + `ncm.kip` (`fs_game_card.hpp/.cpp`, `ncm_content_manager_impl.cpp`, `ncm_read_only_content_storage_impl.cpp`):** Añadidas funciones `GetGameCardHandleViaFreshFsp`, `MountGameCardPartitionViaFreshFsp`, `GetRightsIdViaFreshFsp` y `GetProgramIdViaFreshFsp` que abren de forma diferida (solo al montar GameCard en tiempo de ejecución) una sesión `"fsp-srv"` fresca enrutada por `sm` hacia `fs.mitm`.
  3. **`ams_mitm.kip` (`fs_mitm_service.hpp/.cpp`, `fsmitm_vgc.hpp/.cpp`, `fs_shim.h/.c`):**
     - Interceptados `610 GetRightsIdAndKeyGenerationByPath` (ABI verificado por desensamblado de `libnx`: `u8 key_gen` en `+0`, `AlignedRightsId` en `+8`), `618 GetProgramId`, `1007 RegisterUpdatePartition`, `1008 OpenRegisteredUpdatePartition` y `213 OpenDataStorageByPathForBatchRead` (con soporte de extracción de cabecera `0x4000 B` `.hdr` para NCAs grandes `> 32 MB`).
     - Añadido respaldo `fsOpenDeviceOperatorFwd` como ancla de `DomainObjectId` en `cmd 30` y `cmd 31`.
  4. **Reempaquetado limpio con verificación total (`tools/repack_package3_vgc.py`):** Partiendo del `package3` oficial `1.12.2-master-4e3f37038`, se actualizaron los 8 headers FSS0 (`0x40..`) y las 8 entradas `kip_meta` (`0x400..`) con verificación estricta SHA-256.
- **Binarios compilados y sincronizados en `SD_card_root` y `F:\` (hashes verificados):**
  - `ncm.kip` (`176,760 B`, `SHA256: 372d8c32785bc6a2e13d4f6cf7be0dd00f56d41ce51eacb0d208ce8db2f9ead2`)
  - `sm.kip` (`32,124 B`, `SHA256: 16970ed3d9c85a12deb02181e914e60671cd231ed33afbc73ad0bdb684fc98a9`)
  - `ams_mitm.kip` (`460,916 B`, `SHA256: 1289493aa45eea5c5293722026a914457359772ecab6ef14db190656a3bfddc4`)
  - `atmosphere/package3` (`8,388,608 B`, `SHA256: 3a3068b67d8c9af57837907330b78508a93f598cd7a9d6b150067fa59bd0f75f`) — verificado idéntico en `SD_card_root\atmosphere\package3` y `F:\atmosphere\package3`.
- **Estado:** Validado arranque limpio en Prueba 7 sin deadlock; `ns` siguió deteniéndose tras `203` sin mostrar todavía llamadas de `ncm` (continuado en `C-05`).

---

### C-05 — Prueba 7 en Vivo, Comandos `221/222` (FW 17–23), Corrección en `sm` y Trazador `[mitm][TRACE]` (2026-11-23 22:04–22:11)
- **Evidencia de Prueba 7 (`logs_live/switch_vgc_live.log`, `22:04:15–22:04:46`):**
  - Arranque 100% limpio con `sm.kip` + `ncm.kip` + `ams_mitm.kip` modificados (`SYSMODULO XCI LOADER OK`, `NETLOG` activo, cero fatal/crash).
  - Tras montar `Harvest Moon`, `ns` llamó `200 -> 202 -> 203 -> 200 -> 200` sin llamadas de `ncm` registradas aún.
- **Cambios aplicados:**
  1. **`sm.kip` (`stratosphere/sm/source/impl/sm_service_manager.cpp`):** corregido `GetServiceHandleImpl` para aplicar `is_runtime_ncm_fsp` también cuando `GetProcessInfo(process_id) != nullptr` (por si `ncm` ya tiene entrada en `g_process_list`).
  2. **`ams_mitm.kip` (`fsmitm_vgc.hpp/.cpp`, `fsmitm_module.cpp`):**
     - Añadidos comandos `IDeviceOperator` de FW `17.0.0+`/`18.0.0+`: `221 GetGameCardAsicCertificate` y `222 GetGameCardCardHeader` (lee los `0x200` B de cabecera real del XCI en `0x100`).
     - Log de sesiones `fsp-srv` aceptadas para `ns` y `ncm`.
  3. **Trazador de comandos no interceptados (`sf_cmif_service_dispatch.cpp` + `fsmitm_vgc.cpp`):** gancho débil `VgcOnUnhandledMitmCommand()` que registra `[mitm][TRACE] <IDeviceOperator|fsp-srv> UNHANDLED cmd_id=<N>` cuando hay un XCI montado, para ver con exactitud qué comando de FW `23.0.1` envía `ns`/`ncm` tras `203`.
- **Binarios compilados y sincronizados en `SD_card_root` y `F:\` (hashes verificados):**
  - `ncm.kip` (`176,760 B`, `SHA256: e76e5d87ec44b535b7902a4f3b16c0e6507f4c496e5055d5e46afd6cb599c030`)
  - `sm.kip` (`32,128 B`, `SHA256: f1fee0ee788fe5031d2aa93a852a6aedcc182596764624998b151a671576407d`)
  - `ams_mitm.kip` (`461,496 B`, `SHA256: 8cd949d77198d0b668179136d86c9f920aac20dd2e2bc07ce614a1af5ade0913`)
  - `atmosphere/package3` (`8,388,608 B`, `SHA256: 75ce31fadeceb5faffe9e77dd6f42a2daa8c44cfde8a5e522e32a874073444a7`) — verificado idéntico en `SD_card_root\atmosphere\package3` y `F:\atmosphere\package3`.
- **Copia de seguridad funcional conservada (`backups/working_23.0.1_vgc/`):** `package3` (`SHA256: 75ce31fadeceb5fa...`), `system_settings.ini` (`7b287635f54d0abd...`), `vgc_netlog.ini` (`a3e7eeca322573ad...`), `vgc_sysmodule_exefs.nsp` (`256862e3e6d82bba...`) y `xci_loader.nro` (`d55b2755c57121de...`).
- **Resultados de Prueba 8 en consola real (`logs_live/switch_vgc_live.log`, `22:16:29–22:16:45`, sin cambios de código):**
  - Arranque limpio, OSD `SYSMODULO XCI LOADER OK`, montaje de `Harvest Moon`, `GPIO 15 LOW`, regreso automático al Menú Home.
  - Secuencia exacta en `[mitm]`: `ns` (`0x010000000000001F`) ejecutó `200 IsGameCardInserted -> true`, `202 GetGameCardHandle -> 0x56474301`, `203 GetGameCardUpdatePartitionInfo(handle=0x56474301)`, seguido inmediatamente de `200 IsGameCardInserted -> true` repetido en bucle (~1 s).
  - **Hallazgos concluyentes de la Prueba 8 (verificados además por desensamblado de `ams_mitm.elf`, `ncm.elf` y `sm.elf`):**
    1. **Cero líneas `[mitm][TRACE]`:** `VgcOnUnhandledMitmCommand` está enlazado y activo en `ams_mitm.elf` (`0x75c7c -> 0x38e90`), lo que prueba que `ns` **no invocó ningún otro comando de `fsp-srv` ni de `IDeviceOperator`** (ni `30`, `31`, `205`, `221`, `222`, `225`, `226`, `610`, `618`, `1007`, `1008`) después de `203`.
    2. **Cero sesiones `fsp-srv` abiertas por `ncm` (`0x0100000000000002`):** aunque `sm.elf` y `ncm.elf` contienen el código verificado (`is_runtime_ncm_fsp` y `EnsureFreshFspService`), nunca se aceptó una sesión de `ncm` en `fs.mitm`.
    3. Por eliminación matemática, el bloqueo inmediatamente después de `203` ocurre en uno de exactamente dos puntos fuera de la sesión `fsp-srv` de `ns`:
       - **(A)** `ns` rechaza el valor devuelto por `203 GetGameCardUpdatePartitionInfo` (`cup_version = 0`) o delega el paso siguiente a otro servicio del sistema que abrió `fsp-srv` antes de `qlaunch` sin pasar por `fs.mitm` (p. ej. `nim` `0100000000000025` o `es` `0100000000000033`); o
       - **(B)** `ns` sí llamó a `ncm::ActivateContentStorage(GameCard)` pero `EnsureFreshFspService()` devolvió error antes de conectar con `fs.mitm` y cayó en el fallback silencioso `GetGameCardHandle(out)` hacia el `fs` real.
- **Estado:** Confirmado aviso en pantalla *"No se ha podido leer la tarjeta de juego. Extráela y vuelve a insertarla."* y bucle continuo `200 IsGameCardInserted` (251 líneas en `F:\atmosphere\logs\vgc_debug.log`); continuado en `E-10 / C-06`.

---

### E-10 y C-06 — Corrección de Crash `PC=0x0` en `xci_loader.nro` + Telemetría Quirúrgica en `ncm.kip` y `fs.mitm` (2026-11-23 22:28–22:35)
- **Evidencia en `F:\` tras Prueba 8:**
  - `F:\atmosphere\crash_reports\01795493830_050000baddad0000.log` (`Result: 0x2A8 (2168-0001)`, `hbloader`, `Instruction Abort`, `PC=0x0`, `LR=xci_loader+0xabfc`): causado por `envSetExitFuncPtr(NULL)` al cerrar `xci_loader.nro`.
  - `F:\atmosphere\logs\vgc_debug.log` (251 líneas) + reporte visual del usuario (*"No se ha podido leer la tarjeta de juego. Extráela y vuelve a insertarla."*): confirma que `ns` detectó la inserción, ejecutó `200 / 202 / 203`, falló inmediatamente después y quedó sondeando `200 IsGameCardInserted` esperando extracción.
- **Cambios aplicados (sin interceptores especulativos):**
  1. **`src_xci_loader/app/main.c`:** reemplazado `envSetExitFuncPtr(NULL)` por `svcExitProcess()` para volver limpiamente al Menú Home sin generar crash reports.
  2. **Telemetría en `ncm.kip` (`libstratosphere/source/fs/fs_game_card.cpp`):** registro `[ncm][DIAG]` de códigos `rc` en `EnsureFreshFspService` (`sm_rc`, `dom_rc`, `scp_rc`) y `GetGameCardHandleViaFreshFsp` (`cmd400`, `cmd202`, fallback).
  3. **Telemetría en `ams_mitm.kip` (`fs_mitm_service.hpp/.cpp`, `fsmitm_vgc.hpp/.cpp`):**
     - Registro en RAM de todos los `program_id` consultados en `FsMitmService::ShouldMitm` y volcado `[mitm][DIAG]` al dispararse el montaje.
     - Avisos `[mitm][WARN]` si `cmd 30`, `31`, `203` o `205` reciben un `handle != 0x56474301`.
- **Binarios compilados y sincronizados en `SD_card_root` y `F:\` (hashes verificados):**
  - `ncm.kip` (`211,020 B`, `SHA256: 841f7ddb595091842a77f4767597c31ec41d3d73912d659ead9140b5848eb574`)
  - `ams_mitm.kip` (`461,992 B`, `SHA256: 0e5716aa36d0f8924d7f1432dc711fa44ba17ab787a483682afdc04a65a4683b`)
  - `atmosphere/package3` (`8,388,608 B`, `SHA256: 0566416aeb7d50915e6d883e23b6ab265b1a3da07964f0536b11bc5ca7c43421`)
  - `switch/xci_loader/xci_loader.nro` (`SHA256: 3701cc77f6572d59f17671efebe1d257168403b11287b6e45ee2909eddfe8248`)
- **Estado:** Verificado idéntico en `SD_card_root` y `F:\`; listo para **Prueba 9** con monitor Wi-Fi activo.

---

### E-11 y C-07 — Hallazgo de Prueba 9 (`atmosphere/kips/ams_mitm.kip` Obsoleto Anulando `package3`) + Mutex/Reintento en Logs (2026-11-23 22:40–22:46)
- **Evidencia real en microSD `F:\` tras Prueba 9 (`22:38–22:39`):**
  1. **`E-10` 100% verificado resuelto en hardware:** `F:\atmosphere\crash_reports\` no registró ningún crash report nuevo a las `22:38–22:39` (el último sigue siendo el de las `22:17:11` de la Prueba 8). `svcExitProcess()` devuelve limpiamente al Menú Home sin crash de `hbloader`.
  2. **Causa raíz de la ausencia total de `[mitm][DIAG]`, `[mitm][TRACE]` y sesiones de `ncm` en Pruebas 7, 8 y 9 (`E-11`):**
     - `F:\atmosphere\logs\vgc_debug.log` completo (48 líneas) contenía las mismas trazas antiguas de Prueba 6 sin ninguna línea `[mitm][DIAG]`, `Sesion fsp-srv aceptada` ni `[mitm][TRACE]`.
     - Al auditar `F:\atmosphere\`, se encontró el archivo suelto **`F:\atmosphere\kips\ams_mitm.kip`** (`458,196 B`, `SHA256: 9d900a5a63afe3dc72bd4e7bd3f9e003e68de404ad5994b33ec18119594bf914`, timestamp **`21:38:34`**) replicado también en `SD_card_root\atmosphere\kips\ams_mitm.kip`.
     - En Atmosphère, `fusee.bin` carga cualquier `.kip` presente en `sdmc:/atmosphere/kips/` **por encima** del KIP incrustado en `package3`. Como consecuencia, **ninguno de los cambios compilados en `ams_mitm.kip` desde Prueba 7** (`Ncm` en `ShouldMitmProgramId`, `OpenDeviceOperator`/`OpenGameCardDetectionEventNotifier` para `Ncm`, `IDeviceOperator 217..222`, `fsp-srv 610/618/1007/1008`, ancla `fsOpenDeviceOperatorFwd`, `DumpShouldMitmQueries`, `VgcOnUnhandledMitmCommand`) se llegó a ejecutar realmente en la consola.
  3. **Contención en `vgc_debug.log`:** `VgcLog` (`fsmitm_vgc.cpp`) y `NcmDiagLog` (`fs_game_card.cpp`) abrían `/atmosphere/logs/vgc_debug.log` con `FsOpenMode_Write | FsOpenMode_Append` sin mutex ni reintento; cuando coincidían con el sysmódulo o con hilos concurrentes de `ams_mitm`, Horizon OS devolvía `ResultTargetLocked` y se descartaban líneas como `GameCardDetectionEventNotifier: cambio detectado`.
- **Solución aplicada (`C-07`):**
  1. **`stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp` (`VgcLog`):** añadido `os::SdkMutex g_vgc_log_lock` y bucle de reintento (`10 × 5 ms`) al abrir `/atmosphere/logs/vgc_debug.log`.
  2. **`libraries/libstratosphere/source/fs/fs_game_card.cpp` (`NcmDiagLog`):** añadido bucle de reintento (`10 × 5 ms`) al abrir `/atmosphere/logs/vgc_debug.log`.
  3. **`tools/repack_package3_vgc.py`:** añadido paso automático `[CLEAN]` que elimina cualquier override obsoleto `atmosphere/kips/{ams_mitm,ncm,sm}.kip` tanto en `SD_card_root` como en `F:\` cada vez que se reempaqueta `package3`.
  4. Eliminados `SD_card_root\atmosphere\kips\ams_mitm.kip` y `F:\atmosphere\kips\ams_mitm.kip` (`F:\atmosphere\kips` verificado vacío) y limpiados `vgc_mounted.bin`, `vgc_status.bin`, `vgc_cmd.bin` y `vgc_debug.log` en `F:\`.
- **Binarios compilados y verificados idénticos en `SD_card_root` y `F:\`:**
  - `ncm.kip` (`211,040 B`, `SHA256: 25dff472893ad0969daca12c7797f5c6eccc1bd5646cdfcdfbf0146de480cdb7`)
  - `sm.kip` (`32,128 B`, `SHA256: f1fee0ee788fe5031d2aa93a852a6aedcc182596764624998b151a671576407d`)
  - `ams_mitm.kip` (`462,012 B`, `SHA256: c76cd4ba08615291770c29f3e5789b244281a9eec1d70864a9a465b700d72eba`)
  - `atmosphere/package3` (`8,388,608 B`, `SHA256: b0887d9e1935195e2752dc2a03d5c2f7a28c6ae4ce2cf7da24e7f647d562593b`)
  - `switch/xci_loader/xci_loader.nro` (`SHA256: 3701cc77f6572d59f17671efebe1d257168403b11287b6e45ee2909eddfe8248`)
- **Estado:** Listo para **Prueba 10** (primera prueba real donde `ams_mitm.kip` nuevo + `ncm.kip` + `sm.kip` corren juntos desde `package3`).

---

### E-12 y C-08 — Prueba 10 en Consola: Causa Raíz y Solución del Aviso *"No es posible ejecutar juegos de Nintendo Switch 2 en esta consola"* (2026-11-23 22:53–23:05)
- **Evidencia real en `F:\atmosphere\logs\vgc_debug.log` (`27,027 B`, 332 líneas, `22:53:43`):**
  1. tras eliminar el `atmosphere/kips/ams_mitm.kip` obsoleto (`E-11`), el nuevo `ams_mitm.kip` corrió por primera vez en consola, volcando sin pérdidas `[mitm][DIAG] ShouldMitm registrados (33)` y `[mitm][TRACE]`, y con **cero crash reports nuevos**.
  2. Tanto al montar `Harvest Moon Home Sweet Home Special Edition.xci` (líneas 73–88 y 172–187) como `Chicken Run Eggstraction.xci` (líneas 131–146), `ns` (`0x010000000000001F`) superó `203` y ejecutó la secuencia exacta de Horizon OS `23.0.1`:
     - `200 IsGameCardInserted -> true`
     - `202 GetGameCardHandle -> 0x56474301`
     - `203 GetGameCardUpdatePartitionInfo(handle=0x56474301)`
     - **`222 GetGameCardCardHeader(handle=0x56474301, size=1536)`**
     - `202 GetGameCardHandle -> 0x56474301`
     - **`220 GetGameCardCompatibilityType(handle=0x56474301) -> 0`**
     - `202 GetGameCardHandle -> 0x56474301`
     - **`222 GetGameCardCardHeader(handle=0x56474301, size=1536)`**
  3. Inmediatamente después de la segunda llamada a `222 GetGameCardCardHeader`, la consola mostró el diálogo oficial de FW `20.0.0+`/`23.0.1`: *"No es posible ejecutar juegos de Nintendo Switch 2 en esta consola."* y entró en bucle de espera de extracción (`200 IsGameCardInserted -> true`).
- **Causa raíz exacta (`E-12`):**
  - El comando `IDeviceOperator 222 GetGameCardCardHeader` (introducido en FW `18.0.0+`) devuelve una estructura `nn::gc::GameCardCardHeader` de **`0x600` (`1536`) bytes** con el siguiente layout oficial:
    - `0x000..0x0FF` (`0x100 B`): **`Signature`** (firma RSA-2048 PKCS#1 v1.5 ubicada en el offset **`0x000..0x0FF`** del archivo `.xci`).
    - `0x100..0x1FF` (`0x100 B`): **`Header`** (`CardHeader` ubicado en el offset **`0x100..0x1FF`** del archivo `.xci`, que empieza con el magic `"HEAD"` en `0x100`, `Version` en `0x10E`, `Flags` en `0x10F`, `PackageId` en `0x110..0x117`, `ValidDataEndAddress` en `0x118..0x11B`, `CardHeaderSignKeyIndex` `[20.0.0+]` en `0x11C`, **`Flags2` `[18.0.0+]` en `0x11D`** y `NumberOfApplicationIds` `[19.0.0+]` en `0x11E..0x11F`).
    - `0x200..0x5FF` (`0x400 B`): **`NewCardHeaderCertArea`** (`0x00` en cartuchos de Switch 1).
  - En los XCI reales de Switch 1 (`Harvest Moon` y `Chicken Run`), el bloque `0x110..0x11F` contiene `CB 83 D2 A3 61 94 76 F0 AA F5 2B 00 00 00 00 00` (donde `0x11C = 0x00`, **`0x11D (Flags2) = 0x00`**, `0x11E..0x11F = 0x0000`), y a partir del offset **`0x200`** del archivo `.xci` comienza el área de padding rellena con **`0xFF` (`FF FF FF FF ...`)**.
  - En `VirtualDeviceOperator::GetGameCardCardHeader` (`fsmitm_vgc.cpp`), se estaba leyendo `0x200` bytes desde el offset **`0x100`** del archivo `.xci` en lugar del offset **`0x000`**:
    - `out[0x000..0x0FF]` (`Signature`) recibía `"HEAD..."` (`0x100..0x1FF` del XCI).
    - **`out[0x100..0x1FF]` (`Header`) recibía `0x200..0x2FF` del XCI, es decir, `256` bytes de `0xFF`!**
  - Al leer `ns` el campo **`Flags2` en `out[0x11D]`** en la segunda llamada a `222 GetGameCardCardHeader`, obtenía **`0xFF`** en vez de **`0x00`**, viendo activo el bit 0 de `Flags2` (`IsSecondCardHeader = 1`, indicador de tarjeta de juego de **Nintendo Switch 2 / T2** en FW `20.0.0+`/`23.0.1`) y abortando el montaje con el mensaje de incompatibilidad con Nintendo Switch 2.
- **Solución aplicada (`C-08`):**
  1. **`stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp` (`VirtualDeviceOperator::GetGameCardCardHeader`):** corregido el offset de lectura de `0x100` a **`0x0`** para copiar los primeros `0x200` bytes reales del XCI (`Signature` en `0x000..0x0FF` + `CardHeader` en `0x100..0x1FF` con `Flags = 0x00` y `Flags2 = 0x00`), manteniendo `0x200..0x5FF` en `0x00`, y registrando en log `flags=0x%02X flags2=0x%02X`.
  2. Recompilado `ams_mitm.kip`, reempaquetado `package3` con `tools/repack_package3_vgc.py`, sincronizado en `SD_card_root` y `F:\`, y limpiados `vgc_mounted.bin`, `vgc_status.bin`, `vgc_cmd.bin` y `vgc_debug.log` en `F:\`.
- **Binarios compilados y verificados idénticos en `SD_card_root` y `F:\`:**
  - `ams_mitm.kip` (`462,112 B`, `SHA256: e1853327673ce13f276bbd501de4841c14c04f5de1a911ceaee8db810e79e7ab`)
  - `ncm.kip` (`211,040 B`, `SHA256: 25dff472893ad0969daca12c7797f5c6eccc1bd5646cdfcdfbf0146de480cdb7`)
  - `sm.kip` (`32,128 B`, `SHA256: f1fee0ee788fe5031d2aa93a852a6aedcc182596764624998b151a671576407d`)
  - `atmosphere/package3` (`8,388,608 B`, `SHA256: e6939bb5635f6ff1bfed64cdc0a45aee55d31a736e6b90437eb935dede0bb2c3`)
- **Estado:** Listo para **Prueba 11** en consola real.

---

### C-09 — Nueva Interfaz Gráfica 1280×720 RGBA8888 con Carátulas y Ficha Técnica Completa en `xci_loader.nro` (2026-11-23 23:13–23:25)
- **Solicitud del usuario (`promt.txt`):** Desactivar temporalmente `vgc_log_server.py` (puerto `5620` liberado) y construir una interfaz gráfica intuitiva para listar los archivos `.xci` con todos sus datos técnicos y carátulas.
- **Componentes implementados en `src_xci_loader/app/`:**
  1. **`src_xci_loader/app/nanojpeg.h`:** decodificador JPEG Baseline en C puro (sin dependencias externas) para decodificar los iconos oficiales `/icon_*.dat` (`256×256` JPEG dentro del Control NCA de cada XCI) y carátulas `.jpg` externas.
  2. **`src_xci_loader/app/gui_render.h`:** motor gráfico software `1280×720` `RGBA8888` sobre `Framebuffer` nativo de `libnx` (`nwindowGetDefault()`, doble buffer a 60 FPS), fuente ASCII completa (95 glifos con mayúsculas, minúsculas y símbolos), tarjetas redondeadas, badges de estado, reescalador bilineal (`256×256 -> 180×180` y miniatura `44×44`) y generador procedural de arte de cartucho físico Nintendo Switch con paleta cromática por juego, monograma y capacidad ROM cuando no hay icono JPEG accesible.
  3. **`src_xci_loader/app/main.c`:**
     - **Extracción automática de metadatos reales y carátula desde el Control NCA (`extractControlNcaMetadataAndCover`):** sondea los NCAs ligeros (`<= 4 MB`) de la partición `secure`, consulta el `ProgramId`/`TitleId` real con `fsGetProgramId` (`cmd 618`), monta `FsFileSystemType_ContentControl` vía `fsOpenFileSystemWithId` para leer `/control.nacp` (Nombre oficial, Editor/Autor, Versión `vX.Y.Z`, `TitleId`) y `/icon_*.dat` (`256×256` JPEG), o carga `.jpg` externos (`sdmc:/games/<juego>.jpg` o `sdmc:/switch/xci_loader/covers/<juego>.jpg`), guardando caché rápida en `sdmc:/atmosphere/vgc_cache/covers/<package_id>.vgcc`.
     - **Panel izquierdo (Catálogo XCI):** lista desplazable de juegos con miniatura `44×44`, título, tamaño en GB/MB, capacidad de cartucho ROM (`1 GB..32 GB`), conteo de particiones y NCAs, indicador `Trimeado`/`Completo` y badges `MONTADO`, `XCI OK`, `SPLIT`.
     - **Panel derecho (Ficha Técnica y Carátula `180×180`):** carátula `180×180`, título completo, editor, versión, `Title ID`, `Package ID (0x110)`, tamaño real vs capacidad ROM, estructura de cabecera XCI (`Magic='HEAD'`, `Ver`, `Flags`, `Flags2` con verificación `Switch 1 Compatible`), `Root HFS0 Offset`, nombres de particiones, offset/tamaño de la partición `secure` y tabla detallada de archivos `.nca` / `.cnmt.nca` con sus tamaños y roles (`[META CNMT]`, `[CONTROL/LEGAL]`, `[PROGRAMA/DATOS]`).
     - **Controles por mando y pantalla táctil (`hidGetTouchScreenStates`):** `D-Pad/Stick/Toque` para seleccionar, `[A]` (o toque en el botón verde / doble toque en la fila) para montar el XCI y regresar automáticamente al Menú Home (`svcExitProcess()`), `[Y]` (o botón táctil `EXPULSAR [Y]`) para desmontar, `[X]` para re-escanear y `[+]` para salir.
- **Binarios compilados y sincronizados en `SD_card_root` y `F:\`:**
  - `switch/xci_loader/xci_loader.nro` y `switch/vgc_menu.nro` (`262,200 B`, `SHA256: 21223ca7425d79ef41383ce9dab9e937e396a028dbda90774d4a5244c34095d8`).
- **Estado:** Sincronizado y verificado con SHA-256 idéntico en `SD_card_root` y `F:\` (sin modificar otros archivos de `F:\`).

---

### E-13 y C-10 — Validación de Prueba 11 (`31 OpenGameCardFileSystem` OK!) + Auditoría SwitchBrew/Atmosphère FW 23.0.1 y Ajustes en `ncm.kip` y `ams_mitm.kip` (2026-11-24 08:30–08:45)
- **Evidencia real en `F:\atmosphere\logs\vgc_debug.log` tras Prueba 11 (`10,939 B`, 146 líneas, `08:30:44`):**
  1. **`E-12` 100% verificado resuelto en hardware:** `ns` (`0x010000000000001F`) ejecutó la interfaz gráfica `xci_loader.nro v2.5` sin crashes (cero crash reports nuevos), montó `Chicken Run Eggstraction.xci` y superó todas las validaciones de cartucho de Horizon OS `23.0.1`:
     - `200 IsGameCardInserted -> true`
     - `202 GetGameCardHandle -> 0x56474301`
     - `203 GetGameCardUpdatePartitionInfo(handle=0x56474301)`
     - `222 GetGameCardCardHeader(handle=0x56474301, size=1536) -> flags=0x00 flags2=0x00` *(aviso Switch 2 eliminado)*
     - `220 GetGameCardCompatibilityType(handle=0x56474301) -> 0`
     - `222 GetGameCardCardHeader(handle=0x56474301, size=1536) -> flags=0x00 flags2=0x00`
     - `205 GetGameCardAttribute(handle=0x56474301) -> 0`
     - **`fsp-srv 31 OpenGameCardFileSystem(cli=0x010000000000001F, handle=0x56474301, part=2 'secure') found=1 off=0x17018000 sz=0x4A482A00`** *(partición `secure` HFS0 del XCI montada y leída con éxito por `ns`!)*
     - **`Redirigiendo ruta GameCard '@GcS56474301:/39f200de06719036769ee4e167b117d2.cnmt.nca' -> '@Sdcard:/atmosphere/vgc_cache/39f200de06719036769ee4e167b117d2.cnmt.nca'`**
  2. Inmediatamente después de esa redirección (`fsp-srv 10 OpenFileSystemWithId`), `ns` abortó la carga del título y volvió a consultar `200 IsGameCardInserted`.
- **Hallazgos de la auditoría técnica (SwitchBrew + Atmosphère `libstratosphere`/`ncm`/`loader`/`ams_mitm`):**
  1. **Bypass de `fs.mitm` en `ncm` (`ncm_content_meta_utils.cpp`):** `MountContentMetaByRemoteFileSystemProxy` llamaba a `fs::MountContent(...)` usando la sesión vieja de `fsp-srv` del arranque (sin MITM). Corregido creando `fs::MountContentViaFreshFsp` en `fs_game_card.cpp` y enrutando toda ruta `@Gc*` por ella.
  2. **Comandos `IDeviceOperator` de FW `19.0.0+`/`20.0.0+` documentados en SwitchBrew:** añadidos `223 SetGameCardSessionCreationDelay`, `224 GetGameCardApplicationIdList` (devuelve `count=0` para cartuchos Switch 1) y `225 RegisterGameCardConfigurationData` en `IVgcDeviceOperator` / `VirtualDeviceOperator` (`fsmitm_vgc.hpp/.cpp`).
  3. **ABI CMIF de `cmd 10 OpenFileSystemWithId` verificado:** confirmado por desensamblado de `libnx.a` y `sf_impl_command_serialization.hpp` (ordenamiento estable ascendente por alineamiento `u8@0, u32@4, u64@8` = 100% idéntico a `fs_shim.c`).
  4. **Telemetría exacta del `rc` en `cmd 8/10/206/213` y `xci_loader.nro`:** añadidos logs de código de retorno `rc=0x%X` en `FsMitmService::OpenFileSystemWithId`, `OpenFileSystemWithIdObsolete`, `OpenDataStorageByPath`, `OpenDataStorageByPathForBatchRead`, `MountGameCardPartitionViaFreshFsp`, `MountContentViaFreshFsp` y en el sondeo Control NCA de `xci_loader.nro`, para capturar el código exacto por el que `fs` rechazó `@Sdcard:/atmosphere/vgc_cache/39f200de...cnmt.nca` (sospecha principal: validación `DistributionType == GameCard (0x01)` al abrir desde `@Sdcard:` vs permisos de ruta).
  5. **Nota arquitectónica para Fase B (arranque de juegos > 32 MB en FW `20.0.0+`/`23.0.1`):** verificado en `libstratosphere/source/fs/fs_code.cpp` que `ldr` usa `fsp-ldr::OpenCodeFileSystem(attr, program_id, storage_id)` (no `fsp-srv`) en FW `20.0.0+`, lo cual deberá integrarse en `loader.kip` / `fssystem::NcaFileSystemDriver` una vez que `ns`/`ncm` muestren el icono del juego en el Menú Home (Fase A).
- **Binarios recompilados y sincronizados en `SD_card_root` y `F:\` (hashes verificados):**
  - `ncm.kip`: `SHA256 4b32ce7466126c0581c89ef713f521f46b09936944f5c7070c5baeed28d26331`
  - `sm.kip`: `SHA256 f1fee0ee788fe5031d2aa93a852a6aedcc182596764624998b151a671576407d`
  - `ams_mitm.kip`: `SHA256 3aa7c7a489847e5d3f29c2ec3fe34bd559efb86c49321e86ca06df67ce8ee135`
  - `atmosphere/package3`: `SHA256 203000e5ff9ee39d2bab41793285142c975c56a249468c9df5b5b2d9ef344898`
  - `switch/xci_loader/xci_loader.nro` y `switch/vgc_menu.nro`: `SHA256 c22a6af248d875827b110bcb142d387c7df1522908336acdc234615e60986f82`
- **Estado:** `F:\` sincronizada y limpiados archivos temporales (`vgc_mounted.bin`, `vgc_status.bin`, `vgc_cmd.bin`, `vgc_debug.log`); listo para **Prueba 12**.

---

### E-13 (Causa Raíz Exacta `2002-5320`), E-14, E-15 y C-11 — Motor NCA Nativo `ams::fssystem` en `fs.mitm`, Eliminación de Duplicado en `hbmenu` y Regreso Limpio al Home (2026-11-24 09:24–09:46)
- **Evidencia real en `F:\atmosphere\logs\vgc_debug.log` tras Prueba 12 (372 líneas, cero crash reports nuevos):**
  1. **Captura exacta del código bloqueante (`2002-5320`):**
     - En `xci_loader.nro` (`pid=050000BADDAD0000`, líneas 26–29):
       `Probe 94711980b86eb848d0fb5c5eb726b19a.nca: fsGetProgramId=0xFB699002, ControlMount=0xFBA99002` (ruta `@Sdcard:/atmosphere/vgc_cache/_probe_ctrl.nca`).
     - En `ns` (`pid=010000000000001F`, líneas 94–96 y 182–184):
       - `fsp-srv 31 OpenGameCardFileSystem(cli=0x010000000000001F, handle=0x56474301, part=2 'secure') found=1` (Harvest Moon y Chicken Run).
       - `Redirigiendo ruta GameCard '@GcS56474301:/425265819d8714c6a86519fc2e20793b.cnmt.nca' -> '@Sdcard:/atmosphere/vgc_cache/425265819d8714c6a86519fc2e20793b.cnmt.nca'`
       - `fsp-srv 10 OpenFileSystemWithId(..., pid=0x0, type=5) -> rc=0xFDE99002` (y `0x85299002` en Chicken Run).
     - Todos los códigos comparten bits `[21:0] = 0x299002` (`module = 2 [FS]`, `desc = 5320 = 0x14C8` = **`2002-5320`**; los 10 bits superiores `[31:22]` son el contador interno de errores de `fs` en FW 23.0.1).
     - **Verificación de integridad del NCA en `F:\atmosphere\vgc_cache\39f200de06719036769ee4e167b117d2.cnmt.nca`:** `3,584 B`, `SHA256 = 39F200DE06719036769EE4E167B117D23EB227ED065BFC6543C804F21F5E6E56` (los primeros 16 bytes coinciden byte a byte con el ID del archivo -> extracción XCI/HFS0 100% bit-exacta).
     - **Causa raíz confirmada:** El `fs` real de Horizon OS prohíbe abrir/leer desde `@Sdcard:` un NCA marcado como `DistributionType::GameCard (0x01)` (el mismo chequeo replicado en `sysupdater_fs_utils.cpp:165`), lo que hacía fallar tanto a `ns` (mostrando *"No se ha podido leer la tarjeta. Extráela y vuelve a insertarla."*) como al sondeo de carátulas/NACP de `xci_loader.nro`.
  2. **E-14 (App duplicada en `hbmenu`):** Existían dos copias idénticas con el mismo NACP: `switch/vgc_menu.nro` y `switch/xci_loader/xci_loader.nro`.
  3. **E-15 (*"Se ha cerrado el programa a causa de un error"* al volver al Home):** En modo Applet (`Album`), `svcExitProcess()` en `src_xci_loader/app/main.c` mataba el proceso sin pasar por `appletExit()` ni notificar cierre normal a `am`, por lo que `am` reportaba salida anormal.
- **Soluciones aplicadas (C-11):**
  1. **Motor NCA nativo dentro de `ams_mitm` / `fs.mitm` (sin reenviar a `@Sdcard:` del `fs` real):**
     - `libraries/libstratosphere/include/stratosphere/fssystem/fssystem_file_system_proxy_api.hpp` y `source/fssystem/fssystem_file_system_proxy_api.cpp`: añadido `GetVgcStorageOnNcaCreator()` en `InitializeForAtmosphereMitm()`, reutilizando las claves hardware `spl:fs`, `g_allocator` y `g_buffer_manager` ya inicializadas en `ams_mitm` (sin consumo extra de RAM y sin alterar el creador estricto de `sysupdater`/Daybreak), con soporte tanto para XCI de cartucho retail como para XCI convertidos/reempaquetados.
     - `stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.hpp/.cpp`: implementados `IsVgcNcaInterceptPath`, `OpenVirtualNcaReader`, `OpenVirtualNcaFileSystem`, `OpenVirtualNcaDataStorage` y `VgcBatchReadStorageAdapter`, más soporte de `OperationId::QueryRange`/`OperationId::Invalidate` en `VirtualGameCardStorage::OperateRange`.
     - Las rutas `@Gc[U|N|S|L]<handle>:/<archivo.nca>` ahora se leen y descifran **directamente desde la partición HFS0 del archivo `.xci` vía `VirtualGameCardStorage`** (cero copia a `vgc_cache`, soporta cualquier tamaño de NCA). Además se intercepta el prefijo exclusivo `@Sdcard:/atmosphere/vgc_cache/` para que el sondeo Control NCA de `xci_loader.nro` descifre `control.nacp` e `icon_*.dat` reales.
     - `stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp`: actualizados `cmd 8`, `cmd 10`, `cmd 206`, `cmd 213`, `cmd 610` y `cmd 618` para usar el motor NCA nativo con anclaje seguro de `DomainObjectId` (`SetAnchoredVirtualFileSystem` / `SetAnchoredVirtualStorage` / `SetAnchoredVirtualStorageForBatchRead`).
  2. **Eliminación de duplicado en `hbmenu` (`E-14`):** Eliminado `vgc_menu.nro` de `SD_card_root\switch\` y `F:\switch\`, conservando únicamente `switch/xci_loader/xci_loader.nro`.
  3. **Regreso limpio al Menú Home (`E-15`) y mejoras en `xci_loader.nro` (`src_xci_loader/app/main.c`, `common/vgc_core.c`):**
     - Reemplazado `svcExitProcess()` por `appletPerformSystemButtonPressingIfInFocus(AppletSystemButtonType_HomeButtonShortPressing)` + respaldo `appletRequestExitToSelf()` (para `AppletType_LibraryApplet`) + espera controlada en `appletMainLoop()` + `envSetNextLoad("", "")` + cierre limpio de framebuffer y `return 0;`.
     - Aumentado el tiempo de espera de `vgc_status.bin` a `2.0 s` (`80 × 25 ms`) y preservada la carpeta `sdmc:/atmosphere/vgc_cache/covers/` al limpiar `vgc_cache`.
- **Binarios recompilados y verificados en `SD_card_root\`:**
  - `ams_mitm.kip` (`467,624 B`): `SHA256 7c1a2941ef309dc0090cdc70fcb1b4b41090a710d4d2eafb8c46ef46e9b2ed42`
  - `SD_card_root\atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`): `SHA256 9fd9e52b71053d1fe46e496d84b489bd02d6e8438bf6e3a4f0a7e0b47f8d46bd`
  - `SD_card_root\switch\xci_loader\xci_loader.nro`: `SHA256 f6c785eedbbdf84ca4dca42d58e18109ecd911351c0d39d7cdc97001769a06d4`
- **Estado:** `F:\` sincronizada y verificada con SHA-256 idéntico (`package3` = `9fd9e52b...`, `xci_loader.nro` = `f6c785ee...`), `vgc_menu.nro` eliminado (`False`), `F:\atmosphere\kips\` limpio (`0` KIPs sueltos) y archivos temporales limpiados (`vgc_mounted.bin`, `vgc_status.bin`, `vgc_cmd.bin`, `vgc_debug.log`). **VALIDADO EN PRUEBA 13 (Fase A 100% superada en hardware real).**

---

### E-16 y C-12 — Validación Real de Prueba 13 (Fase A Completa) e Implementación de Fase B: Arranque de Juegos desde `.xci` (`Loader` ExeFS + `AM` + `RomFS` Retail sin Instalación) (2026-11-24 10:01–10:24)
- **Validación en hardware real (Prueba 13, `F:\atmosphere\logs\vgc_debug.log`, 366 líneas, `41,401 B`, `0` crash/fatal reports):**
  1. **Fase A 100% verificada en Switch Mariko V2 (FW `23.0.1`):**
     - `xci_loader.nro` apareció una sola vez en `hbmenu` (`E-14` resuelto), descifró NACP y carátulas reales de ambos `.xci` (`ControlMount=0x0` vía motor NCA nativo `VGC-NATIVE`), y al pulsar `A` regresó limpiamente al Menú Home (`HomeBtn_rc=0x0`, `E-15` resuelto sin mensaje de cierre por error).
     - `ns` (`0x010000000000001F`) y `ncm` (`0x0100000000000002`, `EnsureFreshFspService OK (obj_id=128)`) montaron sin errores ambos `.xci` (*Chicken Run: Eggstraction* `0x01001CD02327C000` y *Harvest Moon: Home Sweet Home Special Edition* `0x01003DD022640000`), mostrando el icono y título del juego directamente en el Menú Home (`E-13` resuelto).
  2. **Diagnóstico exacto del bloqueo al pulsar el icono del juego (`E-16`):**
     - Al pulsar el icono en el Home, el log registró hasta:
       - `ncm`: `fsp-srv 618 GetProgramId('@GcS56474301://<prog>.nca') -> rc=0x0`
       - `ncm`: `fsp-srv 610 GetRightsId('@GcS56474301://<prog>.nca') -> rc=0x0`
       - `ns`: `fsp-srv 10 OpenFileSystemWithId('@GcS56474301://<prog>.nca', type=2 [Logo]) -> rc=0x0`
     - A continuación `am -> pm -> loader` intenta montar el `ExeFS` del programa:
       1. `loader.kip` (`fs_code.cpp::OpenCodeFileSystemImpl`) en FW `20.0.0+` llama a `fsp-ldr::OpenCodeFileSystem` directamente contra el `fs` real (fuera de `fs.mitm`), que falla al no existir cartucho físico.
       2. En la telemetría de arranque (línea 87 del log), `AM` (`0x010000000000001E`) tenía `allow=0` en `FsMitmService::ShouldMitm`, dejando sin MITM su sesión `fsp-srv` (usada para abrir `Logo`/comprobar cartucho al lanzar aplicaciones).
       3. Una vez lanzado el proceso del juego, este solicita su `RomFS` vía `fsp-srv` (`200/201/202/205/210/211/212`, `2/7/9/204`) y licencias (`606 GetRightsId`), además de requerir un `DomainObjectId` que no colisione con los IDs bajos que el `fs` real asigne en el mismo dominio para SaveData/Cache.
- **Solución aplicada (Fase B — `C-12`):**
  1. **Enrutamiento runtime sin deadlock para `Loader` en `sm.kip` (`stratosphere/sm/source/impl/sm_service_manager.cpp`):**
     - Añadido `is_runtime_ldr_fsp` (comprobando `GetServiceInfo("ldr:pm")->owner_process_id == process_id` junto a `is_runtime_ncm_fsp`), permitiendo que `Loader` (`0x0100000000000001`) reciba una sesión `fsp-srv` MITM únicamente en tiempo de ejecución tras completar el arranque.
  2. **Apertura de `ExeFS` virtual en `libstratosphere` (`fs_game_card.cpp` y `fs_code.cpp`) y validación en `loader.kip` (`ldr_process_creation.cpp`):**
     - Añadido `ams::fs::impl::OpenCodeFileSystemViaFreshFsp(...)` en `libraries/libstratosphere/source/fs/fs_game_card.cpp`, que abre `fsp-srv cmd 10 OpenFileSystemWithId(..., fs_type=0 [Code])` sobre `g_fresh_fsp_service` con traza `[ldr][VGC]`.
     - En `libraries/libstratosphere/source/fs/fs_code.cpp` (`OpenCodeFileSystemImpl`), cuando `path` comienza con `@Gc` y contiene `56474301:`, limpia `out_verification_data` (`has_data = false`) y redirige a `OpenCodeFileSystemViaFreshFsp(...)` (sin afectar a NAND, SD, títulos del sistema ni cartuchos físicos).
     - En `stratosphere/loader/source/ldr_process_creation.cpp` (`ValidateMeta`), omitida únicamente la comprobación RSA de `code_verification_data` cuando `loc.storage_id == StorageId::GameCard && !code_verification_data.has_data` (preservando intacto `ValidateAcidSignature` y los parches de `sys-patch`).
  3. **Interceptación completa de `Loader`, `AM` y `RomFS` retail en `ams_mitm` (`fs.mitm`):**
     - `fs_mitm_service.hpp` y `fsmitm_module.cpp`: añadidos `ncm::SystemProgramId::Loader` y `AM` (`0x010000000000001E`) a `ShouldMitmProgramId`, `OpenDeviceOperator`, `OpenGameCardDetectionEventNotifier` y log de sesiones aceptadas; registrados los comandos `2`, `9`, `204` y `606`.
     - `fsmitm_vgc.hpp/.cpp`: añadido índice NCA en RAM con caché por `(xci_path, secure_offset)` (`FindNcaInMountedXci` / `FindNcaInMountedXciByProxyType`, hasta 128 NCAs en BSS bajo mutex, cero I/O tras el primer escaneo y resolución instantánea negativa para títulos no-VGC).
     - `fs_mitm_service.cpp`:
       - Implementado pool dedicado de `DomainObjectId` altos (`0x3E00..0x3FFF`, 512 slots con cursor round-robin dentro de `MaxDomainObjects = 0x4000`, liberados al cerrarse el objeto) para clientes retail sin permisos BIS/SD/DeviceOperator, evitando toda colisión de dominio con objetos de SaveData creados por el `fs` real.
       - Interceptados para títulos del `.xci` montado los comandos `fsp-srv` `2` (`OpenDataFileSystemByCurrentProcess`), `7` (`OpenFileSystemWithPatch`), `9` (`OpenDataFileSystemByProgramId`), `200`/`201`/`202`/`204`/`205` y variantes FW 23.0.0+ `210`/`211`/`212` (`*ForBatchRead`), además de `606` (`GetRightsId` con `StorageId::GameCard`), manteniendo reenvío transparente (`ResultShouldForwardToSession()`) y LayeredFS intactos para todo título ajeno al `.xci`.
  4. **Empaquetado limpio de `package3` (`tools/repack_package3_vgc.py`):**
     - Incorporado `b"Loader"` a `OVERRIDES` y `"loader.kip"` a la limpieza de KIPs obsoletos en `atmosphere/kips/`.
- **Binarios compilados y verificados (8/8 KIPs SHA-256 `OK` en `package3`):**
  - `loader.kip` (`211,240 B`): `SHA256 07335f687fb1028f0a63bc40bc6b385ed2b961d5e467013202427f2f168a11cd`
  - `ncm.kip` (`212,044 B`): `SHA256 09eb100d9792cd4798f0dc0b8ab913a5de499fb3af2355f3b3de79679798944b`
  - `sm.kip` (`32,200 B`): `SHA256 89cf706ab4e202e07338206e6d8761589863704aaf563735fc6c19a14b980227`
  - `ams_mitm.kip` (`471,748 B`): `SHA256 e399385b124cf65f3290156d5ff148ef7113403ec8249b5b938b5e8258336035`
  - `SD_card_root\atmosphere\package3` y `F:\atmosphere\package3` (`8,388,608 B`): `SHA256 bcd9337d0d2980218fc2aa1315d29505d87e589833bd9674863d068a7ec3a826` (verificado idéntico en repo y microSD `F:\`).
- **Estado:** `F:\atmosphere\package3` actualizado y verificado con SHA-256 idéntico, `F:\atmosphere\kips\` limpio (`0` KIPs sueltos) y estado temporal VGC limpiado (`vgc_mounted.bin`, `vgc_status.bin`, `vgc_debug.log`); **listo para Prueba 14 (arrancar el juego desde el Menú Home)**.

---

### E-17 y C-13 — Corrección Crítica de `nanojpeg.h` y Rediseño UI v3.0 "Galería de Carátulas" en `xci_loader.nro` (2026-11-24 10:31–10:41)
- **Diagnóstico de por qué no se mostraban las carátulas JPEG reales en Prueba 13 (`E-17`):**
  1. En `vgc_debug.log` de Prueba 13, tras `ControlMount=0x0` exitoso en el Control NCA de ambos juegos, `extractControlNcaMetadataAndCover()` no salía con `break` porque `g->has_real_cover` quedaba en `false`.
  2. Al auditar `src_xci_loader/app/nanojpeg.h`, se detectó el bug raíz en la línea 429: `njDecodeScan()` terminaba poniendo `g_nj.error = NJ_OK` (`0`) en lugar de un centinela `NJ_FINISHED`, provocando que `while (!g_nj.error)` siguiera leyendo marcadores tras el flujo SOS hasta chocar con `0xFF 0xD9` (EOI) y devolver `NJ_SYNTAX_ERR`/`NJ_UNSUPPORTED` en el **100 % de las imágenes JPEG** (además de `(-1) << bits` en `njGetVLC`).
  3. También se detectó ausencia de `setInitialize()` / fallback manual de `nacp->lang[]` cuando `nacpGetLanguageEntry` no tiene idioma de sistema, y un límite de `4 MB` para sondear Control NCAs (insuficiente para juegos con muchos idiomas).
- **Cambios aplicados (`C-13`):**
  1. **`src_xci_loader/app/nanojpeg.h`:**
     - Añadido centinela `NJ_FINISHED = 100` en `njDecodeScan()` y comprobación exacta al salir del bucle `njDecode()`, soporte de bytes de relleno `0xFF` antes de marcadores, `SOF1 (0xC1)`, `EOI (0xD9)`, validación `length >= 2` en `njDecodeLength()`, `njCheckError()` dentro de `njDecodeBlock()` y reemplazo de `(-1) << bits` por `(int)(~0u << bits)` (sin UB en ARM64 `-O2`).
  2. **`src_xci_loader/app/gui_render.h`:**
     - Elevada la resolución nativa de carátula a `COVER_SIZE = 256` (nativa 1:1 de `icon_*.dat` en Switch), con tamaños `GRID_COVER_SIZE = 168`, `HERO_COVER_SIZE = 216`, `LIST_COVER_SIZE = 180`, `THUMB_SIZE = 48`.
     - Reescalado bilineal / promedio de área en `guiResampleRgbToRgba`, `guiDownscaleRgba` y `guiBlitCoverScaledRgba`, fondo degradado `guiFillVerticalGradient` y envoltura de títulos en 2 líneas `guiDrawTextWrapped2`.
  3. **`src_xci_loader/app/main.c` (`StarDust XCI Loader v3.0`):**
     - **Vista predeterminada "Galería de Carátulas" (cuadrícula 4×2):** 8 tarjetas grandes con carátula real `168×168`, badges `MONTADO` / `SPLIT` / `XCI`, título en 2 líneas, tamaño/capacidad ROM, navegación 2D (cruceta/sticks/táctil) y **panel derecho Hero** con carátula gigante `216×216`, metadatos y botón táctil `[A] MONTAR XCI E IR AL HOME`.
     - **Alternancia instantánea `[R]` / `[L]` o botón táctil en cabecera** hacia la **Vista Técnica** (lista con miniaturas `48×48` + ficha completa XCI/HFS0/NCA).
     - Miniatura real `36×36` en la barra superior de **Ranura Activa**, escaneo ordenado alfabéticamente en `/games`, `/xci` y raíz `sdmc:/`, límite de sondeo Control NCA subido a `16 MB`, `setInitialize()` + `selectBestNacpLanguage()`, caché SD v2 (`'VGCB'` `256×256`, `[ZL+X]` para refrescar carátulas) y traza `[XCI-APP][COVER]` en `vgc_debug.log`.
- **Binario compilado y listo en `SD_card_root\`:**
  - `SD_card_root\switch\xci_loader\xci_loader.nro` (`284,869 B`, NACP `v3.0.0`): `SHA256 f6958aa61e9e23f20f8371ff23f31a9530b9480bf919fb72e8cde2ab95fee8c4`
- **Estado:** Compilado sin errores y sincronizado a `F:\switch\xci_loader\xci_loader.nro` con SHA-256 verificado idéntico (`f6958aa61e9e23f20f8371ff23f31a9530b9480bf919fb72e8cde2ab95fee8c4`, `vgc_menu.nro` ausente).

---

### V-01 — Validación Completa en Hardware Real (Prueba 14): Arranque, Ejecución RomFS y Hot-Swap de Juegos `.xci` sin Instalación (2026-11-24 10:39–10:44)
- **Evidencia real en `F:\atmosphere\logs\vgc_debug.log` (443 líneas, `51,136 B`, `0` crash reports nuevos, `0` fatal reports nuevos):**
  1. **Arranque limpio con `AM` interceptado (`allow=1`):**
     - Sysmódulo `4200000000000562` OK (`HOS=23.0.1`, `PID=132`, banner OSD mostrado).
     - Línea 10 y 87: `[mitm] Sesion fsp-srv aceptada para program_id=0x010000000000001E` (`AM` `allow=1`, cero deadlocks).
  2. **Juego 1 — *Harvest Moon: Home Sweet Home Special Edition* (`0x01003DD022640000`, líneas 57–249):**
     - `ns` (`0x1F`) + `ncm` (`0x02`, `obj_id=94`) montaron el XCI y regresó limpio al Home (`HomeBtn_rc=0x0`).
     - Línea 163: `[mitm][NCA] Indice XCI construido: 4 NCAs en 'sdmc:/games/Harvest Moon Home Sweet Home Special Edition.xci'`.
     - Líneas 191–233: `Loader` (`0x01`) conectó en runtime a `fs.mitm` (`obj_id=140`) y montó el `ExeFS` (`type=0`) con `rc=0x0` en todos los montajes (`[ldr][VGC] OpenCodeFileSystemViaFreshFsp cmd10(...) rc=0x0`).
     - Líneas 234–242: `ns` montó `Logo` (`type=2`) con `rc=0x0`.
     - Líneas 243–248: el propio juego abrió su `RomFS` directamente del `.xci` vía `fsp-srv 200 OpenDataStorageByCurrentProcess(cli=0x01003DD022640000) -> rc=0x0 (VGC-NATIVE)` usando IDs de dominio altos `0x3E00..0x3FFF`, sin interferir con SaveData real (`cmd 57/67/80/83` reenviados correctamente a `fs`).
  3. **Hot-Swap en caliente sin reiniciar → Juego 2 — *Chicken Run: Eggstraction* (`0x01001CD02327C000`, líneas 250–443):**
     - Al elegir el segundo XCI en `xci_loader.nro`, el sysmódulo pulsó `GPIO 15 HIGH/INPUT` → `LOW`, `fs.mitm` notificó `mounted=0` → `mounted=1`, invalidó y reconstruyó el índice XCI (línea 354: `4 NCAs en 'Chicken Run Eggstraction.xci'`).
     - `Loader` reutilizó su sesión `fsp-srv` y montó `ExeFS` (`type=0`, `rc=0x0`, líneas 388–423); `ns` montó `Logo` (`type=2`, `rc=0x0`); y el juego abrió su `RomFS` con `fsp-srv 200 OpenDataStorageByCurrentProcess(cli=0x01001CD02327C000) -> rc=0x0 (VGC-NATIVE)` (líneas 438–443).
- **Despliegue adicional realizado sin alterar `package3` ni `vgc_debug.log`:**
  - Copiado `SD_card_root\switch\xci_loader\xci_loader.nro` (UI v3.0 Galería de Carátulas) a `F:\switch\xci_loader\xci_loader.nro` con SHA-256 verificado idéntico (`f6958aa61e9e23f20f8371ff23f31a9530b9480bf919fb72e8cde2ab95fee8c4`).
- **Estado:** **FASE A + FASE B 100 % VALIDADAS EN CONSOLA REAL (Switch Mariko V2, FW `23.0.1`, Atmosphère `1.12.2`).** Listo para probar la nueva UI v3.0 con carátulas reales en Prueba 15.

---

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

### C-19 — Reactivación de Mission Control (`v0.16.1`, FW `23.0.1`) y Ultrahand (`nx-ovlloader v2.0.3`) en `SD_card_root\` y `F:\` (2026-11-24 22:35)
- **Componente:** `atmosphere/contents/010000000000bd00/`, `atmosphere/exefs_patches/{bluetooth_patches,btm_patches,hid_patches}/`, `config/MissionControl/` y `atmosphere/contents/420000000007E51A/flags/boot2.flag`.
- **Cambios aplicados (sin alterar `package3`, `system_settings.ini`, `4200000000000562` ni `xci_loader*.nro`):**
  1. **Mission Control `v0.16.1-master-47e5d82e` oficial (`ndeadly/MissionControl`, soporte nativo Horizon OS `23.0.1` / Atmosphère `1.12.2`):**
     - Instalado en `SD_card_root\` y `F:\`: `atmosphere/contents/010000000000bd00/exefs.nsp` (`195,248 B`, `SHA256: d80fcff737b077caf8df6ad63ca05d752b2f5c9c40995c5e6d44adcc73a0d9e1`, `boot2.flag=True`), `mitm.lst`, `toolbox.json`, `bluetooth_patches` (`33` IPS), `btm_patches` (`31` IPS), `hid_patches` (`27` IPS) y `config/MissionControl/missioncontrol.ini.template`.
  2. **Ultrahand / `nx-ovlloader v2.0.3` (`420000000007E51A`, `exefs.nsp = 24,880 B`):**
     - Recreado `atmosphere/contents/420000000007E51A/flags/boot2.flag` tanto en `SD_card_root\` como en `F:\`.
     - Verificado que `F:\config\ultrahand\config.ini` **no** contiene `custom_overlay_memory_MB=10` (mantiene consumo seguro en `pool_partition = 2` junto al sysmódulo `4200000000000562` de `896 KB`).
- **Verificación final en `F:\`:**
  - Sysmódulos activos (`boot2.flag=True`): `010000000000bd00` (Mission Control `v0.16.1`), `420000000007E51A` (`nx-ovlloader v2.0.3` / Ultrahand), `4200000000000562` (XCI Loader) y `420000000000000B` (`sys-patch`).
  - Binarios intactos en `F:\`: `package3` (`54dbc24dc4b75a16...`), `4200000000000562\exefs.nsp` (`be2231c2b2414e87...`), `xci_loader.nro` (`48cc310cf41a67a5...`).
- **Estado:** Instalado, sincronizado y verificado con SHA-256 idéntico entre `SD_card_root\` y `F:\`; validado en consola en Prueba 16 (arranque limpio con `HOS 23.0.1`, `0` fatal reports, banner `SYSMODULO XCI LOADER OK`).

---

### C-20 / E-19 — Prueba 16 (SSD USB con múltiples Super-XCI): Fix de Soporte BKTR (`CreateWithPatch`) en `fs.mitm`, HFS0 `512` archivos (`Smash Bros 94 DLC`), Clave Única de Caché de Carátulas y Reintentos en `vgc_cmd.bin` (2026-11-25 07:28)
- **Componentes:**
  - `atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.hpp`, `fsmitm_vgc.cpp` y `fs_mitm_service.cpp` → `ams_mitm.kip` → `atmosphere/package3`
  - `src_xci_loader/common/vgc_core.h` y `vgc_core.c`
  - `src_xci_loader/app_v2/vgc_v2_data.c` → `xci_loader_v2.nro` (`v2.1.0`)
  - `src_xci_loader/app/main.c` → `xci_loader.nro` (`v3.2.0`)
  - `src_xci_loader/sysmodule/main.c` (enlazado con nuevo `vgc_core.c`) → `atmosphere/contents/4200000000000562/exefs.nsp`
- **Síntoma y evidencia de logs (`F:\atmosphere\logs\vgc_debug.log`, `1,720` líneas + `F:\atmosphere\crash_reports\` + auditoría directa de `D:\games\`):**
  1. **Arranque y USB:** Mission Control `v0.16.1`, Ultrahand `v2.0.3` y el sysmódulo arrancaron limpios (`0` `fatal_reports`). El SSD USB `KXG60ZNV 256G KIOXIA` (`238.4 GB`, `exFAT`) se montó correctamente y detectó los **12 archivos `.xci`** de `D:\games` (el archivo 13 de la carpeta es `Super Mario Odyssey [0100000000010800][v393216].nsp`, un update `.nsp` ignorado correctamente por el escáner `.xci`).
  2. **Carátula/nombre repetido 10 veces:** Los 10 Super-XCI fusionados `(1G+1U)` / `(1G+1U+1D)` / `(1G+1U+94D)` comparten la misma cabecera plantilla `package_id = 0x66A9C5A9C0F45087`. Como `covers/%016llX.vgcc` usaba solo `package_id`, los 9 juegos siguientes leyeron el caché de *Super Mario Bros. Wonder* y sobrescribieron su título, `TitleID`, versión y carátula.
  3. **Crash en juegos Super-XCI `(1G+1U)` al ejecutarlos:**
     - *Animal Crossing: New Horizons* (`01006F8002326000`, `01795583764_01006f8002326000.log`): `Loader` cargó el ExeFS del **Patch NCA** (`4ec63065...nca`, `dist=0, kgen=11`, `CreateProcess OK nsos=4`), pero `fs.mitm cmd 200` (`FindNcaInMountedXci`) devolvió el **Base `v1.0.0`** (`80cbc793...nca`, `dist=1, kgen=10`) sin aplicar el parche BKTR → `2168-0002 Data Abort` en `0x0` (hilo `UILoad`).
     - *Super Mario 3D World + Bowser's Fury* (`010028600EBDA000`, `01795583821_010028600ebda000.log`): mismo fallo (`Loader` abrió Patch `20b52065...nca`, `cmd 200` sirvió Base `1b9ff161...nca` sin BKTR) → `2168-0002 Data Abort` en `0x0` (`Game.nss + 0x8a140c`).
     - En contraste, *Kirby's Return to Dream Land Deluxe `[v0]`* (XCI simple de 1 Program NCA) y *Super Mario Bros. Wonder* (que cayó al fallback `cmd 7` abriendo Base+Base) arrancaron sin crash.
  4. **Fallo puntual en `vgc_cmd.bin` (`L1305`):** Al montar *Super Mario Party Jamboree*, `fopen("vgc_cmd.bin", "wb")` falló sin reintento (`No se pudo escribir vgc_cmd.bin`), provocando timeout de `vgc_status.bin` y escritura directa de `vgc_mounted.bin` sin pulsar `GPIO 15` ni desmontar el juego previo (`KOF '98`), por lo que `ns` ignoró el cambio.
  5. **Límite HFS0 superado en *Super Smash Bros. Ultimate `(1G+1U+94D)`*:** La auditoría de `D:\games` reveló que su partición `secure` contiene **`198` archivos** y una tabla de cadenas de **`8,304` bytes**, superando los límites previos de `64` archivos / `4,096 B` en `vgc_core` y `64`/`128` archivos (`4 KB`/`8 KB`) en `fsmitm_vgc.cpp`.
- **Solución aplicada:**
  1. **Soporte nativo BKTR (Base + Patch Program NCA) en `fs.mitm` (`fsmitm_vgc.hpp/.cpp`, `fs_mitm_service.cpp`):**
     - Ampliados los límites HFS0 a **`512` archivos** y **`32 KB` (`0x8000`)** de tabla de cadenas con buffers dinámicos en heap (`std::vector`) en `FindFileInHfs0Partition`, `TryResolveSealedTitleKeyFromMountedXci` y `EnsureMountedXciNcaIndexLocked`.
     - `EnsureMountedXciNcaIndexLocked` ahora inspecciona `NcaFsHeaderReader` de sección `1` (`RomFS`) en cada Program NCA para distinguir NCAs Base de NCAs Patch BKTR (`HasIndirectTable() || HasAesCtrExTable()`) y detectar sección `Logo` (`HasFsInfo(2)`).
     - Añadidas `FindProgramNcaPairInMountedXci()`, `OpenVirtualNcaFileSystemWithOptionalPatch()` y `OpenVirtualNcaDataStorageWithOptionalPatch()`, que invocan **`StorageOnNcaCreator::CreateWithPatch(base_reader, patch_reader, fs_index)`** (`ams::fssystem`) cuando el Super-XCI contiene Base + Patch (y detección automática BKTR también en llamadas por ruta `cmd 8/10/206/213`), manteniendo consistencia entre `cmd 7` (`ExeFS`/`Code`), `cmd 9`, `cmd 200/201/204/205` (`RomFS`) y `cmd 210/211/212` (`BatchRead`), mientras `Logo` (`type=2`) prioriza siempre el NCA Base.
  2. **Soporte HFS0 `512` archivos y clave de caché libre de colisiones en `vgc_core.h/.c`, `vgc_v2_data.c` y `app/main.c`:**
     - `VgcPartitionInfo::files` pasó a asignarse dinámicamente en heap en `vgcOpen()` y liberarse en `vgcClose()` (subiendo el límite a `VGC_MAX_SECURE_FILES = 512` y `VGC_MAX_SECURE_STRTAB = 32768` mientras reduce `sizeof(VgcContext)` de `~75 KB` a `~9 KB`).
     - Implementada `vgcComputeContentCacheKey(ctx)` (FNV-1a 64-bit sobre `package_id`, `total_xci_size`, `root_hfs0_hash`, `initial_data_hash` y listado de archivos de `secure`). Ambas apps (v1 y v2) ahora guardan y consultan portadas como `sdmc:/atmosphere/vgc_cache/covers/K%016llX.vgcc` compartiendo la misma caché sin colisiones.
     - En `vgc_v2_data.c`: elevado `emb_dlc_seen` de `64` a `256` (para los `94` DLC de Smash Bros Ultimate), omitido el montaje `ContentControl` sobre NCAs de DLC en v1/v2, y en `vgcCacheMetadataNcas()` omitidos los NCAs de DLC `< 256 KB` en Super-XCIs con `> 32` archivos (evitando ~94 copias innecesarias en SD al montar).
  3. **Escritura atómica con reintentos en `vgc_cmd.bin` (`vgc_v2_data.c` y `app/main.c`):**
     - Implementada `writeCommandPacketAtomicWithRetry()` (`vgc_cmd.tmp` → `fflush`/`fclose` → `rename` con respaldo directo y hasta `10` reintentos espaciados `25 ms`), ampliando la espera de `vgc_status.bin` de `2.5 s` a `4.0 s`.
- **Binarios recompilados, verificados y sincronizados (`SD_card_root\` y `F:\` con SHA-256 idéntico):**
  - `ams_mitm.kip` (`507,472 B`): `SHA256 7228b9ea70f0aeff49d43983d5270c19eb20f548e03e93b4f5b0fc2a9191ddeb`
  - `atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`): `SHA256 136cd95e262233f6cb42096bb80a5201c774a4ad3accbd0eaec0d06b76df8c1b`
  - `atmosphere\contents\4200000000000562\exefs.nsp` (`128,377 B`): `SHA256 6f22ca0e29df98b04be09aeb795c67f7e959a2ccf028a0e24e13538186bbd72f`
  - `switch\xci_loader_v2\xci_loader_v2.nro` (`493,947 B`, NACP `v2.1.0`): `SHA256 c88b6886dccfd9baecc1d352dae5d11144462e232babf8f5b574401803cb2006`
  - `switch\xci_loader\xci_loader.nro` (`310,029 B`, NACP `v3.2.0`): `SHA256 27f1e7ad18e845c0c3ea7fad3c6d14760c3c5bc39b9905edb27d49475fdf7deb`
- **Limpieza en `F:\`:** Eliminados los 27 logs/reportes antiguos, los `.vgcc` obsoletos con colisión de `F:\atmosphere\vgc_cache\covers\` y cualquier archivo temporal de estado; verificados `boot2.flag` activos (`4200000000000562`, `010000000000bd00`, `420000000007E51A`), `0` KIPs sueltos y `fusee.bin` oficial (`112,160 B`).
- **Estado:** Compilado, empaquetado, sincronizado y verificado bit a bit en `SD_card_root\` y `F:\`; **validado en consola en Prueba 17** (14/14 carátulas únicas, `Smash Bros` con `94` DLCs, *Animal Crossing `(1G+1U)`* ejecutado con `bktr=1` y `0` crash reports).

---

### C-21 / E-20 — Prueba 17: Estabilización Integral de Hot-Swap (`ACK` Determinista de Expulsión con `ns`), Handles Monotónicos (`0x56474301+`), Identidad Única (`DeviceId`/`PackageId`), Supresión de Ruido `GPIO 15` y Consistencia `Loader`/`fs.mitm` (2026-11-25 08:57)
- **Componentes:**
  - `atmosfork/atmosphere/libraries/libstratosphere/source/fs/fs_code.cpp` y `fs_game_card.cpp` → `loader.kip`, `ncm.kip` y `ams_mitm.kip`
  - `atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.hpp`, `fsmitm_vgc.cpp` y `fs_mitm_service.cpp` → `ams_mitm.kip` → `atmosphere/package3`
  - `src_xci_loader/sysmodule/main.c` → `atmosphere/contents/4200000000000562/exefs.nsp`
  - `src_xci_loader/app_v2/vgc_v2_data.c` → `switch/xci_loader_v2/xci_loader_v2.nro` (`v2.1.0`)
  - `src_xci_loader/app/main.c` → `switch/xci_loader/xci_loader.nro` (`v3.2.1`)
- **Síntoma y evidencia de logs (`F:\atmosphere\logs\vgc_debug.log`, `1,088` líneas, `0` crash reports, `0` fatal reports):**
  1. **Montaje #1 (`L0078–L0321`, *Animal Crossing `(1G+1U)`* desde ranura vacía):** Funcionó al 100 % (`CreateWithPatch bktr=1`, `0` crashes).
  2. **Cambios consecutivos #2–#6 (*Mario Kart 8 Deluxe*, *Super Mario Party Jamboree*, retorno a *Animal Crossing*):**
     - **Cero consultas de expulsión de `ns` en los 5 hot-swaps (`L0386→L0388`, `L0533→L0535`, `L0682→L0684`, `L0839→L0841`, `L0982→L0989`):** En contraste con la desconexión USB final (`L1076–L1088`), donde `ns` abrió `DeviceOperator` 12 veces para completar el desmontaje, durante todos los hot-swaps `vgc_mounted.bin` se reescribió antes de que el watcher de `200 ms` + el debounce de `ns` llegaran a consultar `IsGameCardInserted -> false`.
     - **Handle y `DeviceId` idénticos en todos los juegos:** `GetGameCardHandle` devolvió siempre `0x56474301` y los 10 Super-XCI devolvieron el mismo `GetGameCardDeviceId` y `CardHeader.PackageId` (`0x66A9C5A9C0F45087`), manteniendo estado obsoleto en `ns`/`ncm`/`lr`.
     - **Pulso `GPIO 15` en mitad del montaje (`L0407`, `L0539`, `L0696`):** El sysmódulo pulsaba `GPIO 15 HIGH (50 ms) → LOW` *después* de escribir `vgc_mounted.bin`, mientras `VgcEventWatcherThreadFunc` seguía reenviando `PollRealEvent()` con ranura física vacía.
     - **Timeout de `vgc_status.bin` y truncado destructivo de `vgc_mounted.bin` (`L0564→L0616`, `L0985→L1058–L1065`):** `writeStatusFile()` usaba `fopen("wb")` sin reintento ni atomicidad; al fallar por bloqueo FAT32 contra el sondeo de `25 ms` de la app, el fallback ejecutaba `fopen("vgc_mounted.bin", "wb")`, truncándolo a `0 B` y disparando una expulsión espuria (`mounted=0` en `L1058`, `mounted=1` en `L1065`) al salir hacia Home.
     - **Caso específico *Mario Kart 8 Deluxe* (`0100152000022000`, `L0068`, `L0408–L0474`, `L0619–L0625`):** Además de sufrir los 4 fallos anteriores en todos sus montajes (#2, #3, #5), la consola ya tenía registrada/instalada la versión `v4.0.1` en SD/NAND (`L0068: base='v4.0.0' upd='v4.0.1'`), por lo que en Home Menu `qlaunch` resolvía el título desde SD/NAND y no desde `@GcS`, mientras `ns` solo leía el Control NCA del XCI (`aa46046f`) `2×` durante el montaje (`0×` en Home) y detenía el arranque tras `L0619–L0625` sin alcanzar `Loader`.
- **Solución aplicada:**
  1. **Handles dinámicos monotónicos (`0x56474301`, `0x56474302`, …) y rechazo limpio de handles obsoletos (`fsmitm_vgc.hpp/.cpp`, `fs_mitm_service.cpp`, `fs_code.cpp`, `sysmodule/main.c`):**
     - El sysmódulo incrementa `g_next_vgc_handle` en cada montaje dentro del rango `0x56474301..0x5647FFFF`.
     - `fs.mitm` (`cmd 30/31/1008`, `IDeviceOperator 202/203/205/206/211/219/220/222/224`, `OpenVgcRawNcaStorage` y formateo `@GcS%08x:/`) usa dinámicamente `GetActiveVirtualHandle(state)` y devuelve `ams::fs::ResultGameCardPreconditionViolation()` ante cualquier handle `0x5647xxxx` obsoleto (en vez de reenviarlo al `fs` real).
     - `fs_code.cpp` generaliza la detección de rutas VGC a cualquier `@Gc*5647xxxx:` mediante `IsVgcGameCardPath()`.
  2. **Identidad única por cartucho en `IDeviceOperator` (`fsmitm_vgc.cpp`):**
     - Implementada `ComputeUniqueVgcDeviceId()` (16 bytes deterministas derivados de `RootHfs0Hash` en `0x140`, ruta y offset/tamaño `secure`, con caché invalidada en cada transición) aplicada en `cmd 218 GetGameCardDeviceId` y `cmd 212 GetGameCardDeviceIdForProdCard`.
     - En `cmd 222 GetGameCardCardHeader`, si `PackageId` (`0x110..0x117`) es `0` o el valor plantilla compartido de NSCB (`0x66A9C5A9C0F45087`), se parchea en memoria con los 8 bytes únicos derivados del `RootHfs0Hash` (preservando intactos los dumps 1:1 genuinos).
     - En `cmd 224 GetGameCardApplicationIdList`, ahora se devuelve la lista real de Application IDs detectados en el índice NCA del XCI montado en lugar de `count=0`.
  3. **Handshake determinista de expulsión con `ns` y supresión de ruido `GPIO 15` (`fsmitm_vgc.cpp` + `sysmodule/main.c`):**
     - Bajado el periodo del watcher `VgcEventWatcherThreadFunc` de `200 ms` a `50 ms`; en cada transición (`mounted=0`, `mounted=1`, cambio de ruta o handle) se invalidan índice NCA, caché de TitleKeys y caché de `DeviceId`.
     - Al pasar `mounted=1 → 0`, `fs.mitm` activa `g_vgc_eject_pending` (con expiración automática a los `3 s` para conservar compatibilidad con cartuchos físicos reales) y `IsGameCardInserted` responde `*out = false` directamente escribiendo `/atmosphere/vgc_eject_ack.flag`.
     - Añadido `VirtualGameCardEventNotifier::DrainRealEvent()`: mientras haya un VGC montado o en expulsión, se drenan y descartan eventos hardware de `m_real_event` para que `GPIO 15` / Lotus nunca interrumpan a `ns`.
     - En `sysmodule/main.c`: `performCleanEjection(true)` comprueba tanto `g_mounted` como la presencia de `vgc_mounted.bin`, espera activamente hasta `2000 ms` el `vgc_eject_ack.flag` de `ns/fs.mitm` y aplica `600 ms` de estabilización para el cierre de `NCM`/`LR`/`qlaunch`. Además, `vgcSysmoduleSimulateInsertion()` (`GPIO 15`) ahora se ejecuta **antes** de escribir `vgc_mounted.bin` (nunca durante el montaje de `ns`), con pausa de `150 ms` antes de confirmar `vgc_status.bin`.
  4. **Comunicación atómica libre de truncados (`sysmodule/main.c`, `vgc_v2_data.c`, `app/main.c`):**
     - `writeBinaryFileAtomicWithRetry()` (12 reintentos × `25 ms`, `*.tmp` → `rename`) aplicado tanto a `vgc_status.bin` como a `vgc_mounted.bin` en el sysmódulo.
     - Ambas apps (v1 y v2) esperan hasta `8.0 s` (`160 × 50 ms`) validando `strcasecmp(sp.xci_path, path) == 0`, detectan `sp.status == 0` como error inmediato, **nunca sobrescriben ni truncan `vgc_mounted.bin`** en caso de timeout si ya coincide con el XCI solicitado (y usan escritura atómica si el sysmódulo no está presente), y delegan el desmontaje (`Y`) limpiamente al sysmódulo para ejecutar el handshake con `ns`.
  5. **Coherencia ExeFS ↔ RomFS ante updates instalados en SD (`fs_code.cpp` + `fs_game_card.cpp`):**
     - En `OpenCodeFileSystemImpl`, cuando `storage_id == StorageId::GameCard` y `lr` devuelve `@SdCardContent://...` (p. ej. update `v4.0.1` en SD sobre Super-XCI `v4.0.0`), `OpenCodeFileSystemWithPatchViaFreshFsp` comprueba si `/atmosphere/vgc_mounted.bin` está activo y prioriza `fs.mitm cmd 7` antes de `fsp-ldr` para garantizar coincidencia exacta entre ExeFS y RomFS BKTR (sin impacto en cartuchos físicos reales).
- **Binarios recompilados (0 errores, 0 advertencias en archivos modificados), empaquetados desde `package3` oficial `1.12.2-master-4e3f37038` y verificados bit a bit entre `SD_card_root\` y `F:\`:**
  - `loader.kip` (`213,004 B`): `SHA256 47fb3eb93a44462f105b3a408ca36ca0d03ed1ecba1f70f359bec632459402a3`
  - `ncm.kip` (`212,044 B`): `SHA256 ba1c9716ba6e61a731d8312029f373352d0520a530a5d9427dffdfcf2055ed81`
  - `sm.kip` (`32,200 B`): `SHA256 89cf706ab4e202e07338206e6d8761589863704aaf563735fc6c19a14b980227`
  - `ams_mitm.kip` (`510,428 B`): `SHA256 4286ec225c8e52395a8c61087ba11ace0e27ded627b6f27b22a3f712652f1770`
  - `atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`): `SHA256 71b353958b5379cf16b02f2f12ee54a602eab13d3884f380e052430245bd06a7`
  - `atmosphere\contents\4200000000000562\exefs.nsp` (`128,809 B`): `SHA256 d7f5ca0a919f890c64a873931d72a97f5934b8dd58e2da104ab082b9650f47b8`
  - `switch\xci_loader_v2\xci_loader_v2.nro` (`493,947 B`, NACP `v2.1.0`): `SHA256 66ddb6419e0be9bc6d6f2a94aa5d840a03d596ebf54262e3c56471e3662df586`
  - `switch\xci_loader\xci_loader.nro` (`310,029 B`, NACP `v3.2.1`): `SHA256 0a3297a9cc4c60e80278548a99b74bbab7f814d9e5ac297f44f4a43e677867ac`
- **Verificación de invariantes en `F:\` (sin tocar ni eliminar archivos ajenos):** `0` KIPs en `F:\atmosphere\kips\`, `fusee.bin` oficial (`112,160 B`), `boot2.flag=True` en `4200000000000562`, `010000000000bd00`, `420000000007E51A` y `420000000000000B`, y las `14` carátulas `K*.vgcc` preservadas intactas.
- **Estado:** Validado parcialmente en Prueba 18 (`0` timeouts de `vgc_status.bin`, handles monotónicos `0x56474301 → 0x56474302 → 0x56474303` e identidades `DeviceId`/`PackageId` únicas operando correctamente); los fallos residuales de Prueba 18 fueron diagnosticados y corregidos en **C-22 / E-21**.

---

### C-22 / E-21 — Prueba 18: ACK Real de Expulsión por Cierre GameCard FS (`ncm`/`ns`), Invalidación de Handles en `VirtualGameCardStorage`, Soporte DLC/Patch en `GetRightsId` (`cmd 606`), `GPIO 15` Estricto Neutro y Reducción de Contención SD/USB (2026-11-25 10:05)
- **Componentes:**
  - `atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.hpp`, `fsmitm_vgc.cpp` y `fs_mitm_service.cpp` → `ams_mitm.kip`
  - `atmosfork/atmosphere/libraries/libstratosphere/source/fs/fs_game_card.cpp` y `ncm/ncm_content_manager_impl.cpp` → `ncm.kip` y `loader.kip` → `atmosphere/package3`
  - `src_xci_loader/sysmodule/main.c` → `atmosphere/contents/4200000000000562/exefs.nsp`
  - `src_xci_loader/app_v2/vgc_v2_data.c` → `switch/xci_loader_v2/xci_loader_v2.nro` (`v2.1.0`)
- **Síntoma y evidencia de logs (`F:\atmosphere\logs\vgc_debug.log`, `476` líneas, `58,099 B`, `0` crash reports, `0` fatal reports, `0` nuevos erpt):**
  1. **Avances validados de `C-21`:** `0` timeouts de `vgc_status.bin`, `0` truncados de `vgc_mounted.bin`, handles monotónicos (`0x56474301` → `0x56474302` → `0x56474303`) y `DeviceId`/`PackageId` únicos distintos en los 3 juegos (*Animal Crossing*, *Mario Kart 8 Deluxe* y *Super Mario Party Jamboree*).
  2. **Fallo de ACK en ambos hot-swaps (`L276–L279`, `L421–L424`):** En los 2 cambios consecutivos, el sysmódulo imprimió `[SYSMODULE][AVISO] Sin ACK de expulsion de ns tras 2000 ms` desperdiciando `2.6 s` cada vez. El análisis transversal de 14 transiciones en Pruebas 16–18 demostró que `ns` implementa una **máquina de 2 estados** sobre `GameCardDetectionEvent`: cuando está en estado `Inserted` y recibe la señal `mounted=0`, **no consulta `IsGameCardInserted` (`cmd 200`)**, sino que ejecuta directamente el desmontaje (`ncm::InactivateContentStorage(GameCard)` → `fs::Unmount` → cierre del `OpenGameCardFileSystem` abierto por `ncm`, seguido de `ncm::InactivateContentMetaDatabase(GameCard)`).
  3. **Fallo de inicio en *Mario Kart 8 Deluxe `(1G+1U+1D)`* (`0100152000022000`, `L283–L366`):** Aunque `ns` y `ncm` montaron `0x56474302` con `rc=0x0` en los 3 CNMT (`43fc05c2` Patch, `1fa7f203` DLC `0100152000023001`, `4ab8e162` Base), `FsMitmService::GetRightsId` (`cmd 606`) únicamente buscaba NCAs con `ContentType::Program` (`fs_mitm_service.cpp:971`), fallando en DLC (`PublicData`) y Patch IDs (`...800`) y reenviando la petición al `fs` real sin cartucho físico. Además, la consola reportó `upd='v4.0.1'` (`inst_upd=1`) instalado frente a `v4.0.0` en el XCI sin volcar todavía el detalle `NsApplicationRecord` / `NsApplicationContentMetaStatus` / `NCM` de SD/NAND.
  4. **Corte abrupto en el 3.er montaje (*Jamboree*, `L471–L476`) y contención innecesaria de SD/USB:** `VgcOnUnhandledMitmCommand` abría y leía `/atmosphere/vgc_mounted.bin` en la microSD en *cada* comando no manejado de `fsp-srv` en todas las sesiones; `VgcLog()` retenía `g_vgc_log_lock` hasta `50 ms` en hilos trabajadores IPC; `OpenDataStorageByCurrentProcess` (`cmd 200`) ejecutaba el escaneo USB completo de 12 NCAs cuando `hbmenu` (`IsHbl()`) se reabría (`L213`, `L366`); y el sysmódulo seguía pulsando `GPIO 15` físicamente despertando al driver Lotus de la ranura vacía.
- **Solución aplicada:**
  1. **ACK real de expulsión al cerrar GameCard FS + estado atómico sin E/S SD (`fsmitm_vgc.hpp/.cpp`, `fs_mitm_service.cpp`):**
     - Añadidos `g_active_vgc_handle`, `g_ejecting_vgc_handle`, `g_vgc_eject_ack_written`, `IsVirtualGameCardActiveFast()`, `IsVgcEjectPending()`, `SyncActiveVirtualHandle()` y `NotifyGameCardFileSystemClosed(cli_pid, handle, part)`.
     - En `OpenGameCardFileSystem` (`cmd 31`), `SetAnchoredVirtualFileSystemWithCloseHook()` engancha el destructor del ancla remota para notificar el cierre: cuando `Ncm` (`0x0100000000000002`) o `Ns` (`0x010000000000001F`) cierra el `OpenGameCardFileSystem` durante la expulsión, `fs.mitm` publica `/atmosphere/vgc_eject_ack.flag` al instante (manteniendo `IsGameCardInserted -> false` como respaldo secundario).
     - `VirtualGameCardStorage` ahora recibe `bound_handle` en `cmd 30`, `cmd 31` y `OpenVgcRawNcaStorage`, rechazando cualquier `Read()` posterior a la expulsión con `ams::fs::ResultGameCardPreconditionViolation()`.
     - En `VgcEventWatcherThreadFunc`: soporte de swap directo en 2 fases (Fase 1 expulsión + espera de cierre NCM, Fase 2 montaje del nuevo handle), registro de `notifiers=%zu` y ventana `g_vgc_eject_pending` extendida a `6 s` (`120 × 50 ms`).
  2. **Soporte completo de DLC (`PublicData`/`Data`) y Patch (`Meta`/`...800`) en `GetRightsId` (`cmd 606`) (`fsmitm_vgc.hpp/.cpp`, `fs_mitm_service.cpp`):**
     - Implementada `FindAnyNcaInMountedXci()` (busca `Program`, `PublicData`, `Data`, `Control`, `Meta`, `Manual` y fallback a Base ID para Patch IDs `...800`) aplicada en `FsMitmService::GetRightsId` (`cmd 606`), más trazas `[mitm][WARN] ... MISS` en `cmd 606` y `cmd 202` (`OpenDataStorageByDataId`) cuando `storage_id == StorageId::GameCard`.
  3. **Eliminación de contención SD/USB y marcas de tiempo en todo el CFW (`fsmitm_vgc.cpp`, `fs_mitm_service.cpp`, `fs_game_card.cpp`, `ncm_content_manager_impl.cpp`):**
     - `VgcOnUnhandledMitmCommand` usa ahora comprobación atómica lock-free (`IsVirtualGameCardActiveFast() || IsVgcEjectPending()`, cero E/S SD) y cubre también la ventana de expulsión.
     - `OpenDataFileSystemByCurrentProcess` (`cmd 2`), `OpenDataStorageByCurrentProcess` (`cmd 200`) y `cmd 210` omiten el escaneo VGC cuando `m_client_info.override_status.IsHbl()` es verdadero (`hbmenu`).
     - `VgcLog()`, `NcmDiagLog()` y `VgcLoaderDiagLog()` añaden marca de tiempo `[tick]` (`os::GetSystemTick()`), buffer `320 B`, mutex dedicado y reintentos acotados (`4 × 3 ms` máx.) para no bloquear hilos IPC.
     - Añadidas trazas `[ncm][DIAG]` en `ncm_content_manager_impl.cpp` para `InactivateContentStorage(GameCard)`, `ActivateContentMetaDatabase(GameCard)` e `InactivateContentMetaDatabase(GameCard)`.
  4. **`GPIO 15` estrictamente neutro en sysmódulo (`src_xci_loader/sysmodule/main.c`) y diagnóstico `ns`/`ncm` en `xci_loader_v2` (`src_xci_loader/app_v2/vgc_v2_data.c`):**
     - Eliminado el pulso físico `GPIO 15` (`OUTPUT HIGH/LOW`) durante montaje y expulsión VGC (manteniendo `GPIO 15` en `INPUT` neutro desde el arranque para no despertar al driver Lotus ni desincronizar `ns`), ajustando la espera post-ACK a `400 ms` y el toast OSD de montaje a `2200 ms`.
     - En `vgc_v2_data.c`: añadido volcado diagnóstico `[XCI-APP-V2][NCM-DIAG]` (detectando tanto `Application` base instalada como `Patch` en SD/NAND) y `[XCI-APP-V2][NS-DIAG]` (`NsApplicationRecord` + `NsApplicationContentMetaStatus`) para confirmar al instante el estado exacto de *Mario Kart 8 Deluxe* (`0100152000022000`) y demás títulos en la consola.
- **Binarios recompilados (0 errores, 0 advertencias en archivos modificados), empaquetados desde `package3` oficial `1.12.2-master-4e3f37038` y verificados bit a bit entre `SD_card_root\` y `F:\`:**
  - `loader.kip` (`213,204 B`): `SHA256 fe209b3e46c270f7d03f868b4b460219a05c71b9dbb6f1c2e2e4c31402ed3d74`
  - `ncm.kip` (`212,400 B`): `SHA256 e9da8cf7c78b0a291921d960bcf54a3cdf1403a3ec24ad9397648b330b50d97b`
  - `sm.kip` (`32,200 B`): `SHA256 89cf706ab4e202e07338206e6d8761589863704aaf563735fc6c19a14b980227`
  - `ams_mitm.kip` (`512,128 B`): `SHA256 00b1126237cb21b872804d71926eae2559c35ac57192a778fff93eeb6bc90aa1`
  - `atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`): `SHA256 a50b51d985394212ce288e2cac3a74035f9ce20b1fd6049a9333ac5c96944ad6`
  - `atmosphere\contents\4200000000000562\exefs.nsp` (`128,674 B`): `SHA256 0cd9f0d42cddaacdcf37a928127a3bc9a5a5359f71f2b66e46f086dc7170d15b`
  - `switch\xci_loader_v2\xci_loader_v2.nro` (`493,947 B`, NACP `v2.1.0`): `SHA256 7a0bbe62ca12b341d5843531f6b88a9f10df65335f0c5ef2ee9835dbc3847734`
  - `switch\xci_loader\xci_loader.nro` (`310,029 B`, NACP `v3.2.1`, sin cambios): `SHA256 0a3297a9cc4c60e80278548a99b74bbab7f814d9e5ac297f44f4a43e677867ac`
- **Limpieza e invariantes verificados en `F:\`:** Eliminados `vgc_debug.log`, `vgc_mounted.bin` y `vgc_status.bin` previos; confirmados `0` KIPs en `F:\atmosphere\kips\`, `fusee.bin` oficial (`112,160 B`), `boot2.flag=True` en `4200000000000562`, `010000000000bd00`, `420000000007E51A` y `420000000000000B`, y las `14` carátulas `K*.vgcc` intactas.
- **Estado:** Validado en Pruebas 19A/19B (`ACK` real en `25–50 ms`, *Animal Crossing `(1G+1U)`* y *MK8 `base.xci`* arrancan OK; el fallo `2016-0375` en Super-XCIs con `Update HtmlDoc` pasa a **C-23 / E-22**).

---

### C-23 / E-22 — Pruebas 19A/19B: Aislamiento de Error `2016-0375` (`ns`) en Super-XCI con `Update HtmlDoc` e Instrumentación Quirúrgica en `fs.mitm` (`GCFS`) y `ncm` (`GC-CS`/`GC-DB`) (2026-11-25 14:37)
- **Componentes:**
  - `atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp` → `ams_mitm.kip`
  - `atmosfork/atmosphere/libraries/libstratosphere/source/ncm/ncm_content_manager_impl.cpp`, `ncm_content_meta_database_impl_base.hpp`, `ncm_content_meta_database_impl.hpp/.cpp`, `ncm_on_memory_content_meta_database_impl.hpp/.cpp`, `ncm_read_only_content_storage_impl.cpp` → `ncm.kip`
  - `tools/repack_package3_vgc.py` → `SD_card_root/atmosphere/package3` y `F:\atmosphere\package3`
- **Síntoma y evidencia de logs (`F:\atmosphere\logs\vgc_debug.log` 11:56 `385` líneas + 14:22 `263` líneas; `F:\atmosphere\vgc_cache\`):**
  1. **Avances validados de `C-22`:** Hot-swap y expulsión limpia con ACK determinista en `25–50 ms` (`InactivateContentMetaDatabase` + `InactivateContentStorage` + `Expulsion confirmada por cierre GameCard FS`), `0` crashes del CFW/juegos, *Mario Kart 8 Deluxe `base.xci`* y *Animal Crossing `(1G+1U)`* arrancan y corren normalmente.
  2. **Error `2016-0375` (`Module 16 = ns`, Desc `375`, `0x2EE10`) reproducido idénticamente en 3 Super-XCI:**
     - *Mario Kart 8 Deluxe `(1G+1U)`* (`0100152000022000`, `v4.0.0`, `L206–L222`)
     - *SUPER MARIO ODYSSEY `(1G+1U)`* (`0100000000010000`, `v1.4.1`, `L370–L378`)
     - *Mario Strikers: Battle League `(1G+1U)`* (`010019401051C000`, `v1.3.2`, `L217–L225`)
     - En los 3 casos el montaje en `ns`/`ncm` completa con `rc=0x0`, pero al pulsar `(A)` en Home Menu `ns` ejecuta `2×` `OpenDeviceOperator → GetGameCardHandle → OpenGameCardFileSystem(part=2 'secure') → CloseGameCardFileSystem` (`3–12 ms`) y aborta inmediatamente con `2016-0375` antes del selector de perfil (`cmd_id=80`) y antes de `Loader`.
  3. **Hipótesis descartadas por *Mario Strikers `(1G+1U)`* (`vgc_cache` verificado con SHA-256 y descifrado de CNMTs/NCAs):**
     - **Descartado `-n` / `DeltaFragment` ausentes:** *Mario Strikers* incluye los **5 `DeltaFragment` presentes** en `secure` (`197fba27`, `c3e1896b`, `6797ba48`, `6e757c22`, `621a20f4`, todos `match=True`) y aun así produce el mismo fallo.
     - **Descartado exFAT `extents=2`:** *Mario Strikers* tiene `extents=1` contiguo.
     - **Descartado FW 20+ / `ProperProgramExists` (`attr=0x08`):** *Mario Strikers* es `Meta SDK 15.3.0.0`, `RSV 16.0.0`, `attr=0x0`.
     - **Único rasgo común 100 % exclusivo de los 3 títulos fallidos frente a los 3 Super-XCI funcionales (*Animal Crossing*, *3D World*, *Wonder*):** presencia de un **`Update HtmlDoc` (`ContentType = 4 / Manual`, `NCA ct=3`, `enc=4 BKTR`, titlerights eliminados)** (`d6b077ff` en MK8, `0fa378c4` en Odyssey, `dbc851e0` en Strikers).
- **Cambios aplicados (instrumentación diagnóstica sin alterar el comportamiento funcional):**
  1. **`fs_mitm_service.cpp` (`VgcTracingFileSystem`, `VgcTracingFile`, `VgcTracingDirectory`):** envuelve el `Sha256PartitionFileSystem` devuelto por `OpenGameCardFileSystem(part=2 'secure')` únicamente para `Ns` (`0x1F`) y `Ncm` (`0x02`), registrando con prefijo `[mitm][GCFS]` cada `GetEntryType`, `OpenFile`, `OpenDir`, `DirRead`, `DirCount`, `FileGetSize`, `FileRead` (primeras 3 lecturas por archivo o cualquier error + primeros 4 bytes), `FileOpRange` fallido y `QueryEntry`.
  2. **`ncm` (`ReadOnlyContentStorageImpl` + `ContentMetaDatabaseImpl` / `OnMemoryContentMetaDatabaseImpl` con flag `m_is_gamecard_diag` exclusivo para `StorageId::GameCard`):** registra `[ncm][GC-CS]` (`Has`, `GetPath`, `GetSize`, `ReadFile`) y `[ncm][GC-DB]` (`Set`, `Get`, `GetContentInfo`, `ListContentInfo`, `GetLatestKey`) para capturar en una sola prueba el archivo/operación y código `Result` exacto que precede a `2016-0375`.
- **Binarios recompilados (0 errores, 0 advertencias en archivos modificados), empaquetados desde `package3` oficial `1.12.2-master-4e3f37038` y verificados bit a bit entre `SD_card_root\` y `F:\`:**
  - `loader.kip` (`213,204 B`, sin cambios): `SHA256 fe209b3e46c270f7d03f868b4b460219a05c71b9dbb6f1c2e2e4c31402ed3d74`
  - `ncm.kip` (`213,408 B`): `SHA256 8653cb31fec0590f282f20a90ec45e750ae0b3ebbd0f8a25024a4e8aae6cf98d`
  - `sm.kip` (`32,200 B`, sin cambios): `SHA256 89cf706ab4e202e07338206e6d8761589863704aaf563735fc6c19a14b980227`
  - `ams_mitm.kip` (`514,164 B`): `SHA256 a773dd044334de21f6625a6827626531454983da5b2c427a8b2621fe59f3e590`
  - `atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`): `SHA256 b2fdf622ffa39543b9a4aef3aaef2acbd3eba827c4dde1a217aa7f7b61272624`
- **Limpieza e invariantes verificados en `F:\`:** Eliminados `vgc_debug.log` y `vgc_status.bin` previos; confirmados `0` KIPs sueltos en `F:\atmosphere\kips\`, `fusee.bin` oficial (`112,160 B`), y `boot2.flag=True` en `4200000000000562`, `010000000000bd00`, `420000000007E51A` y `420000000000000B`.
- **Estado:** Compilado, empaquetado y sincronizado bit a bit en `SD_card_root\` y `F:\`; ejecutado en Prueba 20 (reveló el congelamiento de dominio **E-23** en `L230` antes de llegar al arranque; refinado y corregido en **C-24 / E-23**).

---

### C-24 / E-23 — Prueba 20: Corrección de Congelamiento Silencioso por Colisión de `DomainObjectId` en `fs.mitm` (`L230`/`L476`), Corrección de Versión `v1.0.0 → v4.0.0`/`v1.4.2` en `xci_loader_v2`, Emparejamiento BKTR de `Manual/HtmlDoc` y Traza Selectiva de Arranque para `2016-0375` (2026-11-25 15:20)
- **Componentes:**
  - `atmosfork/atmosphere/libraries/libstratosphere/source/sf/cmif/sf_cmif_domain_manager.cpp` → `loader.kip`, `ncm.kip`, `ams_mitm.kip`
  - `atmosfork/atmosphere/libraries/libstratosphere/source/ncm/ncm_read_only_content_storage_impl.cpp` → `ncm.kip`
  - `atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp`, `fsmitm_vgc.hpp`, `fsmitm_vgc.cpp` → `ams_mitm.kip`
  - `src_xci_loader/app_v2/vgc_v2_data.c` → `switch/xci_loader_v2/xci_loader_v2.nro`
  - `tools/repack_package3_vgc.py` → `SD_card_root/atmosphere/package3` y `F:\atmosphere\package3`
- **Síntoma y evidencia de logs (`F:\atmosphere\logs\vgc_debug.log` Prueba 20 `230` líneas, `0` `fatal_reports`, `0` `crash_reports`; auditoría de los 11 `.xci` en `D:\games\` y cachés `K*.vgcc`):**
  1. **Congelamiento silencioso de la consola durante el montaje (`L230` en Prueba 20 y mismo patrón en `L476` de Prueba 18):**
     - Tras montar *Mario Kart 8 Deluxe `(1G+1U+1D)`* (`0x56474301`), `ns` abrió `OpenGameCardFileSystem(part=2 'secure')`, abrió el directorio raíz `OpenDir('/')` (`L200`) y, **mientras `OpenDir('/')` seguía abierto**, llamó a `OpenFileSystemWithId` (`L230`) para el 1.er CNMT (`43fc05c2...cnmt.nca`), deteniéndose el log y congelándose toda la consola sin crash report ni fatal report.
     - **Causa raíz exacta:** `FileSystemInterfaceAdapter` (`m_is_mitm_interface = false`) devolvía sus hijos `IFile`/`IDirectory` con `InvalidDomainObjectId`, provocando que `DomainServiceObjectProcessor::SetOutObjects()` → `ReserveIds()` → `EntryManager::AllocateEntry()` tomase un **ID de dominio bajo** recién liberado del inicio de `m_free_list` (el cual pertenecía previamente a una sesión real de `fsp-srv` y cuyo reaprovechamiento en `ams_mitm` el `fs` real desconocía). Al invocar `SetAnchoredVirtualFileSystem` en `L230`, el ancla `fsOpenSdCardFileSystemFwd(fwd, &anchor)` pidió un nuevo objeto al `fs` real y recibió exactamente ese mismo ID bajo `anchor.object_id`; al retornar a `SetOutObjects()` → `EntryManager::AllocateSpecificEntries()` (`sf_cmif_domain_manager.cpp:151`), se disparó `AMS_ABORT_UNLESS(entry->owner == nullptr)`. Dado que `ams_mitm` aloja `bpc-mitm` y en Mariko `bpc::RebootForFatalError()` no dispone de `reboot-to-payload`, la consola quedó congelada silenciosamente sin volcado.
  2. **Versión `v1.0.0` errónea en *Mario Kart 8 Deluxe* (y otros Super-XCI) en `XCI Loader v2`:**
     - Se verificó `D:\games\`: únicamente existe **un** archivo de MK8 — `Mario Kart 8 Deluxe [0100152000022000] [v1441792] (1G+1U+1D).xci` (`12,129,814,016 B`), el cual contiene Base `v1.0.0`, Update `v4.0.0` (`v1441792`) y DLC `v65536`. Su caché `K3B8FB2B2FA099839.vgcc` ya había guardado `ver='v4.0.0'`.
     - **Causa raíz doble en `vgc_v2_data.c`:**
       1. En `enrichCatalogWithInstalledUpdatesAndDlc()`, cuando `g->has_installed_update` era cierto sin ningún parche instalado en SD/NAND (`!got_patch_disp_ver[gi]`), la app consultaba `nsGetApplicationControlData2()`, recibía el NACP `v1.0.0` residual del `NsApplicationRecord` de MK8 y **sobreescribía `g->update_version` degradándolo de `"v4.0.0"` a `"v1.0.0"`**.
       2. En `extractControlNcaMetadataAndCover()`, la condición `is_patch_nca = (pid_low == 0x800)` era siempre `false` para los Control NCA (porque los Control NCA llevan siempre el `ProgramId` base terminado en `0x000`), por lo que en Super-XCI donde `Base` precede a `Update` (*Tears of the Kingdom `v1.4.2`*, *ACNH*, *3D World*, *Wonder*, *Jamboree*) la app omitía el Control NCA del parche y cacheaba `v1.0.0`.
  3. **Auditoría forense completa de los 11 `.xci` en `D:\games\` para `2016-0375`:**
     - Todos los SHA-256 de HFS0 (`root`, `update`, `normal`, `secure`, entradas) y `fs_header` de NCAs son `100 %` válidos en los títulos funcionales y en los 3 fallidos.
     - Solo **2 diferencias estructurales** separan a los 3 Super-XCI fallidos (*MK8*, *Odyssey*, *Strikers*) de los 3 funcionales (*Animal Crossing*, *3D World*, *Wonder*): (a) orden de CNMT **`PATCH` antes de `BASE`** en `secure` HFS0, y (b) presencia de **`Update HtmlDoc` (`ct=3`, `enc=4 BKTR`, `shaOk=False` contra hash del CNMT)**.
     - Control natural ya presente en `D:\games\`: *Breath of the Wild `[v1048576] (1G+1U).xci`* tiene **`PATCH` antes de `BASE`** **sin `Update HtmlDoc`**, lo que permitirá discriminar con certeza entre ambas causas en la Prueba 21.
- **Solución aplicada:**
  1. **Aislamiento total de IDs de dominio virtuales `0x3800..0x3FFF` (`sf_cmif_domain_manager.cpp` + `fs_mitm_service.cpp`):**
     - En `Domain::~Domain()` (`sf_cmif_domain_manager.cpp`): los destructores de objetos de dominio se ejecutan estrictamente **después** de `FreeEntry(entry)` moviendo `entry->object` a un temporal local.
     - En `EntryManager::FreeEntry()` (`sf_cmif_domain_manager.cpp`): las entradas con ID `>= 0x3800` (en dominios con `m_num_entries >= 0x4000`) se insertan al **final** (`push_back`) de `m_free_list`, impidiendo que `AllocateEntry()`/`ReserveIds()` robe IDs virtuales altos de VGC.
     - En `fs_mitm_service.cpp`: ampliado el rango virtual reservado a **`0x3800..0x3FFF` (2048 ranuras `< MaxDomainObjects = 0x4000`)**; implementados `VgcVirtualDomainFile`, `VgcVirtualDomainDirectory` y `VgcVirtualDomainFileSystem` (`MakeSharedFileSystem(..., false, true /* is_mitm_interface */)`) para asignar IDs altos `0x3800..0x3FFF` tanto a todo `IFileSystem` virtual VGC como a **todos sus hijos `IFile`/`IDirectory`**; actualizados `SetAnchoredVirtualFileSystemWithCloseHook`, `SetAnchoredVirtualStorage` y `SetAnchoredVirtualStorageForBatchRead` para asignar siempre del rango `0x3800..0x3FFF` primero (eliminando los IPCs de ancla `fsOpenSdCardFileSystemFwd`/`fsOpenBisStorageFwd` al `fs` real y cualquier colisión con IDs bajos).
  2. **Traza selectiva de arranque para `2016-0375` y emparejamiento BKTR de `Manual/HtmlDoc` (`fs_mitm_service.cpp`, `fsmitm_vgc.hpp/.cpp`, `ncm_read_only_content_storage_impl.cpp`):**
     - Reemplazada la traza ruidosa durante montaje por `trace_mode` selectivo en `OpenGameCardFileSystem(part=2 'secure')`: `trace_mode=1` en el 1.er open de `Ns` (montaje, sin spam de `DirRead`) y `Ncm`, y **`trace_mode=2`** a partir del 2.º open de `Ns` (verificación de arranque previa a `2016-0375`: `OpenDir`/`DirRead`/`GetEntryType`/`OpenFile`/`FileGetSize`/`FileRead`/`QueryEntry`).
     - Añadidos logs de fallo `[ncm][GC-CS]` en `GetRightsIdFromContentId` y `GetProgramId`.
     - En `fsmitm_vgc.hpp/.cpp`: guardado `file_size` en `CachedXciNcaEntry`, detección de `SectionHasBktrPatch(*reader, 0)` para `ContentType::Manual`, implementado `FindManualNcaPairInMountedXci()` (priorizando `HtmlDoc` grande `dist=1` frente a `LegalInfo`) y conectado en `OpenVirtualNcaFileSystem` y `OpenVirtualNcaDataStorage` para emparejar parches BKTR tanto de `Program` como de `Manual`.
  3. **Detección semántica y no degradable de versión en `XCI Loader v2` (`src_xci_loader/app_v2/vgc_v2_data.c`):**
     - Añadida bandera `VGC_CACHE_FLAG_META_V3` (`0x4000u`) para reescanear una única vez los `.vgcc` de Super-XCI antiguos y persistir la versión máxima detectada.
     - Añadido comparador semántico `compareVersionTags()`; `extractControlNcaMetadataAndCover()` inspecciona todos los Control NCA candidatos (`<= 8 MB`) sin descartar por `pid_low != 0x800` y conserva el mayor `display_version`.
     - `enrichCatalogWithInstalledUpdatesAndDlc()` solo actualiza `g->update_version` con parches `NCM` si la versión es `>=` a la actual, y únicamente consulta `nsGetApplicationControlData*` si existe un parche instalado real (`best_patch_valid[gi]`) o falta NACP (`!g->has_real_nacp`), prohibiendo degradar `g->update_version` (*MK8* conserva `v4.0.0`).
- **Binarios recompilados (0 errores, 0 advertencias nuevas), empaquetados desde `package3` oficial `1.12.2-master-4e3f37038` y verificados bit a bit entre `SD_card_root\` y `F:\`:**
  - `loader.kip` (`213,332 B`): `SHA256 693b8e4d6d761c401499b74c547382860970054f8977793421abed557328b160`
  - `ncm.kip` (`213,604 B`): `SHA256 e4eafc23f75183d86b48fd8c5bf20f18d03fdf5c8090ebb78a1fcedd90fc2d86`
  - `sm.kip` (`32,200 B`, sin cambios): `SHA256 89cf706ab4e202e07338206e6d8761589863704aaf563735fc6c19a14b980227`
  - `ams_mitm.kip` (`514,324 B`): `SHA256 15cc7fcc26c17490bb7ad02c172c634169d1b16a50d57d2114416ba51d6214db`
  - `atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`, `MATCH=True`): `SHA256 fbdf2dc345176bcf610a4139fe4046517cf279657f82c6dc33bb15bb4d6ad8ad`
  - `switch\xci_loader_v2\xci_loader_v2.nro` (`498,043 B`, `MATCH=True`): `SHA256 52bb1a6b719fe1ed312cbbc46600e94d754a04d6c60bb130214d22e062a4c529`
- **Limpieza e invariantes verificados en `F:\`:** Eliminados `vgc_debug.log`, `vgc_mounted.bin` y `vgc_status.bin` previos; preservados todos los archivos no relacionados en `F:\`; confirmados `0` KIPs en `F:\atmosphere\kips\`, `fusee.bin` oficial (`112,160 B`), `system_settings.ini` íntegro y `boot2.flag=True` en `4200000000000562`, `010000000000bd00`, `420000000007E51A` y `420000000000000B`.
- **Estado:** Validado en consola real (Pruebas 21 y 22): cero congelamientos, versiones Super-XCI correctas (`v4.0.0`), y la traza `GCFS` de `C-24` resolvió el diagnóstico de `2016-0375` (tickets huérfanos en EmuMMC antigua).

---

### C-25 / E-24 — Pruebas 21–22: Validación de `2016-0375` Resuelto en EmuMMC Limpia y Soporte de DLCs Empaquetados en Super-XCI (`fsp-srv 202/606`) (2026-11-25 17:50)
- **Componentes:**
  - `atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp` → `ams_mitm.kip`
  - `atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp` → `ams_mitm.kip`
  - `tools/repack_package3_vgc.py` → `SD_card_root/atmosphere/package3` y `D:\atmosphere\package3`
- **Síntoma y evidencia de logs (Prueba 22 en EmuMMC RAW limpia, microSD en `D:\`, SSD USB en `F:\`; `D:\atmosphere\logs\vgc_debug.log` `2,612` líneas; `D:\atmosphere\crash_reports\01795647487_0100152000022000.log`, `01795647526_...`, `01795647708_...`):**
  1. **Validación de E-22 y E-23:** Al recrear la EmuMMC limpia (sin tickets huérfanos de NSPs previos), **`2016-0375` desapareció al 100 % en todos los títulos**. *SUPER MARIO ODYSSEY `(1G+1U)`* (`v1.4.1`, `L1620–L1627`) y *Mario Strikers: Battle League `(1G+1U)`* (`v1.3.2`, `L1785–L1825`) arrancaron y corrieron normalmente con `bktr=1` y cero congelamientos.
  2. **Fallo exclusivo en *Mario Kart 8 Deluxe `(1G+1U+1D)`* (`0100152000022000`, `v4.0.0`, único Super-XCI de `F:\games\` con DLC incluido):**
     - MK8 superó `ns`, creó su proceso (`TurboS.nss`), montó su RomFS Base + Parche `v4.0.0` (`fsp-srv 200`, `bktr=1`, `rc=0x0` en `L864` y `L868`), y segundos después abortó con **`2168-0006` (`0xCA8`, `User Break`)** en el hilo `ContentsThread`.
     - Pila exacta en los 3 crash reports: `TurboS.nss + 0x873288` → `nn::fs::QueryMountAddOnContentCacheSize(size_t*, int)` → `nn::fs::detail::QueryMountDataCacheSize(size_t*, DataId=0x0100152000023001, StorageId)` → `nn::diag::detail::AbortImpl`.
     - Código FS en el stack dump (`000cf1040c50` y `000cf1040ca0`): `0x0013B002` (**`2002-2520`**, `fs::ResultGameCardAccessFailed`).
     - Volcado TLS (`006648b09830`): `storage_id = 0x00` (`ncm::StorageId::None`) y `data_id = 0x0100152000023001` (*Booster Course Pass*, `a3e030a30e112d39de059a24f7c80b63.nca`, `ct=5 PublicData`, `rid=0`, `ikey=1`).
- **Causa raíz:**
  - En Horizon OS, `nn::fs::QueryMountAddOnContentCacheSize` y `nn::fs::MountAddOnContent` invocan `fsp-srv cmd 202` (`OpenDataStorageByDataId`) pasando **`storage_id = 0` (`ncm::StorageId::None`)** (delegando la resolución de almacenamiento a `lr::ResolveAddOnContentPath`), y no `StorageId::GameCard (2)`.
  - En `FsMitmService::OpenDataStorageByDataId` (`fs_mitm_service.cpp:921`), el filtro `if (static_cast<ncm::StorageId>(storage_id) == ncm::StorageId::GameCard)` descartaba `StorageId::None (0)` y `StorageId::Any (6)`, reenviando la petición al servicio `fs` real. Al resolver `lr` la ruta `@GcS56474301://a3e030a30e112d39de059a24f7c80b63.nca` (`vgc_debug.log` `L884–L892`), el `fs` real intentó acceder a la ranura física vacía y devolvió `2002-2520`.
  - *(Auditoría ABI adicional confirmada antes de editar: en `fs_rights_id.hpp`, `alignof(ams::fs::RightsId) == 8` por `u64 data64[2]`, por lo que `RawDataOffsetCalculator` ya sitúa `key_gen` en `+0` y `rights_id` en `+8` tanto en HOS oficial como en `fs_mitm_service.hpp:46`; `cmd 610` no tenía fallo de ABI.)*
- **Solución aplicada:**
  1. **`fs_mitm_service.cpp` (`OpenDataStorageByDataId` cmd `202` y `GetRightsId` cmd `606`):** Ampliada la condición de intercepción VGC para aceptar `StorageId::GameCard (2)`, **`StorageId::None (0)`** y **`StorageId::Any (6)`** (estas dos últimas acotadas a `vgc::IsVirtualGameCardActiveFast() && id >= 0x0100000000010000ULL` para cero sobrecarga en archivos de datos del sistema). Si el `data_id` existe en el XCI montado, se sirve su RomFS descifrado vía `OpenVirtualNcaDataStorage(..., 6)`; en caso contrario (DLCs instalados en SD/NAND), se reenvía de forma segura al `fs` real (`ResultShouldForwardToSession()`).
  2. **`fsmitm_vgc.cpp` (`FindNcaInMountedXci`):** Para `ContentType::PublicData` y `ContentType::Data`, si un Super-XCI contiene varias revisiones del mismo DLC, selecciona automáticamente la de mayor `key_generation` (y mayor `file_size` en caso de empate).
  3. **`tools/repack_package3_vgc.py`:** Soporte para argumento de ruta de microSD (`D:\`, `F:\`, etc.) y autodetección de la unidad con `atmosphere\package3`, evitando escribir en unidades USB cuando cambian las letras de unidad en Windows.
- **Binarios recompilados (0 errores, 0 advertencias nuevas), empaquetados desde `package3` oficial `1.12.2-master-4e3f37038` y verificados bit a bit entre `SD_card_root\` y `D:\`:**
  - `loader.kip` (`213,332 B`, sin cambios): `SHA256 693b8e4d6d761c401499b74c547382860970054f8977793421abed557328b160`
  - `ncm.kip` (`213,604 B`, sin cambios): `SHA256 e4eafc23f75183d86b48fd8c5bf20f18d03fdf5c8090ebb78a1fcedd90fc2d86`
  - `sm.kip` (`32,200 B`, sin cambios): `SHA256 89cf706ab4e202e07338206e6d8761589863704aaf563735fc6c19a14b980227`
  - `ams_mitm.kip` (`514,332 B`): `SHA256 19ee9cccb1bd0cac5ebfeae14b1d763d1dedb507c3341c8ef68cab894b4c3b62`
  - `atmosphere\package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`, `MATCH=True`): `SHA256 a9b15d5b1d2a9aab0a0d91e8cc51b2f692a0cbcbe40e1d56d2a92990fb1dcb8e`
- **Limpieza e invariantes verificados en `D:\`:** Eliminados `vgc_debug.log`, `vgc_mounted.bin`, `vgc_status.bin` y `vgc_eject_ack.flag` previos; `0` KIPs sueltos en `D:\atmosphere\kips\`; `fusee.bin` oficial (`112,160 B`) en `bootloader\payloads\` y `StarDust\payloads\`; `system_settings.ini` presente; `boot2.flag=True` en `4200000000000562` y `420000000000000B`.
- **Estado:** Compilado, empaquetado y desplegado bit a bit en `SD_card_root\` y `D:\`; pendiente de validación en consola real (Prueba 23) con *Mario Kart 8 Deluxe `(1G+1U+1D)`* y su DLC *Booster Course Pass*.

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

---

### C-31 — Optimización Integral de Velocidad de Montaje de Archivos `.xci` Grandes en `fs.mitm`, USB, `vgc_core`, Sysmódulo y Apps (2026-11-27 10:25)
- **Componentes:**
  - `nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.hpp`, `fsmitm_vgc.cpp`, `fs_mitm_service.cpp`, `fsmitm_usb.cpp` → `ams_mitm.kip` → `SD_card_root/atmosphere/package3`
  - `src_xci_loader/common/vgc_core.c` y `repohomenx/projects/cards/src/vgc/vgc_core.c`
  - `src_xci_loader/sysmodule/main.c` → `SD_card_root/atmosphere/contents/4200000000000562/exefs.nsp`
  - `src_xci_loader/app/main.c` → `SD_card_root/switch/xci_loader/xci_loader.nro`
  - `src_xci_loader/app_v2/vgc_v2_data.h`, `vgc_v2_data.c` → `SD_card_root/switch/XCI Loader NX/XCI Loader NX.nro`
  - `repohomenx/projects/cards/src/vgc/vgc_v2_data.h`, `vgc_v2_data.c` → `SD_card_root/switch/SwitchU/bin/menu/main`, `SD_card_root/switch/CardsNX/CardsNX.nro`, `SD_card_root/switch/SwitchU/bin/cardsnx.nro`, `SD_card_root/switch/HomeNX/HomeNX.nro`
- **Diagnóstico con evidencia de logs reales (`D:\atmosphere\logs\vgc_debug.log`, `191,705 B`, `1,541` líneas):**
  - En *Mario Strikers* (`11.58 s` de montaje total): **`7.97 s`** (`~69 %`) correspondían al pre-cacheo obsoleto `vgcCacheMetadataNcas()` copiando `~43 MB` (13 NCAs incluidos manuales) de USB a microSD en bloques de `64 KB` con `fopen/fclose` por iteración — completamente innecesario desde que `fs.mitm` descifra y sirve los NCAs directo desde el XCI —, y otros **`2.50 s`** (`~22 %`) se desperdiciaban en el timeout de respaldo de `waitForHorizonMountComplete()` (`NCM listo hace >=2.5 s sin entrada NS GameCard; continuando.`) porque en HOS `23.0.1` `nsListApplicationContentMetaStatus` no devuelve `NcmStorageId_GameCard` para títulos solo de cartucho.
  - En *Tony Hawk 1+2* (`4.50 s` totales): `0.93 s` en `vgcCacheMetadataNcas()`, `~0.8 s` en montaje real de HOS penalizado por flushes síncronos en SD (`198` líneas de traza GCFS, `166` líneas `NCA Reader OK`, `124` líneas `IDeviceOperator 200/202`, `40` líneas `ShouldMitm`), relecturas repetidas de `vgc_mounted.bin` y HFS0 en cada IPC, apertura individual de `FsFile` por NCA en `EnsureMountedXciNcaIndexLocked` y lectura clúster-a-clúster de la tabla FAT exFAT en USB (`4 B`/clúster), más `2.50 s` en el timeout NS.
- **Optimizaciones aplicadas:**
  1. **Eliminación de `vgcCacheMetadataNcas()` en la ruta de montaje (`app/main.c`, `app_v2/vgc_v2_data.c`, `repohomenx/.../vgc_v2_data.c`):** se suprimió la copia masiva previa de NCAs hacia `vgc_cache/` (manteniendo `fs.mitm` sirviendo los NCAs directamente desde microSD/USB).
  2. **Protocolo rápido `VgcFastCommandPacket` (`command == 4`) + reducción de esperas (`sysmodule/main.c` y todas las apps):**
     - Las apps envían `secure_offset`, `secure_size`, `title_id` y `title_name` ya parseados al sysmódulo (`handleFastMountRequest()`), evitando un segundo `vgcOpen()` redundante en el sysmódulo (con retrocompatibilidad total para `command == 1`).
     - Polling principal del sysmódulo `50 ms → 25 ms`, espera post-ACK `400 ms → 200 ms`, estabilización post-`writeMountedState` `150 ms → 50 ms`, reintentos de comando `15 ms` y polling de `vgc_status.bin` `25 ms`.
     - En `waitForHorizonMountComplete()`: polling `100 ms → 40 ms`; tras confirmar `ncm`, verifica `nsListApplicationContentMetaStatus` y confirma vía `nsListApplicationRecord` tras `>= 240 ms` (en vez de esperar el timeout fijo de `2.5 s`), reduciendo además el margen final `250 ms → 80 ms`.
  3. **Cachés en RAM en `fs.mitm` (`fsmitm_vgc.hpp/.cpp`):**
     - **`MountedState` en RAM** (`g_mounted_state_lock`, actualizado por `VgcEventWatcherThreadFunc` cada `25 ms` e invalidado en cambios/hot-unplug USB), eliminando lecturas SD de `vgc_mounted.bin` en cada comando IPC.
     - **`XciMetaCache` unificada en RAM** (poblada con **1 sola apertura** por XCI): cachea `header_0x200`, `cert_0x200` (`0x7000`), particiones Root HFS0 y tabla Secure HFS0 (entries + strtab en 1 lectura contigua) usada por `FindXciPartition`, `FindFileInHfs0Partition`, `TryResolveSealedTitleKeyFromMountedXci`, `ComputeUniqueVgcDeviceId` e `IDeviceOperator 206/211/221/222`.
     - **Indexado de NCAs con 1 sola apertura (`EnsureMountedXciNcaIndexLocked`):** recorre los `.nca` cacheados en `g_xci_meta` sobre un único `FsFile` (o archivo USB cacheado) leyendo `0xC00 B` por NCA de una sola vez en `NcaHeaderSliceStorage` (eliminando hasta ~198 pares `OpenSdFile`/close en Super-XCI grandes como *Smash Ultimate*).
  4. **Motor USB exFAT y `vgc_core.c` (`fsmitm_usb.cpp`, `vgc_core.c`):**
     - Caché de archivos abiertos USB ampliada de `4` a `24` ranuras (`OpenFileCacheSlots = 24`) e invalidación de caché `MountedState` en `CloseDeviceLocked`.
     - `ExFatBuildExtentsLocked` ahora lee la tabla FAT en ventanas de **`64 KB`** (`FatWinBytes = 0x10000`) en lugar de 4 bytes por clúster.
     - En `vgc_core.c`: `checkFileExists` migrado a `stat()`, `vgcOpen()` reutiliza 1 único `FILE*` y lee `entries + string_table` HFS0 en una lectura contigua.
  5. **Reducción de flushes síncronos de log en `fs.mitm` (`fsmitm_vgc.cpp`, `fs_mitm_service.cpp`):**
     - `trace_mode = 0` en `OpenGameCardFileSystem` (manteniendo intacto `VgcVirtualDomainFileSystem` y los IDs virtuales altos `0x3800..0x3FFF` de `E-23`).
     - Deduplicación de logs repetidos de `IDeviceOperator 200/202`, eliminación de logs internos duplicados de éxito en `Reader`/`MountFS`/`OpenDataStorage` (conservando todos los errores, advertencias y eventos clave) y resumen de `DumpShouldMitmQueries()` en 1 sola línea.
- **Binarios recompilados (0 errores), empaquetados desde `package3` oficial `1.12.2-master-4e3f37038` y verificados bit a bit entre `SD_card_root/` y `D:\`:**
  - `ams_mitm.kip` (`536,236 B`): `SHA256 920134FE029C331FCAE5B69734CA73D9A606C226ADEF92AE4BC03FD70E5F295B`
  - `atmosphere/package3` (`8,388,608 B`, 8/8 KIPs SHA-256 `OK`): `SHA256 ABAFE9C603D394563C07F7A769208118249F0C142788729B6D14E811D39A6195`
  - `atmosphere/contents/4200000000000562/exefs.nsp` (`128,563 B`, símbolo `hosversionSet` verificado): `SHA256 D578F18E5B4F147AF94D24C19C6950A22E41B7EF59F486A3D192EB4587A728F6`
  - `switch/xci_loader/xci_loader.nro` (`310,029 B`): `SHA256 599B13EF91FC90AE9E9828D0C86AE4EB0BC92B05C316A64D1DA28D59349C2D98`
  - `switch/XCI Loader NX/XCI Loader NX.nro` (`665,979 B`): `SHA256 D51DCD70FA0DE0CA8F2418C3036CB8DA810ED46B6C0E83563555080DCB4C2660`
  - `switch/SwitchU/bin/menu/main` (`10,958,769 B`): `SHA256 E2196538AFC10DA3942D632B6638F57F77C861AA62AC11966746DF14D9BB6579`
  - `switch/CardsNX/CardsNX.nro` y `switch/SwitchU/bin/cardsnx.nro` (`13,449,582 B`): `SHA256 8974D7FEED7F5EC64C67F79E64B32619692007DA77B62C76572FC1CF9434071C`
  - `switch/HomeNX/HomeNX.nro` (`50,171,763 B`): `SHA256 6FE888F2826DD4DD1CA20983CE4C9A58A43DBBA44FBC3E1EF968250EA8BF78B8`
- **Estado:** Compilado, verificado y desplegado en `SD_card_root/` y microSD `D:\` (con limpieza verificada de logs previos); pendiente de validación de tiempos y estabilidad en consola real (`HOS 23.0.1` + `Atmosphère 1.12.2`).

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






