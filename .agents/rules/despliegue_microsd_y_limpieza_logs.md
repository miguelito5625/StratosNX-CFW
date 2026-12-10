---
trigger: always_on
description: Regla obligatoria de despliegue verificado en microSD (detección automática en todos los almacenamientos extraíbles), fallback por FTP (puerto 5000) solo para apps homebrew .nro en switch/ y limpieza segura de logs anteriores.
---

# Regla Obligatoria: Despliegue en MicroSD (o FTP para `.nro`) y Limpieza Segura de Logs

Cada vez que se realice cualquier modificación al proyecto (Atmosphère `package3`, sysmódulo `4200000000000562`, apps Homebrew `xci_loader.nro` / `XCI Loader NX.nro`, `CardsNX` / `HomeNX` / `SwitchU` o configuraciones del CFW) y se prepare una nueva versión para probar en consola, el agente **DEBE** ejecutar obligatoriamente este protocolo antes de dar la tarea por terminada:

## 1. Detección Automática de la MicroSD en Todos los Almacenamientos Extraíbles
- **No limitarse únicamente a la unidad `D:\`.** Escanear **todos los almacenamientos extraíbles montados en el sistema** (por ejemplo, listando unidades con `DriveType = 2` mediante `Get-CimInstance Win32_LogicalDisk -Filter "DriveType=2"` o recorriendo todas las unidades extraíbles disponibles) hasta encontrar la microSD de la Nintendo Switch.
- La microSD correcta se identifica verificando que exista **`<SD>:\atmosphere\package3`** en su raíz (donde `<SD>:` es la letra detectada).
- Si se detecta más de una unidad extraíble con `atmosphere\package3`, detenerse y pedir confirmación al usuario antes de escribir.
- Si **no se encuentra la microSD** en ningún almacenamiento extraíble, aplicar la regla de la **Sección 1.1** según el tipo de cambio realizado.

### 1.1. Comportamiento cuando la MicroSD NO está conectada físicamente
1. **Cambios exclusivos de apps Homebrew (`.nro`) en `switch/`:**
   - Si el **único cambio** corresponde a la creación o modificación de archivos `.nro` (aplicaciones Homebrew ubicadas dentro de `switch/` en la microSD), intentar el despliegue por **FTP**:
     1. **Recordar e intentar primero con la última IP conocida:** Comprobar si existe una última IP guardada en `.agents/last_ftp_ip.txt` (o la última IP/puerto informada por el usuario) e intentar conectar primero directamente a esa dirección en el puerto `5000` (o el puerto guardado), verificando que exista `/atmosphere/package3`.
     2. **Escaneo de red local (si falla la última IP o no existe):** Si la conexión a la última IP falla o no hay IP registrada, detectar la subred LAN activa del equipo y escanear las IPs buscando hosts con el **puerto TCP `5000` abierto**.
     3. **Verificación del servidor FTP correcto y guardado de IP:** Conectarse al servidor FTP encontrado en el puerto `5000` y **confirmar obligatoriamente que exista `/atmosphere/package3`** (`\atmosphere\package3`) antes de realizar cualquier escritura o borrado. Al confirmarlo, guardar/actualizar esa IP en `.agents/last_ftp_ip.txt` para recordarla en futuros despliegues.
     4. **Subida verificada:** Subir los archivos `.nro` actualizados a su ruta correspondiente dentro de `/switch/...` en binario (`TYPE I`) y verificar que el tamaño en el servidor FTP coincida exactamente con el archivo local en `SD_card_root\`.
     5. **Fallo tras re-escaneo:** Si vuelve a fallar y no se encuentra ningún servidor FTP válido, indicar al usuario que active el servidor FTP en la consola **brindando la IP y el puerto**, o bien que conecte la microSD físicamente en el PC.
2. **Cambios en módulos del sistema o componentes del CFW:**
   - Si la modificación incluye **módulos del sistema** o componentes que requieren la microSD insertada físicamente (por ejemplo: `atmosphere\package3`, sysmódulo `atmosphere\contents\4200000000000562\exefs.nsp`, KIPs, binarios de sistema/qlaunch o configuraciones críticas del CFW), **NO** desplegar por FTP.
   - **Indicar explícitamente al usuario** que los cambios realizados involucran módulos del sistema que requieren la microSD insertada físicamente en el PC y detener el despliegue hasta que la conecte.

## 2. Identificación y Limpieza Segura de Logs Anteriores (ANTES de probar)
Antes de iniciar pruebas de la nueva versión (usando la letra `<SD>:` detectada en el paso 1, o las rutas equivalentes por FTP cuando aplique el despliegue de `.nro`), se deben limpiar los registros anteriores para garantizar que todos los logs generados pertenezcan exclusivamente a la compilación actual:

1. **Identificar explícitamente los archivos de registro antes de borrarlos:** Listar previamente cada archivo candidato con su ruta completa y tamaño.
2. **Eliminar ÚNICAMENTE archivos de registro/reportes de diagnóstico conocidos:**
   - `<SD>:\atmosphere\logs\vgc_debug.log` y rotaciones `<SD>:\atmosphere\logs\vgc_debug.log.*`
   - `<SD>:\atmosphere\logs\dns_mitm_startup.log` y otros `*.log` / `*.log.*` dentro de `<SD>:\atmosphere\logs\`
   - Reportes previos dentro de `<SD>:\atmosphere\crash_reports\` (`*.log`, `*.jpg` y `dumps\*.bin`), `<SD>:\atmosphere\fatal_reports\` (`*.log` y `dumps\*.bin`) y `<SD>:\atmosphere\erpt_reports\` (archivos de reporte), preservando las carpetas vacías.
   - Logs de sesión de CardsNX / SwitchU: `<SD>:\config\CardsNX\*.log`, `<SD>:\config\SwitchU\*.log`, `<SD>:\config\SwitchU\*.log.old` (preservando intactos `*.json`, `*.txt`, `applist.bin`, `control_cache/` y `cards/`).
3. **Prohibición estricta de seguridad de datos:**
   - **NUNCA** eliminar configuraciones (`*.ini`, `*.json`, `*.cfg`, `*.txt`, `frontend.txt`, `system_settings.ini`, `exosphere.ini`), partidas guardadas, cachés de usuario (`vgc_cache/`, `covers/`, `control_cache/`, `cards/`), `emuMMC/`, `Nintendo/`, `games/`, `nsp/`, `themes/`, `warmboot_mariko/`, payloads, ni ningún archivo del sistema o de usuario fuera de los registros identificados.
   - No usar borrados masivos recursivos por comodín en toda la unidad `<SD>:\`.

## 3. Verificación Obligatoria de Limpieza
- Tras eliminar los logs identificados, volver a listar los directorios objetivo (`<SD>:\atmosphere\logs\`, `<SD>:\atmosphere\crash_reports\`, `<SD>:\atmosphere\fatal_reports\`, `<SD>:\atmosphere\erpt_reports\`, `<SD>:\config\CardsNX\`, `<SD>:\config\SwitchU\`) y **verificar explícitamente que 0 archivos de log anteriores permanecen presentes** y que las configuraciones/carátulas siguen intactas.

## 4. Copia Verificada de Archivos Actualizados a `<SD>:\`
- Copiar desde `SD_card_root\` hacia `<SD>:\` **todos los binarios y archivos modificados** (por ejemplo: `atmosphere\package3`, `atmosphere\contents\4200000000000562\exefs.nsp`, `switch\xci_loader\xci_loader.nro`, `switch\XCI Loader NX\XCI Loader NX.nro`, `switch\SwitchU\bin\menu\main`, `switch\SwitchU\bin\cardsnx.nro`, `switch\CardsNX\CardsNX.nro`, `switch\HomeNX\HomeNX.nro`).
- Verificar que no existan KIPs sueltos obsoletos en `<SD>:\atmosphere\kips\` (`ams_mitm.kip`, `ncm.kip`, `sm.kip`, `loader.kip`) que sobreescriban `package3`.
- **Confirmar integridad mediante hash SHA-256** comparando cada archivo copiado en `<SD>:\` contra su contraparte en `SD_card_root\`, asegurando coincidencia del 100 % (en despliegue por FTP de `.nro`, confirmar tamaño exacto y descarga/verificación si es posible, reportando la IP utilizada).
