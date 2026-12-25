---
trigger: always_on
description: Regla obligatoria permanente para evitar bloqueos y congelamientos al presionar HOME en HomeNX (daemon/menu/FileLog) y prohibir esperas infinitas de SD/IPC o Join en futuros cambios.
---

# Regla Obligatoria: Protección contra Congelamientos en Transiciones HOME de HomeNX

**OBLIGATORIO:** Al realizar cualquier cambio futuro en **HomeNX** (`repohomenx/projects/common/`, `daemon/`, `menu/` o cualquiera de sus temas como `qlaunchmod`, `xciflow`, `psvita`, `cards`), mantener siempre intactas las siguientes garantías para evitar congelamientos al presionar el botón **HOME** desde cualquier aplicación (especialmente apps Homebrew `05...` con `sdmc:`/USB abierto o microSD en `exFAT`):

## 1. Nunca Bloquear el Hilo Principal del `daemon` en I/O de MicroSD
- **`FileLog::flush()` (`repohomenx/projects/common/include/switchu/file_log.hpp`):** debe usar siempre una espera **acotada con timeout** (`wait_for`) y `std::try_to_lock` sobre `m_fileMutex`. **Prohibido** reintroducir `wait()` infinito o bloqueos esperando al hilo escritor de logs.
- **`FileLog::logCommit()`:** **NUNCA** debe invocar `fsdevCommitDevice("sdmc")` ni bloquear indefinidamente al hilo llamador. Los commits explícitos de SD (`switchu::commitSdCard()`) quedan reservados únicamente para transiciones de energía (`startPowerSequence` / `startSleepSequence`).
- **Rutas de recuperación (`[watchdog]` de arranque, `HOME recovery`, `forceMenuGone`, fallback de `ChangeIntoForeground` en `repohomenx/projects/daemon/src/main.cpp`):** usar siempre `FileLog::log()` asíncrono (no bloqueante) y **nunca** anteponer escritura/commit síncrono en SD antes de terminar o relanzar `PhotoViewer` o reanudar la aplicación.

## 2. Cero Contención SD/IPC Durante el Arranque de `PhotoViewer` (`menu`)
- **`shouldDeferViewPolling()` (`repohomenx/projects/daemon/src/main.cpp`):** debe permanecer en `true` mientras `g_pendingHomeMenuLaunch` esté activo **y** mientras `daemon::menu_la::isActive() && !daemon::menu_la::isReady()`, evitando que `control-cache` o el sondeo `ns` accedan a `sdmc:`/`ns` mientras el menú aún está arrancando.
- **`mainLoopNeedsFastTick()` y `mainLoopTimeoutNs()`:** **no** activar ticks rápidos de `10 ms` (100 Hz) por refrescos retenidos en espera (`g_appCatalogRefreshPending` con `catalogHoldRemainingNs() > 0` o `g_controlCacheRefreshPending` con `controlCacheHoldActive()`); usar plazos `until(...)` para que el `daemon` duerma limpiamente hasta que venza el plazo o el watchdog.

## 3. Ruta Crítica Ligera en `menu::__appInit()` (`repohomenx/projects/menu/src/main.cpp`)
- Mantener `appletInitialize()` antes de `fsInitialize()` para completar el handoff de foreground con `am` sin depender de `fsp-srv`.
- Abrir el log del menú de forma asíncrona y sin escaneo/rotación de directorios en retornos a HOME (`FileLog::open("menu", false, true)`), reservando `FileLog::rotateIfOversized("menu")` exclusivamente para arranque en frío (`StartupBoot`).
- **No** introducir lecturas pesadas, commits ni escaneos síncronos de `sdmc:` en `__appInit()` antes de inicializar la ventana y el tema activo (`QLaunch Mod`, `XCIFlow`, `PS Vita`, `CardsNX` o `HomeNX`).

## 4. Prohibido Llamar a `Join` sin Timeout en el `daemon`
- Toda llamada de cierre/finalización en el hilo principal del `daemon` —incluyendo `ApplicationSession::checkFinished()` (`repohomenx/projects/daemon/src/app_manager.cpp`) y `menu_la::checkFinished()` (`repohomenx/projects/daemon/src/menu_launcher.hpp`)— debe usar siempre una espera con timeout acotado (`joinWithin` / `eventWait`) antes de `appletApplicationJoin()` o `appletHolderJoin()`, garantizando que una app o applet atascado jamás bloquee el botón HOME.

## 5. Cierre Limpio de Forwarders Homebrew (`05...`) Antes de Lanzar `PhotoViewer`
- En `launchPendingHomeMenu()` (`repohomenx/projects/daemon/src/main.cpp`), cuando `mode != MenuStartMode::WakeUp` y la aplicación en ejecución es un forwarder Homebrew instalado (`(titleId >> 56) == 0x05`, por ejemplo `055843494C440000` *XCI Loader NX V2* o `050000BADDAD0000` *Tinfoil/Sphaira/NXXCIConverter*), cerrarlo limpiamente con timeout acotado (`daemon::app::terminateWithin(2.5 s, "home-forwarder")`, salvo opt-out `sdmc:/config/SwitchU/keep_forwarder_on_home`) **antes** de registrar ECS y arrancar `PhotoViewer` (`010000000000100D`).
- Los juegos comerciales (`01...`) nunca se cierran al pulsar HOME y permanecen suspendidos normalmente. Esto evita dejar procesos `05...` con sesiones `sdmc:`/`exFAT`/`@Usb0:/` abiertas suspendidos durante el arranque de `PhotoViewer`, condición demostrada en HOS 23.x + `exFAT` que congela al servicio `fs` real (`0100000000000000`) a nivel de sistema.
