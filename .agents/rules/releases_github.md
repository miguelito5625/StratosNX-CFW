# Regla Operativa: Publicación de Releases en GitHub (`StratosNX-CFW`) y Control de Versión

**RESTRICCIÓN IMPORTANTE:** Publicar un release en GitHub **ÚNICAMENTE cuando el usuario lo solicite explícitamente**. **NO** crear ni subir releases automáticamente en cada modificación o commit del proyecto.

---

## 1. Estado y Control de Versión / Último Commit de Release

> Mantener esta sección siempre actualizada.

- **Versión actual del proyecto:** `2.11.0`
- **Último release publicado en GitHub:** `v2.10.0` (`2026-12-21`)
- **Último commit incluido en el último release:** `2773a3d282ff1a6833eacf54fede87ed67f1ea5b` (`2773a3d`)
- **Repositorio destino:** `miguelito5625/StratosNX-CFW` (rama `master`)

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

---

## 2. Regla de Incremento de Versión en Cada Cambio del Proyecto
- A partir de `2.0.0`, **cada vez que se realice un cambio en el proyecto** (código, UI, CFW, `SD_card_root`, etc., exceptuando consultas de solo lectura), incrementar el campo **`Versión actual del proyecto`** en esta regla antes del commit:
  - Cambios menores / correcciones / ajustes: incrementar el tercer dígito (`PATCH`, ej. `2.0.0` → `2.0.1`).
  - Nuevas funciones relevantes o mejoras mayores de componentes: incrementar el segundo dígito (`MINOR`, ej. `2.0.x` → `2.1.0`).
  - Cambios mayores de arquitectura o versión solicitada por el usuario: incrementar el primer dígito (`MAJOR`, ej. `3.0.0`).
- **No** subir un release por incrementar la versión; el release solo se publica cuando el usuario lo pida.

---

## 3. Procedimiento al Publicar un Nuevo Release (Solo a Petición del Usuario)

1. **Verificar commits nuevos desde el último release:**
   - Ejecutar `git log <ultimo_commit_release>..HEAD --oneline` usando el hash registrado en la sección 1.
   - Redactar las **notas de versión únicamente con base en esos nuevos commits** (agrupadas por componente: Carga XCI/USB, XCI Loader NX, HomeNX/XCIFlow/PS Vita, Sistema/CFW, etc., omitiendo ruido interno de reglas si no afecta al usuario final).
   - Confirmar que el commit actual (`HEAD`) ya está subido a `origin/master`.

2. **Comprimir `SD_card_root` FUERA del proyecto:**
   - **NUNCA** crear el archivo `.rar` dentro del repositorio `StratosNX-CFW`.
   - Usar una carpeta temporal fuera del proyecto (`$env:TEMP\stratosnx_release_tmp`) y empaquetar el contenido de `SD_card_root` desde dentro de la carpeta para que al extraer quede directamente en la raíz de la microSD:
     ```powershell
     $tempDir = Join-Path $env:TEMP 'stratosnx_release_tmp'
     if (Test-Path $tempDir) { Remove-Item -Recurse -Force $tempDir }
     New-Item -ItemType Directory -Path $tempDir | Out-Null
     $rarPath = Join-Path $tempDir 'StratosNX-CFW.rar'
     Push-Location SD_card_root
     & 'C:\Program Files\WinRAR\Rar.exe' a -r -m5 -idq $rarPath *
     Pop-Location
     ```

3. **Publicar el Release en GitHub con GitHub CLI (`gh`):**
   - Guardar las notas en `$tempDir\release_notes.md` (UTF-8 sin BOM) y publicar usando `C:\Program Files\GitHub CLI\gh.exe`:
     ```powershell
     & 'C:\Program Files\GitHub CLI\gh.exe' release create v<VERSION> $rarPath `
       --repo miguelito5625/StratosNX-CFW `
       --target master `
       --title "StratosNX CFW v<VERSION>" `
       --notes-file "$tempDir\release_notes.md"
     ```
   - Verificar la subida con `gh release view v<VERSION> --repo miguelito5625/StratosNX-CFW --json tagName,name,url,assets` comprobando `state: "uploaded"`.

4. **Limpieza obligatoria del `.rar` temporal:**
   - Al terminar la subida, **eliminar inmediatamente `$env:TEMP\stratosnx_release_tmp`** (incluyendo `StratosNX-CFW.rar`) y verificar `Test-Path $tempDir == False` y `git status --short` limpio, sin eliminar ningún archivo del proyecto.

5. **Actualizar control de release y sincronizar Git:**
   - Actualizar en esta regla:
     - `Último release publicado en GitHub` → `v<VERSION>` y fecha.
     - `Último commit incluido en el último release` → hash completo y corto del commit sobre el que se creó el tag.
     - Añadir la fila correspondiente en la tabla **Historial de Releases**.
   - Guardar el cambio de esta regla con `git commit` y `git push` a `origin` y `gitlab` según `control_versiones_git.md`.
