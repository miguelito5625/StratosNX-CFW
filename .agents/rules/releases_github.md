# Regla Operativa: Publicación de Releases en GitHub (`StratosNX-CFW`) y Control de Versión

**RESTRICCIÓN IMPORTANTE:** Publicar un release en GitHub **ÚNICAMENTE cuando el usuario lo solicite explícitamente**. **NO** crear ni subir releases automáticamente en cada modificación o commit del proyecto.

---

## 1. Estado y Control de Versión / Último Commit de Release

> Mantener esta sección siempre actualizada.

- **Versión actual del proyecto:** `2.19.0`
- **Último release publicado en GitHub:** `2.19.0` (2027-01-02)
- **Último commit incluido en el último release:** `fbbab85b82e4bda39116606d712c397a9a9a7895` (`fbbab85`)
- **Repositorio destino:** `miguelito5625/StratosNX-CFW` (rama `master`)
- **Assets por release (a partir de la siguiente publicación):**
  - `StratosNX-CFW.rar` — Paquete completo (`SD_card_root/`).
  - `StratosNX-XCI-Loader-Lite.rar` — Versión Lite de XCI Loader NX para copiar y pegar sobre una instalación existente de Atmosphère.

### Historial de Releases
| Versión | Tag | Fecha | Commit base | Asset |
| :--- | :--- | :--- | :--- | :--- |
| `2.0.0` | `v2.0.0` | `2026-12-07` | `3f34753` | `StratosNX-CFW.rar` |
| `2.1.0` | `v2.1.0` | `2026-12-09` | `6d01cdf` | `StratosNX-CFW.rar` |
| `2.2.0` | `v2.2.0` | `2026-12-10` | `4c651f4` | `StratosNX-CFW.rar` |
| `2.3.0` | `v2.3.0` | `2026-12-11` | `6bacc38` | `StratosNX-CFW.rar` |
| `2.4.0` | `v2.4.0` | `2026-12-13` | `4d6897e` | `StratosNX-CFW.rar` |
| `2.5.0` | `v2.5.0` | `2026-12-13` | `c8e4356` | `StratosNX-CFW.rar` |
| `2.6.0` | `v2.6.0` | `2026-12-16` | `7397b51` | `StratosNX-CFW.rar` |
| `2.7.0` | `v2.7.0` | `2026-12-17` | `33319f7` | `StratosNX-CFW.rar` |
| `2.8.0` | `v2.8.0` | `2026-12-20` | `a210520` | `StratosNX-CFW.rar` |
| `2.9.0` | `v2.9.0` | `2026-12-20` | `029b5de` | `StratosNX-CFW.rar` |
| `2.10.0` | `v2.10.0` | `2026-12-21` | `2773a3d` | `StratosNX-CFW.rar` |
| `2.11.0` | `v2.11.0` | `2026-12-22` | `7f4da79` | `StratosNX-CFW.rar` |
| `2.12.0` | `v2.12.0` | `2026-12-22` | `93aff28` | `StratosNX-CFW.rar` |
| `2.13.0` | `v2.13.0` | `2026-12-24` | `10d3162` | `StratosNX-CFW.rar` |
| `2.14.1` | `v2.14.1` | `2026-12-24` | `d410dd5` | `StratosNX-CFW.rar` |
| `2.15.0` | `v2.15.0` | `2026-12-24` | `28ad1ca` | `StratosNX-CFW.rar` |
| `2.16.0` | `v2.16.0` | `2026-12-25` | `b708003` | `StratosNX-CFW.rar` |
| `2.17.0` | `v2.17.0` | `2026-12-25` | `1ab9221` | `StratosNX-CFW.rar` |
| `2.17.2` | `v2.17.2` | `2026-12-26` | `e09ac2a` | `StratosNX-CFW.rar`, `StratosNX-XCI-Loader-Lite.rar` |
| `2.17.5` | `v2.17.5` | `2026-12-29` | `cbf3629` | `StratosNX-CFW.rar`, `StratosNX-XCI-Loader-Lite.rar` |
| `2.18.0` | `v2.18.0` | `2026-12-30` | `be63ac4` | `StratosNX-CFW.rar`, `StratosNX-XCI-Loader-Lite.rar` |
| `2.19.0` | `v2.19.0` | `2027-01-02` | `fbbab85` | `StratosNX-CFW.rar`, `StratosNX-XCI-Loader-Lite.rar` |

---

## 2. Regla de Incremento de Versión en Cada Cambio del Proyecto
- A partir de `2.0.0`, **cada vez que se realice un cambio en el proyecto** (código, UI, CFW, `SD_card_root`, etc., exceptuando consultas de solo lectura), incrementar el campo **`Versión actual del proyecto`** en esta regla antes del commit:
  - Cambios menores / correcciones / ajustes: incrementar el tercer dígito (`PATCH`, ej. `2.0.0` → `2.0.1`).
  - Nuevas funciones relevantes o mejoras mayores de componentes: incrementar el segundo dígito (`MINOR`, ej. `2.0.x` → `2.1.0`).
  - Cambios mayores de arquitectura o versión solicitada por el usuario: incrementar el primer dígito (`MAJOR`, ej. `3.0.0`).
- **No** subir un release por incrementar la versión; el release solo se publica cuando el usuario lo pida.

---

## 3. Procedimiento al Publicar un Nuevo Release (Solo a Petición del Usuario)

**REGLA DE EJECUCIÓN NO BLOQUEANTE:** Nunca esperar internamente a que termine la subida de los assets (`StratosNX-CFW.rar` y `StratosNX-XCI-Loader-Lite.rar`) en segundo plano. Todo el proceso de publicación y carga hacia GitHub debe abrirse en una **ventana externa visible de PowerShell** donde el usuario vea el progreso en tiempo real, permitiendo que el agente responda de inmediato.

0. **Verificar que la depuración esté desactivada en `SD_card_root/` (OBLIGATORIO antes de empaquetar — véase [`depuracion_solo_microsd.md`](./depuracion_solo_microsd.md)):**
   - Revisar `SD_card_root/stratosnx.ini` y confirmar que `log_level=1` y `[netlog] enabled=0` (nunca `log_level=2` ni telemetría activa en el proyecto).
   - Revisar `SD_card_root/atmosphere/config/system_settings.ini` y confirmar que todas las banderas de depuración estén desactivadas (`enable_am_debug_mode = u8!0x0`, `enable_log_manager = u8!0x0`, `enable_dns_mitm_debug_log = u8!0x0`, `enable_sd_card_logging = u8!0x0`).
   - Confirmar que no existan archivos `.log`, reportes de fallo ni configuraciones/binarios temporales de depuración en `SD_card_root/` (la depuración debe existir únicamente en la microSD física de pruebas).
   - Si cualquiera de estas opciones estaba activa en `SD_card_root/`, desactivarla/limpiarla en `SD_card_root/`, incrementar la versión si aplica, crear el commit y subirlo a GitHub (`origin`) y GitLab (`gitlab`) **antes** de comprimir `StratosNX-CFW.rar` y `StratosNX-XCI-Loader-Lite.rar` y publicar el release.

1. **Verificar commits nuevos y preparar notas:**
   - Ejecutar `git log <ultimo_commit_release>..HEAD --oneline` usando el hash registrado en la sección 1.
   - Confirmar que el commit actual (`HEAD`) ya está subido a `origin/master`.
   - Redactar las **notas de versión únicamente con base en esos nuevos commits** (agrupadas por componente: Carga XCI/USB, XCI Loader NX, HomeNX/qLaunch Mod/XCIFlow/PS Vita, Sistema/CFW, etc., omitiendo ruido interno de reglas si no afecta al usuario final) e incluir una breve sección de **Descargas** diferenciando `StratosNX-CFW.rar` (paquete completo) y `StratosNX-XCI-Loader-Lite.rar` (versión Lite solo XCI Loader NX para quienes ya tienen Atmosphère, recordando contar con `sys-patch`/sigpatches activos, sin KIPs sueltos obsoletos en `atmosphere/kips/` y reiniciar tras copiar). Guardar las notas en `$env:TEMP\stratosnx_release_tmp\release_notes.md` (UTF-8 sin BOM).

2. **Comprimir `StratosNX-CFW.rar` y `StratosNX-XCI-Loader-Lite.rar` FUERA del proyecto:**
   - **NUNCA** crear archivos `.rar`, carpetas de staging ni scripts temporales dentro del repositorio `StratosNX-CFW`.
   - Usar la carpeta temporal `$env:TEMP\stratosnx_release_tmp` para empaquetar **ambos archivos** de forma que al extraer queden directamente en la raíz de la microSD:
     - **`StratosNX-CFW.rar` (paquete completo):** todo el contenido de `SD_card_root/`.
     - **`StratosNX-XCI-Loader-Lite.rar` (versión Lite para usuarios con Atmosphère existente):** incluir **exclusivamente** los siguientes archivos (manteniendo su ruta relativa desde la raíz de `SD_card_root/`):
       - **Núcleo Atmosphère modificado (`1.12.3`) y compatibilidad:**
         - `atmosphere\package3` *(con los 4 KIPs modificados: `ams_mitm`, `sm`, `ncm` y `loader`)*
         - `atmosphere\stratosphere.romfs`
         - `bootloader\payloads\fusee.bin`
       - **Sysmódulo XCI Loader (`4200000000000562`):**
         - `atmosphere\contents\4200000000000562\exefs.nsp`
         - `atmosphere\contents\4200000000000562\flags\boot2.flag`
         - `atmosphere\contents\4200000000000562\toolbox.json`
       - **Aplicación XCI Loader NX y configuración raíz:**
         - `switch\XCI Loader NX\XCI Loader NX.nro`
         - `switch\XCI Loader NX\versions_db.tsv`
         - `stratosnx.ini` *(verificado en modo producción)*
       - **Complementos incluidos en la versión Lite:**
         - `switch\.overlays\XCI-Loader-Overlay.ovl` *(overlay para Ultrahand/Tesla)*
         - `switch\xci_loader\xci_loader.nro` *(interfaz clásica v1)*
       - **Excluidos deliberadamente de la versión Lite** para no sobrescribir el entorno del usuario: `atmosphere\config\system_settings.ini`, `exosphere.ini`, `bootloader\hekate_ipl.ini`, `atmosphere\hosts\`, HomeNX/SwitchU, temas, bootmenu y demás apps Homebrew.
     ```powershell
     $tempDir = Join-Path $env:TEMP 'stratosnx_release_tmp'
     if (Test-Path $tempDir) { Remove-Item -Recurse -Force $tempDir }
     New-Item -ItemType Directory -Path $tempDir | Out-Null

     # 1) Paquete completo: StratosNX-CFW.rar
     $rarPath = Join-Path $tempDir 'StratosNX-CFW.rar'
     Push-Location SD_card_root
     & 'C:\Program Files\WinRAR\Rar.exe' a -r -m5 -idq $rarPath *
     Pop-Location

     # 2) Paquete Lite (solo XCI Loader NX para Atmosphere existente): StratosNX-XCI-Loader-Lite.rar
     $liteStage = Join-Path $tempDir 'lite_stage'
     $liteRarPath = Join-Path $tempDir 'StratosNX-XCI-Loader-Lite.rar'
     $liteFiles = @(
       'atmosphere\package3',
       'atmosphere\stratosphere.romfs',
       'bootloader\payloads\fusee.bin',
       'atmosphere\contents\4200000000000562\exefs.nsp',
       'atmosphere\contents\4200000000000562\flags\boot2.flag',
       'atmosphere\contents\4200000000000562\toolbox.json',
       'switch\XCI Loader NX\XCI Loader NX.nro',
       'switch\XCI Loader NX\versions_db.tsv',
       'stratosnx.ini',
       'switch\.overlays\XCI-Loader-Overlay.ovl',
       'switch\xci_loader\xci_loader.nro'
     )
     foreach ($rel in $liteFiles) {
       $src = Join-Path 'SD_card_root' $rel
       if (-not (Test-Path $src)) { throw "Falta archivo requerido para version Lite: $src" }
       $dst = Join-Path $liteStage $rel
       New-Item -ItemType Directory -Path (Split-Path $dst -Parent) -Force | Out-Null
       Copy-Item -Path $src -Destination $dst -Force
     }
     Push-Location $liteStage
     & 'C:\Program Files\WinRAR\Rar.exe' a -r -m5 -idq $liteRarPath *
     Pop-Location
     ```

3. **Generar script de publicación y abrirlo en una ventana externa visible de PowerShell:**
   - Crear el script `$env:TEMP\stratosnx_release_tmp\publicar_release.ps1` ya prellenado con todos los datos del release (`VERSION`, `TAG`, `COMMIT_FULL`, `COMMIT_SHORT`, `FECHA`, ruta del repositorio, `rarPath`, `liteRarPath`, `notesPath`) que ejecute en orden:
     1. Crear el release en GitHub sin bloquear por los assets:
        ```powershell
        & 'C:\Program Files\GitHub CLI\gh.exe' release create "v$Version" `
          --repo miguelito5625/StratosNX-CFW `
          --target master `
          --title "StratosNX CFW v$Version" `
          --notes-file $NotesPath
        ```
     2. Obtener la `upload_url` del release (`gh api repos/miguelito5625/StratosNX-CFW/releases/tags/v$Version --jq .upload_url`) y el token (`gh auth token`), y subir **ambos archivos** (`StratosNX-CFW.rar` y `StratosNX-XCI-Loader-Lite.rar`) uno tras otro mostrando **barra de progreso en tiempo real** (porcentaje, velocidad y tiempo restante) mediante `curl.exe --fail --progress-bar ... -o "$RespPath"` **sin canalizar a `| Out-Host`** (para que `curl.exe` dibuje la barra TTY en vivo), con `gh release upload` como respaldo.
     3. Verificar que **ambos assets** (`StratosNX-CFW.rar` y `StratosNX-XCI-Loader-Lite.rar`) quedaron en estado `"uploaded"` con `gh release view "v$Version" --repo miguelito5625/StratosNX-CFW --json tagName,name,url,assets`.
     4. Si la verificación de ambos assets fue exitosa:
        - Actualizar automáticamente `.agents/rules/releases_github.md` (`Último release publicado en GitHub`, `Último commit incluido en el último release` y nueva fila en **Historial de Releases** registrando ambos assets: `StratosNX-CFW.rar`, `StratosNX-XCI-Loader-Lite.rar`).
        - Guardar el registro con `git add .agents/rules/releases_github.md`, `git commit -m "docs(.agents): registrar release v$Version (commit base $CommitShort)"` y subirlo con `git push -u origin master` y `git push gitlab master`.
        - Eliminar ambos archivos `.rar`, `lite_stage` y todos los archivos temporales de `$env:TEMP\stratosnx_release_tmp` (dejando el árbol de Git limpio).
     5. Mostrar un resumen claro en pantalla con la URL final del release y ambos assets verificados (o el error exacto si algo falló) y mantener la ventana abierta para que el usuario pueda revisarlo.
   - **IMPORTANTE — Cómo lanzar la ventana externa visible sin que sea cerrada al terminar el comando del agente:**
     - **NO** usar `Start-Process powershell.exe` ni `Start-Process explorer.exe` directamente desde el shell del agente, porque el `Job Object` de Windows del comando (`JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`) cierra/mata los procesos hijos al finalizar la llamada de herramienta y la ventana nunca llega a verse.
     - Crear un lanzador `$env:TEMP\stratosnx_release_tmp\lanzar_release.cmd` con:
       ```bat
       @echo off
       title StratosNX CFW Release v<VERSION>
       powershell.exe -NoExit -ExecutionPolicy Bypass -File "%TEMP%\stratosnx_release_tmp\publicar_release.ps1"
       ```
       (guardar `publicar_release.ps1` en UTF-8 con BOM para PowerShell 5.1 y usar `$ErrorActionPreference = 'Continue'` verificando `$LASTEXITCODE -ne 0` explícitamente en cada comando nativo `gh`/`curl`/`git`, ya que con `'Stop'` PowerShell 5.1 convierte cualquier salida a `stderr` —como `release not found`, la barra de `curl.exe` o `git push`— en un error terminante `NativeCommandError`).
     - Ejecutarlo desacoplado en la sesión interactiva del usuario (**Sesión 1**) mediante el Programador de Tareas de Windows (`schtasks`) y eliminar inmediatamente la tarea temporal:
       ```powershell
       $cmdPath  = Join-Path $env:TEMP 'stratosnx_release_tmp\lanzar_release.cmd'
       $taskName = 'StratosNX_GitHub_Release_Window'
       schtasks /create /tn $taskName /tr "`"$cmdPath`"" /sc ONCE /st 00:00 /f | Out-Host
       schtasks /run /tn $taskName | Out-Host
       Start-Sleep -Milliseconds 1500
       schtasks /delete /tn $taskName /f | Out-Null
       ```
     - **Verificación obligatoria en un segundo comando independiente:** Confirmar que el proceso `powershell.exe` de `publicar_release.ps1` sigue vivo en `SessionId = 1` tras cerrar el primer comando y que existe una ventana visible (`MainWindowHandle -ne 0`, p. ej. `WindowsTerminal` o `powershell` con título `StratosNX CFW Release v<VERSION>`).

4. **Responder inmediatamente al usuario:**
   - Una vez confirmada la creación de ambos `.rar` y el lanzamiento de la ventana externa de PowerShell, **terminar el turno de inmediato** (sin esperar la subida ni consultar su estado), indicando al usuario:
     - Que se abrió la ventana de PowerShell con el progreso en vivo de la subida.
     - La versión (`v<VERSION>`), commit base, tamaño de `StratosNX-CFW.rar` y de `StratosNX-XCI-Loader-Lite.rar`, y el resumen de notas incluidas.
     - Que la propia ventana limpiará los archivos temporales y actualizará/subirá `releases_github.md` al completar la carga.
