# Historial de Cambios, Errores y Soluciones — Montaje y Ejecución de Archivos XCI

Este archivo documenta cronológicamente los cambios, errores y soluciones aplicados desde la implementación inicial hasta lograr **montar, mostrar en el Menú Home, ejecutar (ExeFS/RomFS) y hacer hot-swap de archivos `.xci` sin instalación** en **StarDust CFW Pack** (**Atmosphère `1.12.2-master-4e3f37038` / Horizon OS `23.0.1`**, consola Mariko V2 `XKW40005748132`).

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
