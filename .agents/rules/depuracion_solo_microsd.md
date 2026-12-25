---
trigger: always_on
description: Regla obligatoria permanente para activar y mantener toda configuración o archivo de depuración exclusivamente en la microSD conectada de pruebas, nunca en SD_card_root/, y verificarlo antes de cada release en GitHub.
---

# Regla Obligatoria: Depuración Exclusiva en la MicroSD de Pruebas (Nunca en `SD_card_root/`)

**OBLIGATORIO:** Toda configuración, archivo o compilación de depuración detallada debe permanecer aislada **únicamente en la microSD física de pruebas** y **NUNCA** habilitarse ni conservarse dentro de `SD_card_root/` en el repositorio del proyecto.

## 1. Activación Exclusiva en la MicroSD Conectada
- Cuando el usuario solicite habilitar la depuración detallada (por ejemplo, `log_level=2` o `netlog` en `stratosnx.ini`, banderas de diagnóstico en `atmosphere\config\system_settings.ini`, archivos de trazas/diagnóstico en `config\SwitchU\` o `atmosphere\logs\`, o una compilación temporal de diagnóstico), aplicarla **exclusivamente en la microSD conectada** que utiliza StratosNX.
- Detectar la microSD recorriendo todos los almacenamientos extraíbles (`DriveType = 2`) y confirmando la existencia de `<SD>:\atmosphere\package3` según [`despliegue_microsd_y_limpieza_logs.md`](./despliegue_microsd_y_limpieza_logs.md).
- Si la microSD no está conectada, **NO** modificar `SD_card_root/` como sustituto; avisar al usuario para que conecte la microSD de pruebas.

## 2. Prohibición Estricta en `SD_card_root/`
- **NUNCA** habilitar ni dejar activa la depuración dentro de `SD_card_root/` en el proyecto:
  - `SD_card_root/stratosnx.ini` debe mantenerse siempre en modo producción: `log_level=1` y `[netlog] enabled=0`.
  - `SD_card_root/atmosphere/config/system_settings.ini` debe mantener desactivadas todas las opciones de depuración (`enable_am_debug_mode = u8!0x0`, `enable_log_manager = u8!0x0`, `enable_dns_mitm_debug_log = u8!0x0`, `enable_sd_card_logging = u8!0x0`).
  - No guardar archivos de log (`*.log`, `*.log.*`), crash reports ni binarios compilados con instrumentación temporal de depuración dentro de `SD_card_root/`.
  - No hacer commit ni push de configuraciones de depuración habilitadas en `SD_card_root/`.

## 3. Verificación Obligatoria Antes de Cada Release o Publicación en GitHub
- Antes de comprimir `SD_card_root/` o publicar cualquier release en GitHub (véase [`releases_github.md`](./releases_github.md), sección 3.0), verificar explícitamente que:
  1. `SD_card_root/stratosnx.ini` tenga `log_level=1` y `enabled=0` en `[netlog]`.
  2. `SD_card_root/atmosphere/config/system_settings.ini` tenga todas las claves de depuración y logging desactivadas (`u8!0x0`).
  3. No existan archivos de log, reportes de fallo, flags de depuración ni binarios de diagnóstico dentro de `SD_card_root/`.
- Si se detecta cualquier configuración de depuración habilitada en `SD_card_root/`, desactivarla/limpiarla, registrar el commit y subirlo a GitHub (`origin`) y GitLab (`gitlab`) **antes** de empaquetar y publicar el release.

## 4. Permanencia Única en la MicroSD de Pruebas
- Todos los archivos, configuraciones y registros de depuración deben vivir únicamente en la microSD de pruebas del usuario.
- Al concluir las pruebas y cuando el usuario indique deshabilitar la depuración, restaurar la microSD de pruebas al estado limpio de producción (y limpiar logs previos si aplica).
