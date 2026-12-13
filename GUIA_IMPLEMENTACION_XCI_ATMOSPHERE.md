# Guía Técnica Completa: Ejecución de Archivos `.xci` sin Instalación en Nintendo Switch con Atmosphère

> **Entorno validado en hardware real:** Nintendo Switch Mariko V2 (`EmuMMC RAW`), **Horizon OS `23.0.1`** (base actualizada con soporte hasta `23.6.0`), **Atmosphère `1.12.3-master-48d32d177`** (`sys-patch` activo para parches de firma).  
> **Estado verificado:** Montaje en Menú Home (Fase A), arranque de `ExeFS` vía `Loader`, lectura de `RomFS` en tiempo real desde `.xci` e intercambio en caliente (*hot-swap*) sin reiniciar **100 % validados en consola real** (cero *crash/fatal reports*), más extensión de soporte USB Mass Storage (**NTFS/exFAT** con *hot-plug* y rechazo explícito de FAT32) e interfaz gráfica `v3.1` con carátulas reales.

---

## 1. ¿Por qué Atmosphère no ejecuta `.xci` directamente? (Los 5 muros técnicos)

Un archivo `.xci` (*NX Card Image*) es el volcado crudo de un cartucho físico de Nintendo Switch: contiene una cabecera firmada (`0x000..0x1FF`, con firma RSA en `0x000` y `CardHeader` `"HEAD"` en `0x100`) y un sistema de archivos jerárquico **HFS0** (normalmente en `0xF000` o `0x10000`) con hasta cuatro particiones (`update`, `normal`, `secure`, `logo`). Dentro de `secure` residen los archivos `.nca` cifrados (programa, control, metadatos `.cnmt.nca`, manual/datos).

Para que Horizon OS `23.0.1` monte y ejecute un `.xci` almacenado en microSD o USB **sin instalarlo**, hay que resolver cinco bloqueos arquitectónicos profundos:

1. **Detección física e interfaz de cartucho (`fs`):** Horizon OS espera una señal de inserción de cartucho (`GPIO 15` + evento IPC `OpenGameCardDetectionEventNotifier`, `fsp-srv cmd 501`) y consulta el estado, certificado y cabecera de la tarjeta mediante `IDeviceOperator` (`fsp-srv cmd 400`, comandos `200..225`).
2. **Aislamiento de `ncm` y `loader` frente a `fs.mitm` (`sm`):** Por diseño de Atmosphère, `sm` prohíbe interceptar (`IsMitmDisallowed`) procesos críticos de arranque como `ncm` y `loader` para evitar *deadlocks* circulares con `ams_mitm`. Además, ambos abren y cachean su sesión `fsp-srv` en el arranque temprano, **antes** de que `fs.mitm` exista. Sin intervenir aquí, `ncm` siempre consulta la ranura física vacía del `fs` real.
3. **Validaciones modernas de Horizon OS `18.0.0–23.0.1` (Switch 2 / T2):** El comando `IDeviceOperator 222` (`GetGameCardCardHeader`, `0x600 B`) lee `Flags2` en el byte `0x11D`. Si los offsets no coinciden al byte con la estructura real `nn::gc::GameCardCardHeader`, Horizon OS `23.0.1` interpreta el cartucho como una tarjeta de Nintendo Switch 2 y aborta el montaje.
4. **Rechazo `2002-5320` de `DistributionType::GameCard` en `@Sdcard:`:** Aunque se extraiga o redirija un `.nca` del XCI a una ruta `@Sdcard:/...`, el servicio `fs` real de Horizon OS **prohíbe abrir desde SD cualquier NCA cuya cabecera marque `DistributionType == GameCard (0x01)`**, devolviendo `2002-5320`. La única solución limpia es **descifrar y montar los NCAs directamente dentro de `ams_mitm`** usando `ams::fssystem` y las claves hardware de `spl:fs`.
5. **Arranque de código (`ExeFS`) en `Loader` y `RomFS` en el proceso del juego:** Desde FW `20.0.0+`, `Loader` abre el `ExeFS` vía `fsp-ldr` (no `fsp-srv`) esperando `CodeVerificationData`; además, `AM` (`0x010000000000001E`) necesita estar interceptado desde el arranque y el juego retail (sin permisos BIS/SD/DeviceOperator) abre su `RomFS` con `fsp-srv cmd 200` dentro de una sesión de dominio donde cada objeto virtual necesita un `DomainObjectId` libre de colisiones.

---

## 2. Arquitectura Final de Extremo a Extremo

El sistema se divide en **tres capas coordinadas** que comparten archivos de estado mínimos en `sdmc:/atmosphere/` y un único archivo de depuración (`sdmc:/atmosphere/logs/vgc_debug.log`):

```mermaid
flowchart TD
    APP["xci_loader.nro v3.1<br/>(Galería 4x2, carátulas NCA, SD+USB hot-plug)"]
    SYS["Sysmódulo 4200000000000562<br/>(Heap 896 KB, GPIO 15, OSD 480x64)"]
    STATE["sdmc:/atmosphere/<br/>vgc_cmd.bin · vgc_mounted.bin<br/>vgc_status.bin · vgc_usb_state.bin"]
    MITM["ams_mitm.kip (fs.mitm)<br/>fsmitm_vgc + Motor NCA fssystem<br/>fsmitm_usb (usb:hs NTFS/exFAT)"]
    SM["sm.kip<br/>(Desbloqueo runtime fsp-srv<br/>para NCM y Loader)"]
    SYSPROCS["Horizon OS 23.0.1<br/>NS (0x1F) · NCM (0x02) · AM (0x1E)<br/>Loader (0x01) · Juego Retail"]
    STORAGE["Archivos .xci reales<br/>microSD (sdmc:/) o USB (NTFS/exFAT)"]

    APP -- "Escribe vgc_cmd.bin / lee vgc_usb_state.bin" --> STATE
    SYS -- "Lee vgc_cmd.bin / escribe vgc_mounted.bin + GPIO 15" --> STATE
    MITM -- "Vigila vgc_mounted.bin (200 ms) / publica vgc_usb_state.bin" --> STATE
    MITM -- "Lee sectores/extents directamente" --> STORAGE
    SM -- "Enruta sesiones fsp-srv frescas" --> MITM
    SYSPROCS <-- "IPC fsp-srv + IDeviceOperator + IEventNotifier" --> MITM
    APP -- "fsp-srv cmd 206 @Usb*: / Control NCA" --> MITM
```

### Ciclo de vida completo al pulsar `[A]` sobre un `.xci`

1. **`xci_loader.nro`** valida la cabecera XCI/HFS0 (en microSD o USB vía `fsp-srv cmd 206`), escribe `vgc_mounted.bin` y envía `vgc_cmd.bin` (`command = 1`) al sysmódulo `4200000000000562`.
2. **Sysmódulo `4200000000000562`** valida el XCI, pulsa `GPIO 15` (`HIGH → LOW`), escribe `vgc_status.bin`, muestra el banner OSD y cierra su handle local.
3. **`xci_loader.nro`** recibe la confirmación y regresa limpiamente al Menú Home (`appletPerformSystemButtonPressingIfInFocus(HomeButtonShortPressing)` + `appletRequestExitToSelf()`).
4. **Despertar de `ns` y `ncm` (Fase A — Icono en Menú Home):**
   - El hilo `ams.mitm.vgc_ev` en `ams_mitm` detecta el cambio en `vgc_mounted.bin` y dispara el `os::SystemEvent` de `VirtualGameCardEventNotifier` (`cmd 501`).
   - `ns` (`0x1F`) consulta `IDeviceOperator`: `200 IsGameCardInserted` (`true`) → `202 GetGameCardHandle` (`0x56474301`) → `203 GetGameCardUpdatePartitionInfo` → `222 GetGameCardCardHeader` (devolviendo los primeros `0x200 B` reales del `.xci` con `Flags2 = 0x00`) → `220 GetGameCardCompatibilityType` (`0`) → `205 GetGameCardAttribute` (`0`).
   - `ns` pide a `ncm` activar `StorageId::GameCard`. `ncm` abre una sesión fresca de `fsp-srv` (autorizada en runtime por `sm.kip` hacia `fs.mitm`), obtiene el handle `0x56474301` y monta la partición `secure` HFS0 (`cmd 31 OpenGameCardFileSystem`) directamente sobre el `.xci`.
   - `ncm` y `ns` consultan `618 GetProgramId`, `610 GetRightsIdAndKeyGenerationByPath` y abren `.cnmt.nca` y el Control NCA (`cmd 10 OpenFileSystemWithId` con `type = 5` y `type = 3`), descifrados **al vuelo desde el `.xci`** por nuestro motor NCA nativo en `ams_mitm`. El icono y título reales del juego aparecen en el Menú Home.
5. **Ejecución del juego (Fase B — `ExeFS` + `RomFS`):**
   - Al pulsar el icono del juego, `AM` (`0x1E`, interceptado desde el arranque) coordina el lanzamiento y `ns` monta `Logo` (`type = 2`).
   - `Loader` (`0x01`) detecta la ruta `@Gc...56474301:` en `fs_code.cpp` y abre el `ExeFS` (`type = 0`) por sesión fresca de `fsp-srv` hacia `fs.mitm` (`cmd 10`), omitiendo la validación `fsp-ldr` de `CodeVerificationData` solo cuando `!has_data` en `StorageId::GameCard`.
   - Ya en ejecución, el propio proceso retail del juego llama a `fsp-srv cmd 200 OpenDataStorageByCurrentProcess` (o `201/202/204/205/210..213`). `fs.mitm` busca el Program NCA del `program_id` en el índice del XCI montado, abre la sección `RomFS` descifrada vía `fssystem::NcaReader` y la devuelve anclada a un `DomainObjectId` virtual de la reserva `0x3E00..0x3FFF`.
   - Los archivos de guardado (*SaveData*) no se interceptan y se reenvían íntegramente al `fs` real de Horizon OS.
6. **Hot-Swap sin reiniciar:** Al seleccionar otro `.xci`, el sysmódulo pulsa `GPIO 15` (`HIGH/INPUT` → `LOW`), `fs.mitm` emite transición `mounted=0` → `mounted=1`, invalida el índice NCA anterior y construye el nuevo índice para el segundo `.xci`.

---

## 3. Modificaciones Finales Detalladas (Archivo por Archivo)

En el fork de Atmosphère (`1.12.3-master-48d32d177`) se modificaron únicamente **4 KIPs** (`sm.kip`, `ncm.kip`, `loader.kip` y `ams_mitm.kip`, totalizando 16 archivos modificados y 4 archivos nuevos en `fs_mitm`), acompañados del sysmódulo `4200000000000562` y la app `xci_loader.nro`.

### 3.1. `sm.kip` — Autorización MITM en runtime sin *deadlock*

- **Archivo:** `stratosphere/sm/source/impl/sm_service_manager.cpp` (`GetServiceHandleImpl`)
- **Qué hace:**
  - En Atmosphère original, `IsMitmDisallowed(program_id)` bloquea que `NCM` y `Loader` reciban sesiones MITM porque durante el arranque `ams_mitm` depende de `ncm` (y `loader` arranca antes que `ams_mitm`).
  - Se añadió una excepción quirúrgica exclusivamente para el servicio `"fsp-srv"` **solo después** de que `NCM` o `Loader` ya hayan arrancado y registrado sus propios servicios `"ncm"` / `"ldr:pm"`:
    - Comprueba `GetServiceInfo("ncm")->owner_process_id == process_id` (`is_runtime_ncm_fsp`) y `GetServiceInfo("ldr:pm")->owner_process_id == process_id` (`is_runtime_ldr_fsp`).
    - Se aplica tanto si `GetProcessInfo(process_id)` existe como si es un proceso inicial no registrado en `g_process_list`, pasando `ncm::SystemProgramId::Ncm` o `ncm::SystemProgramId::Loader` a `GetMitmServiceHandleImpl`.
- **Por qué es seguro:** Durante el arranque temprano ni `"ncm"`/`"ldr:pm"` ni el MITM de `"fsp-srv"` están registrados todavía, por lo que el arranque sigue exactamente la ruta oficial sin ningún riesgo de bloqueo circular.

---

### 3.2. `libstratosphere` + `ncm.kip` — Sesión `fsp-srv` fresca diferida para GameCard

Debido a que `ncm` inicializa y cachea su conexión global `fsp-srv` al inicio del sistema (antes de que `ams_mitm` registre el MITM), cualquier llamada estándar de `ncm` a `fs::*` salta `fs.mitm`.

- **`libraries/libstratosphere/include/stratosphere/fs/fs_game_card.hpp`** y **`source/fs/fs_game_card.cpp`**:
  - Implementa `EnsureFreshFspService()`, protegido con `os::SdkMutex`, que abre **de forma diferida en tiempo de ejecución** una nueva sesión `"fsp-srv"` vía `smGetService`, la convierte a dominio (`serviceConvertToDomain`) y ejecuta `SetCurrentProcess` (`cmd 1`). Al haberse iniciado ya `ncm` y `ams_mitm`, `sm.kip` enruta esta sesión directamente hacia `fs.mitm`.
  - Expone 5 funciones VGC sobre esa sesión fresca:
    1. `GetGameCardHandleViaFreshFsp(GameCardHandle *out)` (`cmd 400` → `IDeviceOperator cmd 202`).
    2. `MountGameCardPartitionViaFreshFsp(name, handle, partition)` (`cmd 31 OpenGameCardFileSystem` → envuelto en `RemoteFileSystem` y montado en el VFS interno de `libstratosphere`).
    3. `MountContentViaFreshFsp(name, path, attr, content_type)` (`cmd 10 OpenFileSystemWithId` para `@Gc*`).
    4. `GetRightsIdViaFreshFsp(out, out_key_generation, path, attr)` (`cmd 610 GetRightsIdAndKeyGenerationByPath`).
    5. `GetProgramIdViaFreshFsp(out_program_id, path, attr)` (`cmd 618 GetProgramId`).
    6. `impl::OpenCodeFileSystemViaFreshFsp(out, path, attr, program_id)` (`cmd 10` con `FileSystemProxyType_Code = 0`, usado por `Loader`).
- **`libraries/libstratosphere/source/ncm/ncm_content_manager_impl.cpp`**:
  - En `case ncm::StorageId::GameCard:`, reemplaza `fs::GetGameCardHandle` y `fs::MountGameCardPartition` por `GetGameCardHandleViaFreshFsp` y `MountGameCardPartitionViaFreshFsp`.
- **`libraries/libstratosphere/source/ncm/ncm_content_meta_utils.cpp`**:
  - En `MountContentMetaByRemoteFileSystemProxy()`, redirige toda ruta que inicie con `"@Gc"` a `fs::MountContentViaFreshFsp(..., ContentType_Meta)`.
- **`libraries/libstratosphere/source/ncm/ncm_read_only_content_storage_impl.cpp`**:
  - En `GetRightsIdFromContentId` y `GetProgramId`, si `path.str` comienza por `"@Gc"`, llama a `GetRightsIdViaFreshFsp` y `GetProgramIdViaFreshFsp`.
- **`libraries/libstratosphere/source/sf/cmif/sf_cmif_service_dispatch.cpp`**:
  - Gancho débil `VgcOnUnhandledMitmCommand(interface_id_for_debug, cmd_id)` invocado cuando un comando MITM se reenvía sin manejador explícito (usado como trazador `[mitm][TRACE]` en `ams_mitm` durante la depuración de FW `23.0.1`).

---

### 3.3. `libstratosphere` + `loader.kip` — Montaje de `ExeFS` del XCI Virtual

En Horizon OS `20.0.0+` / `23.0.1`, `Loader` solicita el `ExeFS` del juego mediante `fsp-ldr::OpenCodeFileSystem` (que habla con el `fs` real y exige `CodeVerificationData`).

- **`libraries/libstratosphere/source/fs/fs_code.cpp`** (`OpenCodeFileSystemImpl`):
  - Si `path` coincide con una ruta de nuestro cartucho virtual (`strncmp(path, "@Gc", 3) == 0 && strstr(path, "56474301:") != nullptr`), pone a cero `out_verification_data` (`has_data = false`) y delega en `impl::OpenCodeFileSystemViaFreshFsp(out, path, attr, program_id.value)`, obteniendo el `ExeFS` (`PartitionFs`) directamente desde `fs.mitm` (`cmd 10, type = 0`).
- **`stratosphere/loader/source/ldr_process_creation.cpp`**:
  - Define `const bool is_vgc_code_fs = (static_cast<ncm::StorageId>(loc.storage_id) == ncm::StorageId::GameCard && !code_verification_data.has_data);`
  - Cambia la condición de verificación de firma de `fsp-ldr` a `if (meta->check_verification_data && !is_vgc_code_fs)`, manteniendo intactas todas las validaciones ACID/ACI, capacidades del kernel y firmas de juegos instalados o cartuchos físicos reales.

---

### 3.4. `libstratosphere` (`fssystem`) + `ams_mitm.kip` (`fs.mitm`) — El Corazón del Sistema

#### A. Motor NCA nativo sin bloqueo `2002-5320` (`fssystem_file_system_proxy_api.hpp/.cpp`)
- En `libraries/libstratosphere/source/fssystem/fssystem_file_system_proxy_api.cpp`, dentro de `InitializeForAtmosphereMitm()`, se inicializó un creador de almacenamiento NCA dedicado accesible mediante **`ams::fssystem::GetVgcStorageOnNcaCreator()`**.
- Reutiliza el generador de claves hardware (`spl:fs`), el `g_allocator` y el `g_buffer_manager` que `ams_mitm` ya inicializa para `Daybreak`/`sysupdater`, sin consumir memoria extra y sin afectar al creador estricto de actualizaciones del sistema.
- Permite abrir y descifrar **en vuelo** (AES-XTS para cabecera, AES-CTR / BKTR para particiones ExeFS/RomFS/Control/Logo/Meta) cualquier NCA directamente sobre un `VirtualGameCardStorage` apuntando al offset exacto dentro del `.xci`, eliminando por completo el error `2002-5320` de `@Sdcard:` y sin necesidad de copiar gigabytes a caché.

#### B. Servicios interceptados en `FsMitmService` (`fs_mitm_service.hpp/.cpp` y `fs_shim.h/.c`)
- **Procesos autorizados desde el arranque (`ShouldMitmProgramId`):** además de los estándar de Atmosphère (`Ns`, `Settings`, `Sdb`, `Glue` y todos los procesos no-sistema), se añadieron explícitamente:
  - `ncm::SystemProgramId::Ncm` (`0x0100000000000002`)
  - `ncm::SystemProgramId::Loader` (`0x0100000000000001`)
  - `AM` (`0x010000000000001E`)
- **Anclaje de `DomainObjectId` y Pool Virtual Alto (`0x3E00..0x3FFF`):**
  - En sesiones de dominio CMIF de Horizon OS, devolver un objeto virtual con un `DomainObjectId` colisionante o inválido rompe la sesión.
  - Para procesos del sistema (`ns`, `ncm`, `loader`, `am`), `SetAnchoredVirtualFileSystem` / `SetAnchoredVirtualStorage` / `SetAnchoredVirtualStorageForBatchRead` reservan un objeto remoto real (`fsOpenSdCardFileSystemFwd`, `fsOpenBisStorageFwd` o `fsOpenDeviceOperatorFwd`) cuyo ciclo de vida se ata al `std::shared_ptr` del objeto virtual mediante `AttachRemoteAnchor`.
  - Para **procesos retail (juegos)** y **apps homebrew** (que no poseen permisos BIS/DeviceOperator), se implementó un **pool de 512 IDs de dominio altos (`0x3E00..0x3FFF`, `< MaxDomainObjects = 0x4000`)** gestionado con bitmap atómico (`AllocateVgcVirtualDomainId` / `FreeVgcVirtualDomainId`), que nunca colisiona con los IDs bajos asignados por el `fs` real.
- **Tabla completa de comandos `fsp-srv` interceptados** (todo lo que no corresponde al XCI virtual o `@Usb*:` devuelve obligatoriamente `sm::mitm::ResultShouldForwardToSession()`):

| Cmd ID | Comando `fsp-srv` | Función en VGC |
| :---: | :--- | :--- |
| `2` | `OpenDataFileSystemByCurrentProcess` | Sirve `RomFS` como `IFileSystem` si el `program_id` cliente pertenece al XCI montado. |
| `7` | `OpenFileSystemWithPatch` | Sirve FS por `program_id` + `file_system_proxy_type` desde el índice NCA del XCI. |
| `8` / `10` | `OpenFileSystemWithIdObsolete` / `OpenFileSystemWithId` | Monta `ExeFS (0)`, `Rom (1)`, `Logo (2)`, `Control (3)`, `Manual (4)`, `Meta (5)` o `Data (6)` para `@Gc*:` y `@Sdcard:/atmosphere/vgc_cache/`. |
| `9` | `OpenDataFileSystemByProgramId` | Sirve `RomFS` por `program_id` desde el XCI montado. |
| `30` | `OpenGameCardStorage` | Expone `VirtualGameCardStorage` crudo para partición Normal (`0`), Secure (`1`) o Root (`2`). |
| `31` | `OpenGameCardFileSystem` | Monta `Sha256PartitionFileSystem` (HFS0) sobre `update (0)`, `normal (1)`, `secure (2)` o `logo (3)` del `.xci`. |
| `200` / `201` / `202` | `OpenDataStorageByCurrentProcess` / `ByProgramId` / `ByDataId` | Sirve el `IStorage` descifrado del `RomFS` / `Data` directamente desde el `.xci` para el juego en ejecución. |
| `204` / `205` | `OpenDataFileSystem/StorageWithProgramIndex` | Soporte multi-programa (`ProgramIndexMapInfo`) sobre el XCI montado. |
| `206` | `OpenDataStorageByPath` | Abre `IStorage` descifrado para `@Gc*:` / `vgc_cache/` **y** abre archivos `.xci` en USB (`@Usb0:/...` → `VgcUsbFileStorage`) para `xci_loader.nro` y el sysmódulo. |
| `210`–`213` | `*ForBatchRead` (FW `23.0.0+`) | Equivalentes `IStorageForBatchRead` envueltos con `VgcBatchReadStorageAdapter`. |
| `400` | `OpenDeviceOperator` | Envuelve siempre a `Ns`, `Ncm` y `AM` desde el arranque con `VirtualDeviceOperator` (reenviando todo si no hay XCI montado). |
| `501` | `OpenGameCardDetectionEventNotifier` | Devuelve `VirtualGameCardEventNotifier` (dispara eventos virtuales por software + reenvía físicos reales). |
| `606` | `GetRightsId` | Devuelve el `RightsId` del Program NCA si `storage_id == GameCard`. |
| `610` | `GetRightsIdAndKeyGenerationByPath` | Devuelve `key_generation` (`+0`) y `AlignedRightsId` (`+8`, alineado a 8 B según ABI CMIF) del NCA en `@Gc*:` / `vgc_cache/`. |
| `618` | `GetProgramId` | Devuelve el `ProgramId` real leído por `NcaReader` del NCA en `@Gc*:` / `vgc_cache/`. |
| `1007` / `1008` | `RegisterUpdatePartition` / `OpenRegisteredUpdatePartition` | Responde `OK` y redirige la partición de actualización a la partición `0` (`update` HFS0) del XCI. |

#### C. Emulación de Cartucho e Índice NCA (`fsmitm_vgc.hpp/.cpp`)
- **`IVgcDeviceOperator` / `VirtualDeviceOperator` (`cmd 200..225`):**
  - Al declararse con `AMS_SF_DEFINE_MITM_INTERFACE`, cualquier comando no-GameCard (SD, MMC, etc.) se reenvía automáticamente al `IDeviceOperator` real.
  - Comandos implementados: `200 IsGameCardInserted`, `202 GetGameCardHandle` (`0x56474301`), `203 GetGameCardUpdatePartitionInfo` (`cup_id = 0x0100000000000816, cup_version = 0`), `205 GetGameCardAttribute` (`0`), `206 GetGameCardDeviceCertificate` (lee `0x7000` del XCI), `207 GetGameCardAsicInfo`, `208 GetGameCardIdSet`, `211 GetGameCardImageHash` (lee SHA-256 Root HFS0 en `0x140`), `212` y `218` (`GetGameCardDeviceId*`: lee exactamente **8 bytes** de `PackageId` en `0x110..0x117`), `217 GetGameCardErrorReportInfo`, `219 ChallengeCardExistence`, `220 GetGameCardCompatibilityType` (`0`), `221 GetGameCardAsicCertificate` (`0x7000`), **`222 GetGameCardCardHeader`** (lee **`0x200 B` desde offset `0x0`** del `.xci`: `Signature` en `0x000..0x0FF` + `CardHeader` en `0x100..0x1FF` con `Flags2` en `0x11D = 0x00` + `0x200..0x5FF` en ceros), `223 SetGameCardSessionCreationDelay`, `224 GetGameCardApplicationIdList` (`count = 0`) y `225 RegisterGameCardConfigurationData`.
- **`VirtualGameCardStorage` (`ams::fs::IStorage`):**
  - Soporta de forma transparente rutas `sdmc:/...` (vía `FsFile`) y rutas `usb0:/...` (vía `usb::UsbOpenFile` y `usb::ReadUsbFile`).
  - **Soporte para XCI trimeados:** si una lectura toca los bytes de relleno final recortados (`0x200 B`) más allá del EOF físico, rellena la cola con `0x00` en lugar de fallar.
  - Implementa `OperateRange` (`OperationId::Invalidate` y `OperationId::QueryRange`) requerido por `fssystem::NcaReader`.
- **Índice NCA en memoria (`EnsureMountedXciNcaIndexLocked`):**
  - Al montarse un XCI, escanea la partición `secure` HFS0 y crea en memoria la tabla `(program_id, content_type, filename)` de hasta 128 NCAs. Esto permite que `cmd 2/7/9/200/201/202/204/205/210..212/606` resuelvan en microsegundos qué NCA corresponde a cada `program_id`.
  - Se invalida automáticamente cuando `VgcEventWatcherThreadFunc` detecta desmontaje (`mounted = 0`).

#### D. Soporte Nativo USB Mass Storage NTFS y exFAT (`fsmitm_usb.hpp/.cpp` y `fsmitm_module.cpp`)
- **Por qué reside en `ams_mitm`:**
  1. `ams_mitm` dispone de `12 MB` de heap, acceso inicial sin restricciones a `usb:hs` y `hosversionSet()` inicializado (orden de endpoints de FW `8.0.0+`).
  2. Cuando el usuario presiona `[A]` en `xci_loader.nro`, la app Homebrew se cierra para volver al Menú Home; tener `usb:hs` en `ams_mitm` permite que el juego siga haciendo *streaming* directo desde el disco/pendrive USB sin conflictos de sesión ni consumo de RAM en el sysmódulo `4200000000000562`.
  3. Evita dependencias externas sin soporte NTFS (el `libusbhsfs.a` ISC de devkitPro carece de NTFS y reserva `1 MiB`/dispositivo).
- **Funcionamiento interno:**
  - `MitmModule::ThreadFunction` arranca el hilo `ams.mitm.vgc_usb`, que espera a `NotifyQlaunchReady()` (señalado desde `FsMitmService::ShouldMitm` cuando arranca `qlaunch`) + `2 s` antes de invocar `usbHsInitialize()`.
  - Filtra dispositivos USB Mass Storage (`Class=0x08, SubClass=0x06, Protocol=0x50`), abre endpoints Bulk-IN/OUT con `usbHsIfOpenUsbEp(..., 1, desc->wMaxPacketSize, desc)` y buffers DMA alineados a página (`alignas(0x1000)` `4 KB` + `128 KB`), con caché LRU de `8 × 16 KB` y recuperación ante *stall* / *BOT Mass Storage Reset*.
  - Ejecuta `SCSI INQUIRY`, `TEST UNIT READY` + `REQUEST SENSE`, `READ CAPACITY (10/16)` y `READ (10/16)`.
  - Analiza tablas **SFD, MBR/EBR y GPT** (omitiendo particiones ESP/MSR):
    - **NTFS:** aplica fixup USA, lee `$MFT` incluso fragmentado, recorre directorios en `$INDEX_ROOT` (`0x90`) + `$INDEX_ALLOCATION` (`0xA0`), soporta `$ATTRIBUTE_LIST` (`0x20`) y fusiona *data runs* en una tabla de extents contiguos (`FileExtent`).
    - **exFAT:** lee entradas `0x85 / 0xC0 / 0xC1` (UTF-16LE → UTF-8) y construye extents tanto con `NoFatChain` como siguiendo la cadena FAT.
    - **FAT32 / FAT16 / FAT12:** se detectan y **se rechazan explícitamente** (`usable = false`, `has_fat32_usb = 1`, guardando `fat32_device_name` sin listar archivos), ya que no se admiten XCI cortados en USB.
  - Escanea `/`, `/games` y `/xci` (estrictamente archivos `.xci`) y publica atómicamente `sdmc:/atmosphere/vgc_usb_state.bin` incrementando `generation`.
  - **Hot-unplug seguro:** combina eventos `usbHsGetInterfaceStateChangeEvent` / `usbHsCreateInterfaceAvailableEvent` con sondeo ligero de respaldo; si se desconecta un USB que contenía el `.xci` montado, borra `vgc_mounted.bin` automáticamente para que `ns`/`ncm` detecten la extracción.

---

### 3.5. Sysmódulo `4200000000000562` (`src_xci_loader/sysmodule/` y `common/`)

- **Title ID:** `4200000000000562` (`atmosphere/contents/4200000000000562/exefs.nsp` + `flags/boot2.flag`).
- **Memoria acotada para FW `23.0.1` (`pool_partition = 2`):** `INNER_HEAP_SIZE = 0xE0000` (`896 KB`), `__nx_nv_transfermem_size = 0x40000` (`256 KB`), capa OSD `480×64`.
- **Inicialización crítica de `hosversionSet()` en `__appInit()`:**
  ```c
  setsysInitialize();
  setsysGetFirmwareVersion(&fw);
  hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
  setsysExit();
  ```
  *(Sin esto, `hosversionGet() == 0` provoca pantalla negra permanente; ver sección 5.)*
- **Funciones principales:**
  - Al arranque limpia archivos temporales previos, coloca `GPIO 15` en `INPUT` (ranura vacía), escribe `vgc_boot_ok.flag`, espera a que `qlaunch` (`0x0100000000001000`) esté activo (`pmdmntGetProcessId`) y muestra el banner OSD `SYSMODULO XCI LOADER OK`.
  - Vigila `sdmc:/atmosphere/vgc_cmd.bin` cada `50 ms`:
    - `command = 1` (Montar): valida el `.xci` vía `vgc_core.c` (soporta microSD, splits `.xc0/.xc1` en microSD y USB vía `cmd 206`), escribe `vgc_mounted.bin`, **cierra inmediatamente su handle local** (`vgcClose`) para no dejar descriptores colgados, pulsa `GPIO 15` (`HIGH → LOW`), escribe `vgc_status.bin` y muestra toast OSD (`CARTUCHO XCI MONTADO OK` o `CARTUCHO XCI USB MONTADO`).
    - `command = 2` (Expulsar): borra `vgc_mounted.bin`, pulsa `GPIO 15` (`HIGH → INPUT`) y muestra toast de expulsión.
- **Analizador XCI/HFS0 (`src_xci_loader/common/vgc_core.h/.c`):**
  - Layout estricto de cabecera XCI: `PackageId` (`0x110`, 8 B), `ValidDataEndAddress` (`0x118`, 4 B), tabla `RomSize` (`0x10D`: `0xFA=1GB, 0xF8=2GB, 0xF0=4GB, 0xE0=8GB, 0xE1=16GB, 0xE2=32GB`), `RootHfs0Offset` (`0x130`, 8 B).
  - Acepta recortes de padding final (`<= 1 MB`) en XCI trimeados validando cada NCA interno contra el tamaño físico real.
  - Detecta rutas `usb0:..usb7:` (`vgcIsUsbPath`) y las abre mediante `fsp-srv cmd 206` (`@Usb*:`) sin intentar splits `.xc0`.

---

### 3.6. Aplicación Homebrew `xci_loader.nro` (`v3.1.0`, `src_xci_loader/app/`)

- **Interfaz gráfica software `1280×720` RGBA8888 (`gui_render.h` + `main.c`):**
  - **Vista Galería 4×2 (predeterminada):** tarjetas con carátula oficial `168×168` (reescalada desde `256×256` nativo), mini icono pixel-art **`SD`** (cian) o **`USB`** (naranja) en cada juego, y panel derecho Hero (`216×216`) con datos y botón táctil `[A] MONTAR XCI E IR AL HOME`.
  - **Vista Técnica (`[R]` / `[L]` o botón táctil):** lista con miniaturas `48×48` + ficha completa XCI (`HEAD`, `Flags`, `Flags2`, `Root HFS0`, partición `secure` y lista de NCAs).
  - **Extracción real de metadatos y carátulas (`extractControlNcaMetadataAndCover`):** sondea los NCAs ligeros (`<= 16 MB`) de `secure` mediante `fsp-srv` (descifrados por nuestro motor NCA nativo en `fs.mitm`), lee `/control.nacp` (con `setInitialize()` y selección de idioma) y `/icon_*.dat` decodificado con `nanojpeg.h` (corregido con centinela `NJ_FINISHED = 100`), guardando caché binaria rápida `'VGCB'` en `sdmc:/atmosphere/vgc_cache/covers/<package_id>.vgcc`.
  - **Integración USB y Hot-Plug:** sondea los primeros 12 bytes (`generation`) de `vgc_usb_state.bin` cada ~250 ms; al conectar/desconectar USB actualiza el catálogo unificado automáticamente, muestra el indicador en cabecera (`USB: N XCI (NTFS/exFAT)` / `USB: FAT32 RECHAZADO!`) y despliega avisos destacados en rojo cuando el USB está en FAT32 (listando únicamente juegos de microSD).
  - **Regreso limpio al Menú Home sin avisos de error:** utiliza `appletPerformSystemButtonPressingIfInFocus(AppletSystemButtonType_HomeButtonShortPressing)` + respaldo `appletRequestExitToSelf()` (para modo Applet/Album) + `envSetNextLoad("", "")` + cierre normal de framebuffer y `return 0;`.
  - **Icono personalizado para `hbmenu`:** `src_xci_loader/app/icon.jpg` (`256×256` RGB JPEG baseline JFIF, `19,157 B`) incrustado en el bloque `ASET` vía `elf2nro --icon=...`.

---

## 4. Compilación, Empaquetado de `package3` y Despliegue en microSD

### 4.1. Entorno de compilación en Windows (PowerShell + devkitPro)

```powershell
$env:DEVKITPRO = "C:/devkitPro"
$env:PATH = "C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Program Files\Git\usr\bin;" + $env:PATH
```

1. **Compilar los 4 KIPs modificados en Atmosphère** (desde `...\atmosfork\atmosphere\stratosphere`):
   ```powershell
   make -C sm -j8
   make -C ncm -j8
   make -C loader -j8
   make -C ams_mitm -j8
   ```
   *(El `make` de cada KIP compila automáticamente `libstratosphere.a` cuando detecta cambios en la librería.)*

2. **Empaquetar `package3` limpio (`tools/repack_package3_vgc.py`):**
   - Parte siempre del **`package3` oficial de Atmosphère `1.12.3-master-48d32d177`** (`8,388,608 B`, bloque KIP en `0x100000..0x400000`, guardado en `tools/official_base/atmosphere-1.12.3-master-48d32d177/package3`).
   - Reemplaza únicamente `Loader`, `NCM`, `sm` y `ams_mitm`, conservando intactos `emummc`, `ProcessManager`, `boot` y `spl`.
   - Recalcula los 8 headers `FSS0` (`0x40 + (7 + i) * 0x20`) y las 8 entradas `kip_meta` (`0x400 + i * 0x30`: Program ID, offset relativo, tamaño y SHA-256) y valida los 8 hashes SHA-256 incrustados.
   - **Paso crítico de limpieza:** elimina cualquier archivo `.kip` suelto en `atmosphere/kips/{ams_mitm,ncm,sm,loader}.kip`, ya que `fusee.bin` prioriza los KIPs sueltos de `atmosphere/kips/` por encima de `package3`.
   ```powershell
   & "C:\Users\exbinario\AppData\Local\Programs\Python\Python314\python.exe" tools\repack_package3_vgc.py
   ```

3. **Compilar el sysmódulo (`exefs.nsp`) y la aplicación (`xci_loader.nro`):**
   - Compilar `vgc_core.c`, `vgc_debug.c`, `sysmodule/main.c` y `app/main.c` con `aarch64-none-elf-gcc` (`-march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE -O2 -D__SWITCH__`).
   - Sysmódulo: `elf2nso` → `npdmtool sysmodule/vgc.json main.npdm` → `build_pfs0 build/exefs exefs.nsp`.
   - App: `nacptool --create "StratosNX XCI Loader" "StratosNX CFW" "3.1.0" xci_loader.nacp` → `elf2nro xci_loader.elf xci_loader.nro --icon=app/icon.jpg --nacp=xci_loader.nacp`.

### 4.2. Mapa de archivos finales en la microSD

```text
sdmc:/
├── bootloader/payloads/fusee.bin                         # fusee.bin oficial Atmosphère 1.12.3 (112,288 B)
├── atmosphere/
│   ├── package3                                          # package3 con sm, ncm, loader y ams_mitm VGC+USB
│   ├── kips/                                             # VACÍO de KIPs antiguos (¡no dejar overrides!)
│   ├── config/
│   │   └── system_settings.ini                           # [atmosphere] unificado + [lm] al final + usb30_force_enabled=u8!0x1
│   ├── contents/
│   │   ├── 4200000000000562/
│   │   │   ├── exefs.nsp                                 # Sysmódulo XCI Loader (heap 896 KB)
│   │   │   └── flags/boot2.flag                          # Arranque automático con Atmosphère
│   │   └── 420000000000000B/                             # sys-patch (parches fs/ldr/es/ns para FW 23.0.1)
│   └── logs/
│       └── vgc_debug.log                                 # Log unificado único (rotación 2 MB)
├── switch/
│   └── xci_loader/
│       └── xci_loader.nro                                # App Homebrew v3.1 (sin copias duplicadas en /switch/)
└── games/ (o /xci/ o raíz)
    └── *.xci                                             # Juegos XCI en microSD (y en USB NTFS/exFAT)
```

> **Regla clave de `system_settings.ini`:** mantener todas las claves de `[atmosphere]` juntas (`enable_am_debug_mode = u8!0x0`, `enable_log_manager = u8!0x0`), activar `usb30_force_enabled = u8!0x1` bajo `[usb]` para máximo rendimiento USB 3.0 y colocar `[lm]` al final (`enable_sd_card_logging = u8!0x0`) sin partir secciones.

---

## 5. Trampas Críticas y Errores Reales Resueltos (Lecciones Clave)

Si vas a replicar o mantener este desarrollo en firmwares futuros de Horizon OS, estos son los fallos reales más importantes que se diagnosticaron y resolvieron en hardware:

| Síntoma observado | Causa raíz real | Solución definitiva |
| :--- | :--- | :--- |
| **Pantalla negra permanente al arrancar** sin crash report (`PID=72057594037932032`) | El sysmódulo sobreescribía `__appInit()` sin llamar a `hosversionSet()`. Con `hosversionGet() == 0`, `libnx` enviaba `cmd 3` (`HookToCreateProcess`) en vez de `cmd 2` (`GetProcessId`), suspendiendo `qlaunch` al nacer. | Llamar siempre a `setsysInitialize()` → `setsysGetFirmwareVersion()` → `hosversionSet(...)` → `setsysExit()` en `__appInit()`. |
| **Crash fatal `2011-0301` en `am`** antes de pantalla de bloqueo | Sección `[lm]` insertada en medio de `[atmosphere]` en `system_settings.ini` + mezcla de `package3`/temas/sysmodules heredados en FW `23.0.1`. | Partir siempre del `package3` y `fusee.bin` oficiales de la versión exacta de Atmosphère y mantener secciones INI íntegras. |
| **Los cambios en `ams_mitm` nunca parecían ejecutarse** | Existía un `atmosphere/kips/ams_mitm.kip` antiguo en la microSD; `fusee.bin` lo cargaba por encima del `package3` recién compilado. | Eliminar automáticamente cualquier KIP suelto en `atmosphere/kips/` al reempaquetar `package3`. |
| **Aviso *"No es posible ejecutar juegos de Nintendo Switch 2 en esta consola"*** | `IDeviceOperator 222 GetGameCardCardHeader` (`0x600 B`) leía desde el offset `0x100` del `.xci` en vez de `0x000`, copiando padding `0xFF` sobre `out[0x11D]` (`Flags2` = bit Switch 2 activo). | Leer `0x200 B` desde el **offset `0x0`** del `.xci` (`Signature` + `CardHeader`) y dejar `0x200..0x5FF` en `0x00`. |
| **Error `2002-5320` al leer `.cnmt.nca` o Control NCA** | El `fs` real de Horizon OS prohíbe abrir desde `@Sdcard:` cualquier NCA con `DistributionType == GameCard (0x01)`. | Implementar descifrado NCA nativo en `ams_mitm` (`GetVgcStorageOnNcaCreator()`) leyendo directo desde `VirtualGameCardStorage`. |
| **XCI trimeados rechazados con `VGC_ERR_OUT_OF_BOUNDS`** | Herramientas como `nxdumptool` recortan `0x200 B` de relleno final de la partición `secure`. | Aceptar recorte de cola (`<= 1 MB`) en `vgcOpen()` validando cada NCA real y rellenar con `0x00` más allá del EOF en `VirtualGameCardStorage::Read()`. |
| **Aviso *"Se ha cerrado el programa a causa de un error"*** al volver al Menú Home | `envSetExitFuncPtr(NULL)` causaba salto a `PC=0x0` (`2168-0001`), y `svcExitProcess()` cerraba el applet sin notificar a `am`. | Usar `appletPerformSystemButtonPressingIfInFocus(HomeButtonShortPressing)` + `appletRequestExitToSelf()` + `envSetNextLoad("", "")` + `return 0;`. |
| **Carátulas JPEG oficiales no se decodificaban** | Bug en `nanojpeg.h`: `njDecodeScan()` devolvía `NJ_OK (0)` en lugar de un centinela `NJ_FINISHED`, haciendo que el bucle principal fallara al llegar al marcador `EOI (0xFF 0xD9)`. | Introducir `NJ_FINISHED = 100`, soportar relleno `0xFF` y eliminar desplazamiento indefinido `(-1) << bits` en ARM64 `-O2`. |

---

## 6. Evidencia de Verificación en Hardware Real

Secuencia real verificada en `sdmc:/atmosphere/logs/vgc_debug.log` sobre Nintendo Switch Mariko V2 (`FW 23.0.1`, `Atmosphère 1.12.2`, `0` crash reports y `0` fatal reports) con dos juegos `.xci` distintos (*Harvest Moon: Home Sweet Home Special Edition* `0x01003DD022640000` y *Chicken Run: Eggstraction* `0x01001CD02327C000`):

```text
[BOOT][SYSMODULE] HOS=23.0.1, setsys_rc=0x00000000, pmdmnt_rc=0x00000000 -> Banner OSD OK
[mitm] Sesion fsp-srv aceptada para program_id=0x010000000000001E (AM allow=1)
[mitm] GameCardDetectionEventNotifier: cambio detectado (mounted=1, xci='...') -> senalizando ns/ncm
[mitm] IDeviceOperator 200 -> true | 202 -> 0x56474301 | 203 -> OK | 222 -> flags=0x00 flags2=0x00 | 220 -> 0 | 205 -> 0
[mitm] fsp-srv 31 OpenGameCardFileSystem(part=2 'secure') -> OK
[mitm][NCA] Indice XCI construido: 4 NCAs en 'sdmc:/games/...'
[ldr][VGC] OpenCodeFileSystemViaFreshFsp cmd10('@GcS56474301:/...nca', type=0) -> rc=0x0 (ExeFS OK)
[mitm] fsp-srv 10 OpenFileSystemWithId(cli=0x010000000000001F, type=2) -> rc=0x0 (Logo OK)
[mitm] fsp-srv 200 OpenDataStorageByCurrentProcess(cli=0x01003DD022640000) -> rc=0x0 (RomFS OK)
... (Hot-swap directo sin reiniciar hacia segundo .xci: ExeFS rc=0x0 + RomFS rc=0x0)
```

---

## 7. Referencia de Archivos del Proyecto

- **Fork de Atmosphère (`1.12.3`):**
  - `stratosphere/sm/source/impl/sm_service_manager.cpp`
  - `stratosphere/loader/source/ldr_process_creation.cpp`
  - `libraries/libstratosphere/include/stratosphere/fs/fs_game_card.hpp` y `source/fs/fs_game_card.cpp`
  - `libraries/libstratosphere/source/fs/fs_code.cpp`
  - `libraries/libstratosphere/include/stratosphere/fssystem/fssystem_file_system_proxy_api.hpp` y `source/fssystem/fssystem_file_system_proxy_api.cpp`
  - `libraries/libstratosphere/source/ncm/ncm_content_manager_impl.cpp`, `ncm_content_meta_utils.cpp`, `ncm_read_only_content_storage_impl.cpp`
  - `libraries/libstratosphere/source/sf/cmif/sf_cmif_service_dispatch.cpp`
  - `stratosphere/ams_mitm/source/fs_mitm/fsmitm_module.cpp`, `fs_mitm_service.hpp/.cpp`, `fs_shim.h/.c`, `fsmitm_vgc.hpp/.cpp`, `fsmitm_usb.hpp/.cpp`
- **Código del proyecto StratosNX XCI Loader:**
  - `src_xci_loader/common/`: `vgc_core.h/.c`, `vgc_debug.h/.c`, `vgc_usb_state.h`
  - `src_xci_loader/sysmodule/`: `main.c`, `osd_banner.h`, `net_logger.h`, `vgc.json`
  - `src_xci_loader/app/`: `main.c`, `gui_render.h`, `nanojpeg.h`, `icon.jpg`
  - `tools/repack_package3_vgc.py`
  - `HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md`
