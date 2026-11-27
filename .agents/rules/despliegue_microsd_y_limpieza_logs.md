---
trigger: always_on
description: Regla obligatoria de despliegue verificado en microSD D: y limpieza segura de logs anteriores antes de cada sesión de pruebas en consola.
---

# Regla Obligatoria: Despliegue en MicroSD `D:` y Limpieza Segura de Logs

Cada vez que se realice cualquier modificación al proyecto (Atmosphère `package3`, sysmódulo `4200000000000562`, apps Homebrew `xci_loader.nro` / `XCI Loader NX.nro`, `CardsNX` / `HomeNX` / `SwitchU` o configuraciones del CFW) y se prepare una nueva versión para probar en consola, el agente **DEBE** ejecutar obligatoriamente este protocolo antes de dar la tarea por terminada:

## 1. Verificación de la MicroSD (`D:\`)
- Comprobar que la unidad **`D:\`** está montada y corresponde a la microSD de la Nintendo Switch (debe existir `D:\atmosphere\package3`).
- Si la microSD no está conectada o se montó en otra letra, informar explícitamente al usuario y detener el despliegue en SD hasta confirmar la unidad correcta.

## 2. Identificación y Limpieza Segura de Logs Anteriores (ANTES de probar)
Antes de iniciar pruebas de la nueva versión, se deben limpiar los registros anteriores de la microSD para garantizar que todos los logs generados pertenezcan exclusivamente a la compilación actual:

1. **Identificar explícitamente los archivos de registro antes de borrarlos:** Listar previamente cada archivo candidato con su ruta completa y tamaño.
2. **Eliminar ÚNICAMENTE archivos de registro/reportes de diagnóstico conocidos:**
   - `D:\atmosphere\logs\vgc_debug.log` y rotaciones `D:\atmosphere\logs\vgc_debug.log.*`
   - `D:\atmosphere\logs\dns_mitm_startup.log` y otros `*.log` / `*.log.*` dentro de `D:\atmosphere\logs\`
   - Reportes previos dentro de `D:\atmosphere\crash_reports\` (`*.log`, `*.jpg` y `dumps\*.bin`), `D:\atmosphere\fatal_reports\` (`*.log` y `dumps\*.bin`) y `D:\atmosphere\erpt_reports\` (archivos de reporte), preservando las carpetas vacías.
   - Logs de sesión de CardsNX / SwitchU: `D:\config\CardsNX\*.log`, `D:\config\SwitchU\*.log`, `D:\config\SwitchU\*.log.old` (preservando intactos `*.json`, `*.txt`, `applist.bin`, `control_cache/` y `cards/`).
3. **Prohibición estricta de seguridad de datos:**
   - **NUNCA** eliminar configuraciones (`*.ini`, `*.json`, `*.cfg`, `*.txt`, `frontend.txt`, `system_settings.ini`, `exosphere.ini`), partidas guardadas, cachés de usuario (`vgc_cache/`, `covers/`, `control_cache/`, `cards/`), `emuMMC/`, `Nintendo/`, `games/`, `nsp/`, `themes/`, `warmboot_mariko/`, payloads, ni ningún archivo del sistema o de usuario fuera de los registros identificados.
   - No usar borrados masivos recursivos por comodín en toda la unidad `D:\`.

## 3. Verificación Obligatoria de Limpieza
- Tras eliminar los logs identificados, volver a listar los directorios objetivo (`D:\atmosphere\logs\`, `D:\atmosphere\crash_reports\`, `D:\atmosphere\fatal_reports\`, `D:\atmosphere\erpt_reports\`, `D:\config\CardsNX\`, `D:\config\SwitchU\`) y **verificar explícitamente que 0 archivos de log anteriores permanecen presentes** y que las configuraciones/carátulas siguen intactas.

## 4. Copia Verificada de Archivos Actualizados a `D:\`
- Copiar desde `SD_card_root\` hacia `D:\` **todos los binarios y archivos modificados** (por ejemplo: `atmosphere\package3`, `atmosphere\contents\4200000000000562\exefs.nsp`, `switch\xci_loader\xci_loader.nro`, `switch\XCI Loader NX\XCI Loader NX.nro`, `switch\SwitchU\bin\menu\main`, `switch\SwitchU\bin\cardsnx.nro`, `switch\CardsNX\CardsNX.nro`, `switch\HomeNX\HomeNX.nro`).
- Verificar que no existan KIPs sueltos obsoletos en `D:\atmosphere\kips\` (`ams_mitm.kip`, `ncm.kip`, `sm.kip`, `loader.kip`) que sobreescriban `package3`.
- **Confirmar integridad mediante hash SHA-256** comparando cada archivo copiado en `D:\` contra su contraparte en `SD_card_root\`, asegurando coincidencia del 100 %.
