# Informe Técnico de Análisis y Optimización: Montaje de Archivos y Lectura en Ejecución (StratosNX CFW)

> [!NOTE]
> **Alcance y estado:** Este informe es exclusivamente un **análisis técnico de solo lectura**. No se ha modificado ningún archivo del repositorio (`StratosNX-CFW` ni `atmosfork`), no se ha compilado ni desplegado nada en la microSD y no se ha realizado ningún cambio en Git. Todas las observaciones están verificadas directamente sobre el código fuente actual y trazas reales de ejecución ([switch_vgc_live.log](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/logs_live/switch_vgc_live.log)).

---

## 1. Resumen Ejecutivo

### 1.1 Plataforma y restricciones invariantes evaluadas
- **Consola / Entorno:** Nintendo Switch Mariko V2 (`EmuMMC RAW`), Horizon OS **`23.0.1`**, Atmosphère **`1.12.2-master-4e3f37038`** con `usb30_force_enabled = u8!0x1` ([system_settings.ini](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/SD_card_root/atmosphere/config/system_settings.ini#L5-L8)).
- **Componentes auditados:**
  - **Capa de usuario y sysmódulo (`StratosNX-CFW`):** [vgc_core.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/common/vgc_core.c), [vgc_debug.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/common/vgc_debug.c), [sysmodule/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/sysmodule/main.c), [net_logger.h](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/sysmodule/net_logger.h), [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c), [app_v2/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/main.c), [vgc_v2_render.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_render.c) y [app/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app/main.c).
  - **Capa CFW / Kernel-userland (`atmosfork`):** [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp), [fs_mitm_service.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp), [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp), [fsmitm_usb_switch_fs.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb_switch_fs.cpp), [amsmitm_main.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/amsmitm_main.cpp), los parches en `ncm` / `loader` / `sf` / `sm` y el motor `libstratosphere::fssystem` ([fssystem_file_system_proxy_api.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp), [fssystem_nca_reader.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_reader.cpp), [fssystem_nca_file_system_driver.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_file_system_driver.cpp), [fssystem_aes_ctr_storage.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_aes_ctr_storage.cpp), [fssystem_aes_ctr_storage_external.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_aes_ctr_storage_external.cpp), [fssystem_aes_ctr_counter_extended_storage.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_aes_ctr_counter_extended_storage.cpp) y [fssystem_pooled_buffer.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_pooled_buffer.cpp)).
- **Reglas técnicas preservadas en todas las propuestas:**
  1. Mantener `hosversionSet()` en `__appInit()` del sysmódulo `4200000000000562`.
  2. No superar `INNER_HEAP_SIZE <= 0xE0000` (896 KB) en el sysmódulo (`pool_partition = 2` en FW 23.0.1).
  3. Mantener el consumo total de memoria del *System Pool* de `ams_mitm` acotado (proponiendo incluso rebalanceo con incremento neto de **0 KB**).
  4. Conservar `sm::mitm::ResultShouldForwardToSession()` en rutas no-VGC, el formato XCI estricto (`fseeko`/`ftello`) y compatibilidad total con NCAs de `RightsId != 0` (DLCs con `.tik`).

### 1.2 Optimizaciones ya aplicadas (línea base)
El análisis descarta explícitamente mejoras que ya existen en el fork actual para evitar redundancias:
- Caché RAM de `MountedState` y de cabecera/HFS0 del XCI con 1 sola apertura (commit `32d1936`).
- Indexado NCA en 1 solo handle de archivo en `EnsureMountedXciNcaIndexLocked` (commit `32d1936`).
- Ventana de caché FAT de 64 KB en exFAT USB y deduplicación parcial de logs en `IDeviceOperator` 200/202 (commit `32d1936`).
- Bypass de `qlaunch` en `UsbSwitchOverlayFileSystem` y fast-path sin lock en sesiones SD (commit `3deada9`).

### 1.3 Conclusión principal y mapa visual de cuellos de botella
Aunque la arquitectura base es sólida, existen **5 grandes frenos estructurales** que explican la mayor parte de la latencia de montaje y los tiempos de carga en ejecución:
1. **Descifrado AES-CTR vía IPC+SMC externo (`spl:fs`) con copia extra en `PooledBuffer`**, desaprovechando el acelerador ARMv8-A `aese`/`aesmc` in-place que ya incluye `libvapours` y las claves que `NcaReader` ya desenvuelve al abrir el NCA.
2. **Subdimensionamiento de `FileSystemBufferManager` (1 MB = 64 bloques de 16 KB)** en `ams_mitm` frente a los 14 MB de `fs` oficial, provocando *thrashing* en el árbol IVFC y tablas BKTR durante gameplay.
3. **Tormenta de logging síncrono con `FsWriteOption_Flush` entre 4 procesos** (`ncm`, `ldr`, `ams_mitm`, `app_v2`/`sysmodule`), que en un Super-XCI dispara cientos o miles de escrituras con `flush` y reintentos de espera en SD.
4. **Sondeo continuo en segundo plano (~90–100 IPCs SD/s las 24 h)** que compite directamente con el bus SDIO half-duplex mientras el juego lee RomFS.
5. **Cuellos de botella en USB Mass Storage y pre-montaje:** techo SCSI a 64 KB (con DMA de 128 KB ya reservado), caché de bloques USB de solo 256 KB sin *read-ahead*, copias de `std::vector<DirItem>` de hasta 143 KB por consulta, copias temporales de NCAs de hasta 32 MB a la microSD al extraer carátulas y re-escaneo completo del catálogo/bitmap exFAT.

```mermaid
flowchart TD
    subgraph PRE["1. Pre-Montaje (Catálogo y USB)"]
        P1["Escaneo XCI + Carátulas<br/>CB-01: Copia hasta 32 MB a SD + fopen/fclose c/128 KB"]
        P2["Catálogo y Hot-Plug<br/>CB-02: Re-escaneo total + statvfs exFAT sin caché"]
        P3["Montaje USB exFAT/NTFS<br/>CB-03: 2.25 s espera + 4 lecturas root + bitmap síncrono"]
    end

    subgraph MNT["2. Montaje y Lanzamiento"]
        M1["Handshake por archivos SD<br/>CB-08: Latencias fijas apiladas (~550 ms) + re-parseo XCI"]
        M2["Indexado NCA + Consultas fsp-srv<br/>CB-06/07: 594 spl:fs IPCs (198 NCAs) + caché TitleKey = 8"]
        M3["Logging síncrono 4 procesos<br/>CB-05: OpenSdFS + Flush + retries en cada IPC ncm/mitm"]
    end

    subgraph RUN["3. Lectura en Ejecución (Runtime)"]
        R1["Lectura RomFS / ExeFS / BKTR<br/>CB-09: spl:fs IPC+SMC + PooledBuffer(<=512KB) + memcpy"]
        R2["Caché IVFC / BKTR en ams_mitm<br/>CB-10: BufferManager = 1 MB (64 bloques) -> thrashing"]
        R3["Motor USB y Overlay sdmc:/switch<br/>CB-12/13: SCSI 64 KB + 256 KB cache + 4 IPCs SD fallidos/open"]
        R4["Sondeo 24/7 en segundo plano<br/>CB-11: ~100 IPCs SD/s compitiendo en bus SDIO"]
    end

    P1 --> M1
    P2 --> M1
    P3 --> M1
    M1 --> M2 --> M3 --> R1
    R1 --> R2 --> R3
    R4 -. "Contención SDIO continua" .-> R2
```

---

## 2. Cuellos de Botella Identificados (Diagnóstico Detallado)

### Fase A — Antes del montaje (Catálogo, USB inicial y extracción de metadatos)

#### `CB-01`: Extracción de metadatos/carátulas copiando NCAs de hasta 32 MB a SD y re-abriendo el XCI cada 128 KB
- **Ubicación:** [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L1136-L1335), [app/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app/main.c#L425-L474), [vgc_core.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/common/vgc_core.c#L384-L429).
- **Problema:** Cuando no existe caché `.vgcc`, `extractControlNcaMetadataAndCover()` recorre los NCAs de la partición `secure` (hasta 32 MB en SD / 8 MB en USB), copia **el archivo NCA entero** a `sdmc:/atmosphere/vgc_cache/_probe_ctrl.nca` (incluso si es `.cnmt.nca`, `Manual`, `LegalInfo` o `Data` que luego se descarta), ejecuta `fflush()` + `fclose()`, llama a `fsGetProgramId()` (descifrado NCA #1 + abre una sesión `FsFileSystem` nueva en [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L688-L704)), luego `fsOpenFileSystemWithId(ContentControl)` (descifrado #2) y si falla reintenta con `pid=0` (descifrado #3). La traza real en [switch_vgc_live.log](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/logs_live/switch_vgc_live.log#L444-L477) confirma 3 aperturas completas de `NcaReader` por cada candidato.
- **Agravante en `vgcReadAbsoluteBytes()`:** En [vgc_core.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/common/vgc_core.c#L384-L429), para XCIs en microSD, cada bloque de 128 KB ejecuta `fopen() → fseeko() → fread() → fclose()`. Un NCA de 16 MB provoca **128 aperturas y cierres completos de archivo** sobre la microSD.

#### `CB-02`: Re-escaneo destructivo del catálogo y bug de re-escaneo de bitmap exFAT cada 10 s
- **Ubicación:** [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L1406-L1471), [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L1742-L1827), [app_v2/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/main.c#L755-L761), [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L4525-L4542).
- **Problema:**
  1. Al abrir `XCI Loader NX` y ante **cada evento de hot-plug USB**, `vgcV2CatalogRescan()` libera **todos** los juegos (incluidos los de microSD), re-abre cada XCI con `vgcOpen()` (leyendo cabecera, Root HFS0 y tabla Secure HFS0 completa), re-lee todos los archivos `.vgcc` de 262 KB desde SD y vuelve a hornear todos los `cart_sprite`.
  2. Cada **10 segundos** en reposo, `app_v2` llama a `vgcV2RefreshStorageStats()` → `statvfs("usb0:/")` → `VgcUsbFileSystem::DoGetFreeSpaceSize()`. Mientras que NTFS devuelve `vol->free_space_bytes` cacheado ([fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L4535-L4539)), en **exFAT ignora `vol->space_valid` y vuelve a leer el bitmap completo de asignación del disco USB cada 10 segundos** ([fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L4529-L4533)), bloqueando `g_usb_lock` durante el recorrido.

#### `CB-03`: Redundancias y bloqueos síncronos en el montaje inicial de volúmenes USB
- **Ubicación:** [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L2371-L2449), [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L2649-L2734), [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L2999-L3106).
- **Problema:**
  - `UsbWatcherThreadFunc` espera 2,000 ms fijos tras detectar `qlaunch` + 250 ms de estabilización por conexión.
  - Al montar un volumen **exFAT**, el directorio raíz se lee **4 veces seguidas** (1: `ExFatListDirLocked` de validación; 2: `ExFatReadVolumeLabelLocked`; 3: `ExFatEnsureBitmapLoadedLocked`; 4: `PublishUsbStateSnapshotLocked` llamando directamente a `ExFatListDirLocked` sin pasar por `DirCache`).
  - Tanto en **exFAT** como en **NTFS**, el cálculo completo del espacio libre (`ExFatGetFreeSpaceLocked` / `NtfsGetFreeSpaceLocked`, que lee todo `$Bitmap` — hasta decenas de MB en discos de 1–4 TB) se ejecuta **síncronamente antes de publicar `vgc_usb_state.bin`**, retrasando la aparición del disco y de sus XCIs.

#### `CB-04`: Lectura de `versions_db.tsv` y re-parseo completo del XCI al pulsar Montar
- **Ubicación:** [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L656-L738), [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L2070-L2088).
- **Problema:**
  - `applyLocalVersionsDatabase()` lee las 13,903 líneas (358 KB) de `versions_db.tsv` con un búfer de 4 KB ejecutando una búsqueda lineal $O(M \times N)$ (hasta ~890,000 comparaciones para 64 juegos).
  - Al pulsar montar, `vgcV2MountGame()` vuelve a llamar a `vgcOpen(game->path)` (leyendo cabecera, Root HFS0 y asignando/leyendo toda la tabla Secure HFS0) únicamente para obtener `secure_offset` y `secure_size`, datos que ya se conocían durante el escaneo inicial y no se guardaron en `VgcV2GameEntry`.

---

### Fase B — Durante el montaje y lanzamiento del juego

#### `CB-05`: Tormenta de logging síncrono con `FsWriteOption_Flush` entre 4 procesos
- **Ubicación:** `NcmDiagLogV` en `ncm_content_meta_database_impl.cpp` / `ncm_read_only_content_storage_impl.cpp` / `fs_game_card.cpp`, [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L1536-L1577), [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L2310-L2327), [vgc_debug.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/common/vgc_debug.c#L28-L122).
- **Problema:** Cada llamada de diagnóstico en `ncm` (`Has`, `GetPath`, `GetSize`, `ReadFile`, `GetContentInfo`, `ListContentInfo`, `Get`, `Set`, `GetLatestKey`, `MountContentViaFreshFsp`) abre una **nueva sesión `FsFileSystem` de SD**, abre `vgc_debug.log` (con hasta 4 reintentos de 3 ms por bloqueo entre procesos), escribe con **`FsWriteOption_Flush`** (vaciado físico a SD), cierra el archivo y cierra `FsFileSystem`. En paralelo, `fs.mitm` hace lo mismo en `VgcLog()` (incluyendo `VgcOnUnhandledMitmCommand`) y `vgc_debug.c` ejecuta `stat` + 2× `mkdir` + hasta 20 reintentos × 5 ms = 100 ms + `fflush` + `fclose`.
- **Evidencia real:** En [switch_vgc_live.log](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/logs_live/switch_vgc_live.log#L500-L697), un solo montaje/arranque genera decenas a cientos de líneas síncronas; en Super-XCIs con 90+ DLCs esto escala a miles de flushes SD síncronos con colisiones multi-proceso = **varios segundos puros de latencia**.

#### `CB-06`: Regeneración repetitiva de claves NCA (`spl:fs`) y consultas `fsp-srv` que ignoran el índice RAM
- **Ubicación:** [fssystem_nca_reader.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_reader.cpp#L71-L74), [fssystem_nca_reader.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_reader.cpp#L148-L155), [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L1270-L1316), [fs_mitm_service.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp#L1256-L1341).
- **Problema:**
  1. `NcaReader::Initialize()` llama a `spl::GenerateAesKey()` (IPC → TrustZone SMC) **2 veces por cada NCA** para derivar `NcaHeaderKey1` y `NcaHeaderKey2`, pese a que son **constantes durante todo el arranque de la consola**, más **1 vez adicional** para derivar `DecryptionKey_AesCtr` incluso durante el indexado donde el cuerpo del NCA jamás se descifra. En un Super-XCI de 198 NCAs, `EnsureMountedXciNcaIndexLocked()` realiza **594 IPCs+SMCs a `spl:fs`** innecesarios.
  2. Los comandos `GetRightsId` (cmd 606), `GetRightsIdAndKeyGenerationByPath` (cmd 610) y `GetProgramId` (cmd 618) en `fs_mitm_service.cpp` llaman cada vez a `OpenVirtualNcaReader()`, re-abriendo el archivo XCI, leyendo `0xC00` bytes y volviendo a invocar `spl:fs`. La traza [switch_vgc_live.log](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/logs_live/switch_vgc_live.log#L570-L644) muestra **5 a 7 llamadas consecutivas sobre el mismo NCA** en pocos segundos. `CachedXciNcaEntry` ya almacena `program_id` y `key_generation`; solo le falta guardar los 16 bytes de `rights_id` para responder cmds 606/610/618 en **O(1) desde RAM sin E/S ni `spl:fs`**.

#### `CB-07`: Caché de TitleKeys limitada a 8 entradas sin desalojo (penaliza Super-XCIs con > 8 DLCs)
- **Ubicación:** [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L752-L888).
- **Problema:** `MaxCachedTitleKeys = 8` con inserción solo en huecos vacíos y sin política LRU. En títulos con decenas de DLCs en `.tik` (ej. *Smash Bros. Ultimate* con 90+ DLCs), a partir del 9.º `RightsId` **ninguna clave vuelve a cachearse**: cada apertura de DLC re-abre el XCI, escanea linealmente todos los `.tik` leyendo `0x2C0` B de cada uno y ejecuta `splEsInitialize() → splEsUnwrapAesWrappedTitlekey() → splEsExit()`.

#### `CB-08`: Latencias fijas apiladas en el handshake de montaje/swap, indexado perezoso y fallback de 16 KB
- **Ubicación:** [sysmodule/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/sysmodule/main.c#L509-L545), [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L2148-L2185), [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L1922-L2050), [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L562-L578).
- **Problema:**
  - Un montaje/cambio de cartucho atraviesa 4 archivos en SD (`vgc_cmd.bin` → `vgc_eject_ack.flag` → `vgc_mounted.bin` → `vgc_status.bin`) con esperas fijas apiladas: `sysmodule` (poll 25 ms + `200 ms` tras expulsar + `50 ms` tras escribir), `fs.mitm` (poll 25 ms + `150 ms` en swap) y `app_v2` (poll 40 ms + `80 ms` de verificación) ≈ **550–700 ms de esperas artificiales**.
  - `EnsureMountedXciNcaIndexLocked()` solo se construye de forma **perezosa** cuando `ns`/`ncm` envía el primer IPC, bloqueando el hilo servidor de `fsp-srv` en el momento crítico, en lugar de precalentarse asíncronamente en cuanto `VgcEventWatcherThreadFunc` detecta el montaje.
  - En la ruta de respaldo `ResolveVirtualGameCardNcaPath()` ([fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L562-L576)), `ReadXciBytes()` se invoca dentro de un bucle de 16 KB, abriendo y cerrando el archivo XCI **2,048 veces** si copia un NCA de 32 MB.

---

### Fase C — Después del montaje / Lectura de contenido en ejecución (Runtime)

#### `CB-09`: Descifrado AES-CTR externo vía `spl:fs` IPC/SMC + `PooledBuffer` + `memcpy` (mayor impacto en tiempos de carga)
- **Ubicación:** [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L903-L936), [fssystem_nca_file_system_driver.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_file_system_driver.cpp#L455-L475), [fssystem_nca_file_system_driver.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_file_system_driver.cpp#L850-L890), [fssystem_aes_ctr_storage_external.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_aes_ctr_storage_external.cpp#L31-L82), [fssystem_aes_ctr_counter_extended_storage.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_aes_ctr_counter_extended_storage.cpp#L320-L362), [fssystem_crypto_configuration.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_crypto_configuration.cpp#L138-L197), [fssystem_pooled_buffer.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_pooled_buffer.cpp#L114-L148).
- **Problema:** En todos los NCAs de cartucho estándar (`RightsId == 0`, que representan prácticamente el 100 % de juegos base y parches BKTR en XCI), `NcaReader::Initialize()` **ya genera la clave AES-CTR en claro** ([fssystem_nca_reader.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_reader.cpp#L148)) y `NcaFileSystemDriver` **ya construye `sw_storage`**. Sin embargo, como `m_is_software_aes_prioritized` es `false` por defecto, además construye `hw_storage` (`AesCtrStorageExternal` / `ExternalDecryptor`) y un `SwitchStorage` que desvía **cada lectura de RomFS, ExeFS y parche BKTR** por el camino más lento posible:
  1. Reserva un `PooledBuffer` del pool `g_device_buffer` de solo **1 MB**; `PooledBuffer::AllocateCore()` limita cada reserva a la mitad del pool (**máximo 512 KB**, cayendo a 256 KB o entrando en `os::SleepThread(10 ms)` bajo concurrencia!).
  2. En lecturas ≥ 256 KB adquiere el mutex global `s_large_work_buffer_mutex`.
  3. Compite por `g_key_slot_cache`, que solo tiene **3 slots globales** en `ams_mitm`.
  4. Envía una llamada IPC a `spl:fs` → **TrustZone SMC** → DMA del *Security Engine* del Tegra X1 hacia el buffer temporal.
  5. Ejecuta `std::memcpy()` de todos los datos descifrados desde el `PooledBuffer` al buffer destino.
- **Contraste con el camino ARMv8-A disponible:** `AesCtrStorage::Read()` ([fssystem_aes_ctr_storage.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_aes_ctr_storage.cpp#L58-L73)) y `SoftwareDecryptor::Decrypt()` ([fssystem_aes_ctr_counter_extended_storage.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_aes_ctr_counter_extended_storage.cpp#L320-L322)) ejecutan `crypto::DecryptAes128Ctr` **100 % in-place** usando ensamblador **ARMv8-A Crypto Extensions (`aese`/`aesmc` con pipeline de 3 bloques NEON)** en [crypto_ctr_mode_impl.arch.arm64.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libvapours/source/crypto/impl/crypto_ctr_mode_impl.arch.arm64.cpp#L52-L120): ~600–800 MB/s en Cortex-A57, **0 IPCs**, **0 SMCs**, **0 `PooledBuffer`** y **0 `memcpy`**.

#### `CB-10`: Subdimensionamiento severo del `FileSystemBufferManager` en `ams_mitm` (1 MB frente a 14 MB de `fs`)
- **Ubicación:** [fssystem_file_system_proxy_api.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp#L30-L40), [fssystem_file_system_proxy_api.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp#L244-L253).
- **Problema:** `ams_mitm` heredó tamaños pensados únicamente para LayeredFS ligero: `BufferManagerHeapSize = 1 MB` (solo **64 bloques de 16 KB**), `DeviceBufferSize = 1 MB`, `BufferPoolSize = 1 MB`, `ExpHeapSize = 1.5 MB`. Cuando un juego VGC está corriendo (especialmente con actualización BKTR + DLCs), `ams_mitm` actúa como el servidor de archivos completo del juego:
  - Caché de datos IVFC (`IntegrityDataCacheCount = 24 × 16 KB = 384 KB`) + 5 niveles de hash IVFC (`~640 KB`) + caché de datos indirectos BKTR (`16 × 32 KB = 512 KB`) + nodos `IndirectTable` y `AesCtrExTable` (`~256 KB`) ≈ **1.8 MB simultáneos para un solo juego**.
  - Al caber únicamente 1 MB (64 bloques), los nodos hash de IVFC y las tablas BKTR se desalojan mutuamente sin cesar, forzando re-lecturas de SD/USB y recálculos SHA-256 repetidos en lecturas aleatorias de mapas/texturas.

#### `CB-11`: Tormenta de sondeo SD en segundo plano 24/7 (~90–100 IPCs SD/s durante el juego)
- **Ubicación:** [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L2101-L2106), [sysmodule/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/sysmodule/main.c#L705-L756), [net_logger.h](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/sysmodule/net_logger.h#L156-L194).
- **Problema:** Mientras el juego está ejecutándose a plena carga, dos hilos realizan sondeo constante sobre la microSD:
  - `VgcEventWatcherThreadFunc` (`fs.mitm`): cada **25 ms (40 Hz)** ejecuta `OpenSdFile("/atmosphere/vgc_mounted.bin") → fsFileRead → fsFileClose` = **40 aperturas+lecturas+cierres/s**.
  - `sysmodule/main.c`: cada **25 ms (40 Hz)** llama a `pollCommandFile()` (`fopen("vgc_cmd.bin")`); cada **100 ms (10 Hz)** llama a `pollUsbNotifyFile()` (`fopen/fread/fclose`); y cada **100 ms (10 Hz)** (el comentario dice 200 ms, pero `4 × 25 ms = 100 ms`) llama a `vgcNetLogPoll()` (`stat(vgc_debug.log)` + `fopen` + `fread`), **incluso cuando no existe `vgc_netlog.ini`** (en cuyo caso además sigue sondeando el INI periódicamente).
  - Total: **~90–100 transacciones de sistema de archivos SD por segundo** compitiendo con las lecturas RomFS sobre el único controlador SDIO half-duplex y el lock global SD de `fs`.

#### `CB-12`: Cuellos de botella del motor USB Mass Storage (SCSI, caché, directorios y NTFS)
- **Ubicación:** [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L253-L254), [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L333-L344), [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L943-L1025), [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L1789-L1896), [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L3059-L3067).
- **Problemas identificados:**
  1. **Techo SCSI a 64 KB con DMA de 128 KB ya reservado:** `UsbDmaBufSize = 128 KB`, pero `MaxXferPerScsi = 64 KB`. En streaming de assets grandes (1–4 MB), esto duplica el número de transacciones BOT completas (CBW + Data + CSW = 3 IPCs `usb:hs` por cada 64 KB en lugar de por cada 128 KB o 256 KB en SuperSpeed USB 3.0).
  2. **Caché de bloques USB reducida (16 × 16 KB = 256 KB) y sin *read-ahead* secuencial:** Las lecturas IVFC típicas de 16 KB caen siempre en la caché de 16 KB (el bypass directo solo actúa en `>= 32 KB`). Un *miss* secuencial dispara un comando SCSI de solo 16 KB por bloque en vez de precargar 64–128 KB; además, metadatos FAT/MFT y datos de juego se expulsan mutuamente y la búsqueda es lineal.
  3. **Copia profunda de `std::vector<DirItem>` (~143 KB) en cada acierto de `ListDirCachedLocked()`:** Al resolver rutas (ej. `/switch/port/data/file.bin`), cada nivel de directorio copia todo el vector en heap bajo `g_usb_lock` solo para buscar un nombre.
  4. **NTFS ineficiente en directorios grandes:** `NtfsListDirLocked()` lee el registro `$MFT` de la carpeta en la línea 1792 y `NtfsCollectAttributeDataLocked()` **vuelve a leer exactamente el mismo registro `$MFT`** en la línea 1817; además recorre `$INDEX_ALLOCATION` en bloques aislados de **4 KB** (1 SCSI por cada 4 KB) en vez de leer lotes contiguos de 32–64 KB.
  5. **Contención periódica del watcher USB:** Cada 1 s toma `g_usb_lock` y cada 2 s invoca `usbHsQueryAvailableInterfaces`, introduciendo micro-pausas en lecturas USB activas.

#### `CB-13`: Sobrecarga de apertura de archivos en `UsbSwitchOverlayFileSystem` (`sdmc:/switch`)
- **Ubicación:** [fsmitm_usb_switch_fs.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb_switch_fs.cpp#L208-L235), [fsmitm_usb_switch_fs.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb_switch_fs.cpp#L343-L355), [fsmitm_usb_switch_fs.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb_switch_fs.cpp#L596-L805), [fs_mitm_service.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp#L654-L660).
- **Problema:** Cuando un port/homebrew lee miles de archivos sueltos desde USB (ej. texturas, scripts, audio), cada `DoOpenFile` / `DoGetEntryType` realiza: (1) prueba en SD (falla), (2) `IsUsbBackedTarget` prueba ancla en SD (falla), (3) `IsUsbBackedTarget` recorre USB hasta el ancla, (4) prueba CoW en SD (falla), (5) prueba whiteout en SD (falla), y finalmente (6) abre en USB. Son **4 IPCs fallidos a SD + 2 recorridos de ruta USB por cada archivo**. Adicionalmente, `DoOpenDirectory` fusiona listas con deduplicación $O(N^2)$ (`ContainsNameCI`), y `OpenSdCardFileSystem` consulta `settings::fwdbg::GetSettingsItemValue` repetidamente sin cachear el booleano.

#### `CB-14`: `BatchRead` (HOS 23.0.1 cmds 210–213) sin implementar
- **Ubicación:** [fsmitm_vgc.hpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.hpp#L103-L106), [fssrv_storage_interface_adapter.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssrv/fssrv_storage_interface_adapter.cpp#L76-L80).
- **Problema:** Horizon OS 23.0.1 incorporó `BatchRead` para agrupar hasta 7 lecturas de almacenamiento en un solo IPC. Actualmente tanto Atmosphère upstream como VGC devuelven `ResultUnsupportedOperation()`, forzando a `fs` a degradar a múltiples IPCs individuales en juegos compilados con SDK moderno.

---

### Fase D — Uso de Memoria (RAM)

#### `CB-15`: Desbalance de memoria estática en `ams_mitm` y retención duplicada de bitmaps en `app_v2`
- **Ubicación:** [amsmitm_main.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/amsmitm_main.cpp#L27-L28), [fssystem_file_system_proxy_api.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp#L34-L37), [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L1430), [vgc_v2_render.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_render.c#L2080-L2245).
- **Problema:**
  - **`ams_mitm`:** Reserva `12 MB` en `g_malloc_buffer` + `4.5 MB` en `fssystem` (`1.5 + 1 + 1 + 1 MB`) + `~420 KB` en USB ≈ **16.9 MB** fijos en *System Memory Pool*. Sin embargo, solo `1 MB` se destina a `BufferManagerHeapSize` (la caché crítica de RomFS/IVFC/BKTR), mientras varios MB de `g_malloc_buffer` permanecen ociosos.
  - **`app_v2` (`XCI Loader NX.nro`):** Para 64 juegos reserva simultáneamente `cover_rgba` (`256×256×4 = 256 KB × 64 = 16 MB`) y `cart_sprite` (`196×292×4 = 223.6 KB × 64 = 14.0 MB`) = **30 MB de sprites sin comprimir**. Sin embargo, tras ejecutar `vgcV2BakeAllCartridges()`, `cover_rgba` **no vuelve a leerse nunca durante el renderizado** (verificado en todo `app_v2/*.c`). Además, cada caché `.vgcc` en SD pesa `262 KB` sin comprimir (64 juegos = 16.4 MB de E/S en SD al iniciar).
  - **`sysmodule` (`4200000000000562`):** Mantiene `INNER_HEAP_SIZE = 0xE0000` (896 KB) en `pool_partition = 2`. **No requiere ni debe incrementarse** bajo FW 23.0.1.

---

## 3. Catálogo de Optimizaciones Propuestas

Las optimizaciones están ordenadas por relación **impacto / riesgo** (`P0` = máxima prioridad, `P3` = mejora estructural avanzada).

### Prioridad P0 — Impacto Crítico en Rendimiento, Riesgo Muy Bajo

| ID | Optimización | Fase | Ubicación clave |
|---|---|---|---|
| **OPT-01** | Activar `reader->PrioritizeSoftwareAes()` (ARMv8-A `aese`/`aesmc` in-place) | Runtime | [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L917-L935) |
| **OPT-02** | Control de verbosidad de logs (`vgc_log_level`) + eliminar `FsWriteOption_Flush` por línea | Montaje y Runtime | [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L1536-L1577), `ncm` (`NcmDiagLogV`), [vgc_debug.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/common/vgc_debug.c#L28-L122) |
| **OPT-03** | Caché de `NcaHeaderKey1/2`, consultas O(1) para cmds 606/610/618 y caché TitleKey dinámica (64–128) | Montaje | [fssystem_file_system_proxy_api.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp#L266-L269), [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L752-L888), [fs_mitm_service.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp#L1256-L1341) |
| **OPT-04** | Rebalanceo de memoria (neto 0 KB) para ampliar `BufferManagerHeapSize` (1 MB → 3 MB) | Runtime | [amsmitm_main.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/amsmitm_main.cpp#L27), [fssystem_file_system_proxy_api.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp#L34-L37) |
| **OPT-05** | Reducir tormenta de polling SD (~100 → ~4–8 IPC/s) y desactivar `vgcNetLogPoll` sin config | Runtime | [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L2101-L2106), [sysmodule/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/sysmodule/main.c#L705-L756), [net_logger.h](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/sysmodule/net_logger.h#L156-L194) |

#### Detalle técnico de propuestas P0

- **`OPT-01` — Descifrado AES-CTR nativo ARMv8-A in-place (`PrioritizeSoftwareAes()`)**
  - **Cambio:** Llamar a `reader->PrioritizeSoftwareAes();` en `OpenVirtualNcaReader()` ([fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L933)) cuando `!has_rid && has_ikey`.
  - **Por qué es seguro:** Como verificamos en [fssystem_nca_file_system_driver.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_file_system_driver.cpp#L452-L475) y [líneas 825-890](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_nca_file_system_driver.cpp#L825-L890), los NCAs con `RightsId != 0` (DLCs con clave sellada de `spl:es`) entran primero en `if (m_reader->HasExternalDecryptionKey())` y **permanecen intactos en `AesCtrStorageExternal`**. Para los NCAs estándar (`RightsId == 0`, base + updates BKTR), `sw_storage` usa `DecryptionKey_AesCtr` ya desenvuelta en RAM y la implementa con ensamblador hardware ARMv8-A `aese`/`aesmc` de `libvapours`.
  - **Impacto esperado:** **+25 % a +55 % de mejora en velocidad de lectura descifrada** (especialmente en cargas con muchos bloques de 16–256 KB y parches BKTR), eliminación de miles de IPCs+SMCs a TrustZone por minuto, eliminación de `memcpy` doble y liberación total del pool `PooledBuffer` y del caché de 3 keyslots de `spl:fs`.
  - **Ventajas:** Cambio de ~3 líneas, menor consumo de memoria (no reserva `hw_storage` ni `SwitchStorage`), cero dependencias externas.
  - **Riesgos y mitigación:** Uso marginal de CPU Cortex-A57 en el hilo servidor de `ams_mitm` (en ARMv8 con instrucciones `aese`/`aesmc` a 1.02 GHz, 100 MB/s consumen < 15 % de 1 núcleo, y el límite real de SD/USB es 40–95 MB/s, por lo que el impacto en FPS es despreciable; además se evita el cambio de contexto completo a EL3/TrustZone en el mismo CPU). Mitigación: validar con 2–3 juegos exigentes en streaming (ej. mundo abierto con parche BKTR) y un juego con DLCs `RightsId != 0`.

- **`OPT-02` — Niveles de log configurables + eliminación de `FsWriteOption_Flush` por línea**
  - **Cambio:** Introducir un flag único cacheado al arranque (por defecto `errores y eventos críticos de montaje/expulsión`; modo `verbose` activable vía archivo bandera `/atmosphere/vgc_verbose.flag` o clave INI solo al depurar). Desactivar `VgcOnUnhandledMitmCommand` y las trazas por comando de `NcmDiagLogV` en modo normal. Donde se escriba log, usar búfer RAM ligero o apertura persistente sin `FsWriteOption_Flush` por línea (haciendo flush solo en eventos de error o cambio de estado).
  - **Impacto esperado:** **Reducción de 1.5 s a 4+ s en montaje/arranque de Super-XCIs** y eliminación completa de bloqueos de 3–100 ms por contención multi-proceso sobre `vgc_debug.log`.
  - **Ventajas:** Alarga la vida útil de la microSD (menos escrituras de metadatos FAT32/exFAT), mantiene intacta la capacidad de diagnóstico completo al activar el modo verbose cuando haga falta.
  - **Riesgos y mitigación:** Menor detalle en logs si ocurre un fallo inesperado; mitigado manteniendo siempre activos todos los `[ERR]`/`[WARN]` y transiciones clave (`Mount`/`Unmount`/`USB attach`).

- **`OPT-03` — Caché de `NcaHeaderKey1/2`, consultas O(1) en índice NCA y caché de TitleKeys escalable**
  - **Cambio:**
    1. En `g_vgc_nca_crypto_cfg` ([fssystem_file_system_proxy_api.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp#L266-L269)), envolver `generate_key` para cachear en RAM los 32 bytes de `NcaHeaderKey1` y `NcaHeaderKey2` tras la primera derivación. En `EnsureMountedXciNcaIndexLocked()`, descifrar `0xC00` bytes con `crypto::DecryptAes128Xts` directamente sin generar `DecryptionKey_AesCtr` por cada NCA.
    2. Añadir `u8 rights_id[0x10]` a `CachedXciNcaEntry` y servir cmds `606`, `610` y `618` para rutas `@Gc` directamente desde el índice en RAM (`O(1)`/`O(log N)` sin re-abrir XCI ni `spl:fs`).
    3. Reemplazar el array fijo `MaxCachedTitleKeys = 8` por una tabla de **128 entradas** (o `std::vector` limpiado al desmontar) y pre-indexar todos los `.tik` del XCI en una única pasada al primer `RightsId != 0`, manteniendo abierta la sesión `spl:es` durante el lote si hay varios `.tik`.
  - **Impacto esperado:** Indexado de un Super-XCI de 198 NCAs pasa de **594 IPCs `spl:fs` → 0 IPCs** (tras boot); cmds 606/610/618 pasan de ~2–5 ms cada uno a **< 0.01 ms**; carga de juegos con 30–90 DLCs elimina decenas de escaneos completos de `.tik`.
  - **Riesgos y mitigación:** `NcaHeaderKey1/2` nunca cambian tras el arranque; `g_nca_index_entries` y `g_titlekey_cache` ya se invalidan en cada transición de montaje/expulsión ([fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L2123-L2132)).

- **`OPT-04` — Rebalanceo neto-cero de `BufferManagerHeapSize` en `ams_mitm`**
  - **Cambio:** Rebalancear las reservas estáticas de `ams_mitm` sin incrementar la huella total en el *System Pool* de FW 23.0.1:
    - `MallocBufferSize`: `12 MB → 9.5 MB` ([amsmitm_main.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/amsmitm_main.cpp#L27)) — *(verificando previamente pico real de heap)*.
    - `BufferManagerHeapSize`: **`1 MB → 3 MB`** (de 64 a **192 bloques de 16 KB**, [fssystem_file_system_proxy_api.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp#L37)).
    - Los `512 KB` restantes se asignan a ampliar la caché de bloques USB (`OPT-06`, 256 KB → 768 KB). **Incremento neto de RAM del sistema = 0 KB.**
  - **Impacto esperado:** Permite alojar simultáneamente todo el árbol hash IVFC, los nodos `IndirectTable`/`AesCtrExTable` de BKTR y bloques calientes de RomFS sin expulsión mutua, reduciendo lecturas redundantes a SD/USB y recálculos SHA-256 en **30 %–60 %** en juegos con parches BKTR y gran cantidad de archivos pequeños.
  - **Riesgos y mitigación:** Reducir `g_malloc_buffer` por debajo del pico real provocaría OOM en `ams_mitm`. Mitigación: instrumentar temporalmente el pico de `malloc` durante pruebas con Super-XCI + USB + LayeredFS antes de fijar el valor final (alternativa conservadora: `MallocBufferSize = 10 MB`, `BufferManagerHeapSize = 2.5 MB`, `UsbBlockCache = 768 KB`).

- **`OPT-05` — Reducción drástica del sondeo SD en segundo plano**
  - **Cambio:**
    1. En `sysmodule/main.c` + `net_logger.h`: si no existe `sdmc:/atmosphere/vgc_netlog.ini` (o `enabled=0`), **desactivar por completo `vgcNetLogPoll()`** (re-comprobando el INI solo en montaje o cada 30 s, nunca haciendo `stat(vgc_debug.log)` a 10 Hz).
    2. Escalar adaptativamente el polling de `VgcEventWatcherThreadFunc` y `sysmodule`: mientras un juego está activo (ej. sin actividad de `XCI Loader NX`), reducir la cadencia de **25 ms (40 Hz) → 200–250 ms (4–5 Hz)** (y `pollUsbNotifyFile` de 100 ms → 500 ms), o activar cadencia rápida (25 ms) solo durante transiciones/cuando la app está abierta. *(Como evolución definitiva en Fase 3, `OPT-14` elimina el polling por completo vía IPC/evento).*
  - **Impacto esperado:** Baja de **~90–100 IPCs SD/s → ~6–10 IPCs SD/s** (reducción > 90 % de contención SDIO en gameplay), mejorando la fluidez del streaming RomFS en microSD y reduciendo picos de latencia (*frame-time spikes*).
  - **Riesgos y mitigación:** Con 200–250 ms en reposo, un montaje iniciado desde `XCI Loader NX` solo tardaría ~100 ms extra en detectarse si no se activa el modo rápido; mitigado con el modo rápido automático o mediante `OPT-14`.

---

### Prioridad P1 — Alto Impacto en USB, Overlay y Pre-Montaje

| ID | Optimización | Fase | Ubicación clave |
|---|---|---|---|
| **OPT-06** | Motor USB: SCSI `128 KB` (y `256 KB` opcional USB 3.0), `BlockCache` 768 KB + *read-ahead* secuencial, `DirCache` sin copias | Runtime USB | [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L253-L344), [L943-L1025](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L943-L1025), [L1859-L1990](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L1859-L1990) |
| **OPT-07** | Montaje USB rápido: eliminar 3 lecturas redundantes de raíz, cálculo diferido de espacio libre, corregir `vol->space_valid` exFAT y optimizar NTFS | Pre-Montaje y USB | [fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L1789-L1832), [L2371-L2734](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L2371-L2734), [L4525-L4542](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L4525-L4542) |
| **OPT-08** | Caché de anclas y presencia de CoW en `UsbSwitchOverlayFileSystem` + dedup $O(N \log N)$ | Runtime Overlay | [fsmitm_usb_switch_fs.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb_switch_fs.cpp#L208-L235), [L596-L805](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb_switch_fs.cpp#L596-L805), [fs_mitm_service.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp#L654-L660) |
| **OPT-09** | Sonda de metadatos sin copiar NCAs de 32 MB a SD + handle `FILE *` persistente en `VgcContext` | Pre-Montaje | [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L1136-L1335), [vgc_core.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/common/vgc_core.c#L384-L429) |
| **OPT-10** | Precalentamiento asíncrono del índice NCA al montar + guardar `secure_offset`/`secure_size` en catálogo + arreglar fallback de 16 KB | Montaje | [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L562-L578), [L2154-L2185](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L2154-L2185), [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L2070-L2088) |

#### Detalle técnico de propuestas P1

- **`OPT-06` — Aceleración integral del transporte y caché USB Mass Storage**
  - **Cambios:**
    1. Elevar `MaxXferPerScsi` de `64 KB` → **`128 KB`** (aprovechando el `UsbDmaBufSize = 128 KB` ya reservado en memoria) con degradación automática a `64 KB` si un adaptador USB antiguo devuelve error STALL/timeout.
    2. Ampliar `BlockCache` de `16 × 16 KB (256 KB)` → **`48 × 16 KB (768 KB)`** (o `24 × 32 KB`) usando el presupuesto liberado en `OPT-04`, e implementar **read-ahead adaptativo** (cuando se detectan 2 fallos consecutivos en bloques adyacentes, leer 64 KB = 4 bloques en 1 solo comando SCSI y poblar 4 slots de caché a la vez).
    3. Añadir búsqueda directa en `DirCache` bajo `g_usb_lock` (`FindDirItemCachedLocked`) sin clonar el `std::vector<DirItem>` de hasta 143 KB.
    4. En `UsbWatcherThreadFunc`, espaciar las comprobaciones en estado `mounted` (ej. cada 2–3 s, omitiendo el sondeo si hubo tráfico USB exitoso en los últimos 2 s — señal viva de que el dispositivo sigue conectado) para eliminar micro-pausas sobre `g_usb_lock`.
  - **Impacto esperado:** **+30 % a +70 % de throughput efectivo en USB 3.0** en lecturas secuenciales/semi-secuenciales de XCI y reducción del 50 % en IPCs `usb:hs`; eliminación de picos de heap/latencia al abrir assets en USB.
  - **Riesgos y mitigación:** Algunos puentes USB-SATA antiguos o memorias USB 2.0 baratas limitan transferencias BOT a 64 KB. Mitigación: degradación automática y persistente por sesión (`vol->max_scsi_xfer = 64 KB`) al primer fallo en transferencia > 64 KB.

- **`OPT-07` — Montaje USB instantáneo, corrección exFAT `space_valid` y optimización NTFS**
  - **Cambios:**
    1. En `VgcUsbFileSystem::DoGetFreeSpaceSize` ([fsmitm_usb.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_usb.cpp#L4529-L4533)): comprobar `if (vol->space_valid)` en exFAT igual que ya hace NTFS (inmediato, 0 E/S cada 10 s!).
    2. En el montaje exFAT: recorrer el directorio raíz **una sola vez** capturando etiqueta de volumen, ubicación del allocation bitmap y entradas raíz simultáneamente (y poblar `DirCache` con ese resultado).
    3. Publicar `vgc_usb_state.bin` (dispositivo listo + lista de XCIs) **antes** de escanear el bitmap de espacio libre, calculando `free_space_bytes` inmediatamente después en segundo plano (o bajo demanda al primer `statvfs`).
    4. En NTFS (`NtfsListDirLocked`): pasar el registro `$MFT` ya leído a `NtfsCollectAttributeDataLocked` (evitando leerlo dos veces) y leer bloques contiguos de `$INDEX_ALLOCATION` en lotes de 32–64 KB en vez de 4 KB individuales.
  - **Impacto esperado:** Tiempo de detección y disponibilidad de discos USB 1–4 TB reducido en **60 %–85 %** (de varios segundos a < 0.5 s tras enumeración USB); eliminación total de bloqueos USB periódicos cada 10 s en `app_v2`.
  - **Riesgos y mitigación:** Durante los primeros ~200–500 ms tras conectar USB, la barra de espacio libre de `app_v2` mostraría capacidad pendiente hasta completar el cálculo en segundo plano (`has_space_info = false`), algo que la UI ya soporta limpiamente.

- **`OPT-08` — Caché de anclas y CoW en `UsbSwitchOverlayFileSystem`**
  - **Cambios:**
    1. Mantener una pequeña caché por instancia (ej. 32 entradas con invalidación al modificar/crear archivos o desconectar USB) de `(anchor_name → {is_usb_backed, has_cow_dir})`. Si una carpeta de port en USB no tiene archivos modificados en `/atmosphere/vgc_usb_overlay/<anchor>`, `DoOpenFile` / `DoGetEntryType` salta directamente las comprobaciones de ancla SD, CoW SD y whiteout SD.
    2. Reemplazar `ContainsNameCI()` ($O(N^2)$) por ordenación + deduplicación $O(N \log N)$ o conjunto hash ligero en `DoOpenDirectory`.
    3. Cachear en una variable estática el resultado de `settings::fwdbg::GetSettingsItemValue` en `OpenSdCardFileSystem` ([fs_mitm_service.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fs_mitm_service.cpp#L656)).
  - **Impacto esperado:** En ports/homebrew en USB con miles de archivos de recursos, reduce de **6 operaciones (4 IPCs SD fallidos + 2 búsquedas USB) → 1–2 operaciones** por archivo abierto, acelerando pantallas de carga de ports en **2×–4×**.
  - **Riesgos y mitigación:** Coherencia si el usuario o la app escribe un archivo CoW nuevo. Mitigación: actualizar/invalidar la entrada de caché del ancla afectada dentro de `DoCreateFile`, `DoDeleteFile`, `DoRenameFile` y `OnUsbVolumeDetached`.

- **`OPT-09` — Sonda de metadatos/carátulas sin copiar 32 MB a SD + `FILE *` persistente en `VgcContext`**
  - **Cambios:**
    1. **Opción óptima (cero escrituras en SD):** Habilitar en `OpenVgcRawNcaStorage` un prefijo seguro solo-lectura accesible desde `XCI Loader NX` (o ampliar el formato interno de sonda en `fs.mitm`) para montar un subrango `(xci_path, off, sz)` directamente en RAM/streaming sin copiar nunca `_probe_ctrl.nca` a SD.
    2. **Complemento / alternativa mínima sin tocar `fs.mitm`:** Copiar únicamente los primeros **`0xC00` bytes (3 KB)** del NCA candidato para consultar `ProgramId`/`ContentType` (o comprobar si es Control NCA) y copiar el NCA completo **únicamente cuando se confirme que es el Control NCA** (normalmente 1–2 MB, saltando 100 % de los `.cnmt.nca`, `Manual`, `LegalInfo` y `Data`).
    3. En [vgc_core.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/common/vgc_core.c#L384-L429), mantener un `FILE *cached_fp` (y `cached_part_idx` para splits `.xc0`/`.xc1`) dentro de `VgcContext` cerrado en `vgcClose()`, eliminando las cientos de llamadas `fopen/fclose` repetitivas en `vgcReadAbsoluteBytes()`.
  - **Impacto esperado:** Escaneo en frío de 20 juegos nuevos pasa de copiar **200–600 MB a la microSD** (y desgastarla) a **0 MB** (opción directa) o **< 20 MB** (pre-filtro 3 KB), reduciendo el tiempo de primer escaneo en **5×–10×**.
  - **Riesgos y mitigación:** En la opción directa, restringir el prefijo de sonda únicamente a rutas válidas dentro de un archivo `.xci` en SD/USB en modo solo lectura (`OpenMode_Read`) y solo para procesos autorizados (`XCI Loader NX`).

- **`OPT-10` — Precalentamiento asíncrono del índice NCA + eliminar re-parseo XCI al montar**
  - **Cambios:**
    1. Guardar `secure_offset` y `secure_size` directamente en `VgcV2GameEntry` durante el escaneo del catálogo para que `vgcV2MountGame()` no tenga que volver a llamar a `vgcOpen()` al pulsar Montar.
    2. En `VgcEventWatcherThreadFunc` ([fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L2163-L2185)), justo tras señalizar a `ns`/`ncm` el nuevo montaje, invocar `EnsureMountedXciNcaIndexLocked()` (o pre-poblar `XciMetaCache` + índice NCA inmediatamente) para aprovechar la ventana mientras `ns` reacciona.
    3. En el fallback `ResolveVirtualGameCardNcaPath()` ([fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L562-L576)), abrir 1 solo handle del XCI fuera del bucle y usar búfer de 64 KB.
  - **Impacto esperado:** Ahorra ~50–150 ms al lanzar el montaje desde USB/SD y evita que el primer IPC de `ns`/`ncm` se bloquee construyendo el índice.
  - **Riesgos y mitigación:** Si `ns` llega antes de terminar el precalentamiento, el mutex `g_nca_index_lock` ya garantiza espera segura y reutilización del índice recién construido.

---

### Prioridad P2 — Eficiencia de Catálogo, Memoria `app_v2` y Velocidad de Inicio

| ID | Optimización | Fase | Ubicación clave |
|---|---|---|---|
| **OPT-11** | Índice persistente de catálogo (`catalog_cache.bin`) + hot-plug USB incremental | Pre-Montaje | [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L1406-L1471), [L1774-L1827](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L1774-L1827) |
| **OPT-12** | Liberar `cover_rgba` tras hornear `cart_sprite` (-16 MB RAM) + caché de carátulas comprimida JPEG (VGCB v3) | Memoria y Pre-Montaje | [vgc_v2_render.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_render.c#L2080-L2245), [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L35-L45) |
| **OPT-13** | Búsqueda binaria + búfer de 32 KB en `applyLocalVersionsDatabase()` | Pre-Montaje | [vgc_v2_data.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/app_v2/vgc_v2_data.c#L656-L738) |

#### Detalle técnico de propuestas P2

- **`OPT-11` — Índice persistente de catálogo + hot-plug USB incremental:** Guardar un índice ligero `catalog_cache.bin` claveado por `(path, size_bytes, mtime)` con `package_id`, `title_id`, `secure_offset`, `secure_size`, `nca_count` y `cache_key`. Al iniciar `app_v2`, los XCIs sin cambios evitan `vgcOpen()`. Al conectar/desconectar USB, **conservar intactos en memoria todos los juegos de microSD** y escanear/añadir únicamente las entradas USB.
  - **Impacto:** Arranque en caliente de `XCI Loader NX` con 50 juegos en < **0.3–0.5 s**; hot-plug USB instantáneo sin recargar la biblioteca SD.
  - **Riesgos y mitigación:** Si un XCI es reemplazado manteniendo exactamente el mismo nombre y tamaño, incluir `mtime` (y permitir `[X]` forzar refresco completo).
- **`OPT-12` — Liberar `cover_rgba` tras `vgcV2BakeCartridgeSprite()` + caché `.vgcc` en JPEG:** Liberar `g->cover_rgba` inmediatamente tras hornear `g->cart_sprite` recupera hasta **16 MB de RAM** (-53 % de RAM gráfica en `app_v2`). Almacenar el JPEG original (~15–25 KB) en la caché `.vgcc` (manteniendo compatibilidad retroactiva con archivos `VGCB` actuales) reduce el espacio y la lectura de 64 carátulas en SD de **16.4 MB → ~1.2 MB** (10× menos E/S).
  - **Riesgos y mitigación:** Ninguno en el render actual (`cover_rgba` no se consulta fuera del bakeo). Si en el futuro un cambio de tema necesitara re-hornear el cuerpo del cartucho, bastaría re-decodificar el JPEG de ~20 KB desde caché o conservar el PNG/JPEG compacto en RAM (~1.2 MB total para 64 juegos en vez de 16 MB).
- **`OPT-13` — Búsqueda binaria en `versions_db.tsv`:** Ordenar un índice local de los `N` juegos por `base_tid` (o tabla hash pequeña de 128 cubetas) y usar `setvbuf` de 32 KB al leer `versions_db.tsv` → pasa de $O(M \times N)$ (~890k comparaciones) a $O(M)$ con lookup $O(1)$ (~14k iteraciones).

---

### Prioridad P3 — Evolución Arquitectónica (Post-validación de Fases 1 y 2)

| ID | Optimización | Fase | Ubicación clave |
|---|---|---|---|
| **OPT-14** | Señalización IPC / evento entre `app_v2`, `sysmodule` y `fs.mitm` (0 polling SD) | Montaje y Runtime | [sysmodule/main.c](file:///c:/Users/exbinario/Documents/desarrollo/antigravity/StratosNX-CFW/src_xci_loader/sysmodule/main.c), [fsmitm_vgc.cpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.cpp#L2092-L2209) |
| **OPT-15** | Evaluación de `BatchRead` (HOS 23.0.1 cmds 210–213) en `VgcBatchReadStorageAdapter` | Runtime | [fsmitm_vgc.hpp](file:///C:/Users/exbinario/Documents/desarrollo/antigravity/nintSwitch/atmosfork/atmosphere/stratosphere/ams_mitm/source/fs_mitm/fsmitm_vgc.hpp#L103-L106) |

#### Detalle técnico de propuestas P3

- **`OPT-14` — Sustituir el bus de archivos SD por un servicio IPC mínimo (`vgc:ctl`) o señalización dirigida:**
  - **Idea:** En lugar de sondear `vgc_cmd.bin` y `vgc_mounted.bin` desde la microSD, exponer un comando de control ligero (o reutilizar un servicio propio registrado por el sysmódulo con memoria/eventos mínimos, manteniendo `INNER_HEAP_SIZE <= 896 KB`) que despierte directamente el evento de `VgcEventWatcherThreadFunc`, manteniendo `vgc_mounted.bin` únicamente como persistencia de arranque en frío.
  - **Impacto:** **0 IPCs SD/s en reposo** durante el juego y reducción del handshake de montaje/swap de **~550–700 ms → ~120–180 ms** (eliminando las esperas fijas apiladas de 25+200+50+150+40+80 ms y confirmando la expulsión mediante evento kernel).
  - **Riesgos y mitigación:** Mayor superficie de cambio en `sm`/permisos del NPDM del sysmódulo; por eso se propone solo como **Fase 3** tras consolidar las mejoras P0/P1.
- **`OPT-15` — Implementación futura de `BatchRead` (HOS 23.0.1):**
  - **Idea:** Despachar los hasta 7 rangos de `BatchRead` contra `m_storage->Read()` en un solo cruce IPC (ordenando por offset si mejora la localidad de SD/USB).
  - **Riesgos y mitigación:** Atmosphère `1.12.2` upstream dejó `BatchRead` como `TODO` porque la semántica exacta de validación de buffers/errores parciales de HOS 23.0.1 requiere pruebas exhaustivas. Solo recomendable como experimento aislado tras medir si juegos concretos de SDK 20–23 lo invocan activamente.

---

## 4. Comparación Directa: Funcionamiento Actual vs. Optimizado

| Escenario / Métrica | Funcionamiento Actual | Con Optimizaciones (Fases 1 + 2) | Con Fase 3 (Arquitectura IPC) |
|---|---|---|---|
| **Descifrado RomFS / ExeFS / BKTR (`RightsId == 0`)** | `spl:fs` IPC → TrustZone SMC → Tegra SE DMA → `PooledBuffer` (≤ 512 KB, lock ≥ 256 KB) → `memcpy` | **ARMv8-A `aese`/`aesmc` in-place** (0 IPCs, 0 SMCs, 0 `PooledBuffer`, 0 `memcpy`) | Igual (+ potencial `BatchRead` HOS 23.0.1) |
| **Caché IVFC + tablas BKTR en `ams_mitm`** | `1 MB` (64 bloques de 16 KB) → expulsión constante con parches BKTR | **`3 MB` (192 bloques de 16 KB)** con **+0 KB netos** en *System Pool* | Igual |
| **Actividad SD en segundo plano durante gameplay** | **~90–100 IPCs SD/s** (40 Hz `fs.mitm` + 40 Hz cmd + 10 Hz usb + 10 Hz netlog) | **~6–10 IPCs SD/s** (> 90 % menos contención SDIO) | **0 IPCs SD/s** (100 % orientado a eventos) |
| **Logging durante montaje y ejecución** | Síncrono con `OpenSdFS` + `FsWriteOption_Flush` + retries (3–100 ms) en 4 procesos | Solo errores/eventos críticos por defecto (modo `verbose` bajo demanda) | Igual |
| **Indexado Super-XCI (198 NCAs / 90 DLCs)** | 594 IPCs `spl:fs` + caché TitleKey topeada en 8 (re-escaneo `.tik` desde DLC #9) | **0 IPCs `spl:fs`** tras boot + cmds 606/610/618 en **O(1) RAM** + caché 128 TitleKeys | Igual + precalentamiento inmediato por evento |
| **Transferencia y caché USB Mass Storage** | SCSI máx. `64 KB`, caché `256 KB` sin *read-ahead*, clon `143 KB` por directorio, `statvfs` exFAT re-lee todo el bitmap cada 10 s | SCSI **`128 KB`** (fallback seguro 64 KB), caché **`768 KB` + *read-ahead* 64 KB**, lookup directorio **0 copias**, `statvfs` exFAT **O(1) caché** | Igual |
| **Detección inicial de disco USB (1–2 TB)** | 4 lecturas raíz (exFAT) + escaneo síncrono de bitmap antes de publicar XCI | **1 lectura raíz** + publicación inmediata de XCI + cálculo de espacio diferido (**60–85 % más rápido**) | Igual |
| **Apertura de assets en USB Overlay (`sdmc:/switch`)** | 4 IPCs SD fallidos + 2 recorridos USB por archivo; merge dir $O(N^2)$ | **0–1 IPC SD + 1 lookup USB** con caché de anclas/CoW; merge dir $O(N \log N)$ (**2×–4× más rápido**) | Igual |
| **Escaneo en frío de carátulas/metadatos** | Copia NCAs completos (hasta 32 MB) a SD + 128–256 `fopen/fclose` por NCA + 3× `NcaReader` | **0 MB escritos a SD** (sonda directa) o **pre-filtro 3 KB** + 1 `FILE *` persistente (**5×–10× más rápido**) | Igual |
| **Arranque en caliente y hot-plug USB (`app_v2`)** | Re-parsea todos los XCIs SD + re-lee `262 KB`/juego + retiene `30 MB` de bitmaps (64 juegos) | Índice `catalog_cache.bin` + hot-plug solo USB + caché JPEG (~20 KB) + libera `cover_rgba` (**-16 MB RAM**) | Igual |
| **Latencia de handshake Montar / Swap** | ~550–700 ms de esperas fijas + re-parseo XCI + indexado perezoso + flushes de log | ~300–450 ms sin re-parseo XCI, sin tormenta de logs y con índice precalentado | **~120–180 ms** por eventos directos |
| **Estabilidad FW 23.0.1 (`pool_partition = 2`)** | Sysmódulo 896 KB / `ams_mitm` ~16.9 MB BSS | **Idéntica** (sysmódulo intacto 896 KB; `ams_mitm` incremento neto **0 KB**) | Idéntica (validando límites NPDM) |

---

## 5. Plan de Implementación Sugerido por Fases (Pendiente de tu Aprobación)

Para maximizar la ganancia minimizando riesgos y aislar claramente cada bloque en pruebas reales sobre la Switch Mariko V2 (`23.0.1`):

> [!TIP]
> **Recomendación:** Aprobar primero la **Fase 1** (cambios quirúrgicos, máximo impacto inmediato en tiempos de carga y montaje, riesgo mínimo), probarla en consola y, una vez confirmada su estabilidad, avanzar a la **Fase 2**.

1. **Fase 1 — Quick Wins de Máximo Impacto (Riesgo Muy Bajo):**
   - `OPT-01`: Activar `reader->PrioritizeSoftwareAes()` para NCAs `RightsId == 0` (Base + BKTR).
   - `OPT-02`: Niveles de log (`vgc_log_level` por defecto en errores/eventos, modo verbose activable por bandera) eliminando la tormenta de `FsWriteOption_Flush` en `ncm`/`fs.mitm`/`vgc_debug.c`.
   - `OPT-03`: Caché de `NcaHeaderKey1/2`, servicio O(1) para cmds 606/610/618 y ampliación de caché de TitleKeys (8 → 128) con pre-indexado `.tik`.
   - `OPT-05`: Desactivar `vgcNetLogPoll()` sin configuración y bajar cadencia de polling SD en reposo.
   - Parches puntuales de riesgo cero de `OPT-06`/`OPT-07`: corregir `vol->space_valid` en exFAT, eliminar copia de `std::vector<DirItem>` en `DirCache` USB y cachear `settings::fwdbg` en `OpenSdCardFileSystem`.

2. **Fase 2 — Motor de Lectura, Cachés de Memoria, USB/Overlay y Pre-Montaje (Riesgo Bajo-Moderado):**
   - `OPT-04`: Rebalanceo neto-cero de `BufferManagerHeapSize` (`1 MB → 3 MB`) y ampliación de `UsbBlockCache` (`256 KB → 768 KB`).
   - `OPT-06` + `OPT-07`: `MaxXferPerScsi = 128 KB` (con fallback automático a 64 KB), *read-ahead* secuencial USB de 64 KB, montaje USB con 1 lectura raíz + espacio libre diferido y optimización NTFS (`$MFT` + `$INDEX_ALLOCATION` en lotes).
   - `OPT-08`: Caché de anclas/CoW y deduplicación $O(N \log N)$ en `UsbSwitchOverlayFileSystem`.
   - `OPT-09` + `OPT-10`: Sonda de metadatos sin copias de 32 MB + `FILE *` persistente en `VgcContext` + precalentamiento del índice NCA + guardar `secure_offset`/`secure_size` en catálogo.
   - `OPT-11` + `OPT-12` + `OPT-13`: Índice persistente `catalog_cache.bin`, hot-plug USB incremental, liberar `cover_rgba` tras bakeo (-16 MB RAM), caché de carátulas JPEG y búsqueda rápida en `versions_db.tsv`.

3. **Fase 3 — Mejoras Estructurales Opcionales (Riesgo Moderado, tras validar Fases 1 y 2):**
   - `OPT-14`: Señalización orientada a eventos/IPC (0 polling SD y handshake ~120–180 ms).
   - `OPT-15`: Pruebas controladas de `BatchRead` en HOS 23.0.1.

---

*Quedo a la espera de tu revisión para que indiques qué fases u optimizaciones específicas (`OPT-01` .. `OPT-15`) autorizas implementar.*
