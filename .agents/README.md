# Carpeta `.agents/` — Contexto y Reglas para Agentes de IA

Esta carpeta contiene el contexto persistente y las reglas operativas del proyecto **StratosNX CFW — XCI Loader (Virtual GameCard)**.

## Contenido
- [`rules/contexto_proyecto.md`](./rules/contexto_proyecto.md): Regla `always_on` que Antigravity carga automáticamente en cada sesión dentro de este workspace. Define:
  - La plataforma objetivo (`Nintendo Switch Mariko V2`, `HOS 23.0.1` / soporte hasta `23.6.0`, `Atmosphère 1.12.3`).
  - Las rutas de código fuente, compilación y despliegue (`SD_card_root/` y `D:\`).
  - Las reglas técnicas críticas para no reintroducir errores ya resueltos.
- [`rules/verificar_cambios_github.md`](./rules/verificar_cambios_github.md): Regla `always_on` obligatoria para verificar en GitHub (`origin`) si existen cambios nuevos y sincronizarlos automáticamente al proyecto local sin preguntarle al usuario (`git pull --ff-only` o `git pull --rebase --autostash` si hay cambios locales) antes de realizar cualquier tarea.
- [`rules/control_versiones_git.md`](./rules/control_versiones_git.md): Regla `always_on` para hacer commit tras cada modificación y ejecutar `git push` normal tanto a GitHub (`origin`: `https://github.com/miguelito5625/StratosNX-CFW.git`) como a GitLab (`gitlab`: `https://gitlab.com/plusware-group/stratosnx-cfw.git`), notificando al finalizar.
- [`rules/despliegue_microsd_y_limpieza_logs.md`](./rules/despliegue_microsd_y_limpieza_logs.md): Regla `always_on` obligatoria para detectar automáticamente la microSD en todos los almacenamientos extraíbles (validando `atmosphere\package3`), usar fallback por FTP (puerto `5000`, validando `\atmosphere\package3`) si no está conectada y el cambio es únicamente de apps `.nro` en `switch/`, exigir microSD física para módulos del sistema, limpiar logs previos y verificar integridad SHA-256.
- [`rules/depuracion_solo_microsd.md`](./rules/depuracion_solo_microsd.md): Regla `always_on` permanente que exige activar cualquier depuración detallada **exclusivamente en la microSD conectada de pruebas**, prohíbe habilitarla o dejarla activa en `SD_card_root/` dentro del proyecto y obliga a verificar que `SD_card_root/` esté libre de configuraciones de depuración antes de cada release en GitHub.
- [`rules/homenx_transicion_home_sin_bloqueos.md`](./rules/homenx_transicion_home_sin_bloqueos.md): Regla `always_on` permanente para preservar la transición HOME libre de bloqueos en HomeNX (`FileLog` siempre acotado y no bloqueante, recuperación/watchdog sin SD síncrono previo, cero contención SD/IPC durante arranque de `menu`, `__appInit()` ligero y `Join` siempre con timeout).
- [`rules/actualizacion_versions_db_tsv.md`](./rules/actualizacion_versions_db_tsv.md): Regla `always_on` con el procedimiento para actualizar la base local `versions_db.tsv` de **XCI Loader NX** desde PC (`For PC/actualizar_versiones_db.py` y `For PC/versiones_comerciales_manual.tsv`) y sincronizarla con verificación SHA-256 a la microSD si está conectada (ejecutar **solo** cuando el usuario lo pida explícitamente, nunca en cada cambio).
- [`rules/ignorar_carpeta_reportes.md`](./rules/ignorar_carpeta_reportes.md): Regla `always_on` obligatoria para ignorar totalmente la carpeta `reportes/` (sin listar, buscar ni leer su contenido) salvo que el usuario pida explícitamente algo específico de ahí, para ahorrar tokens de entrada.
- [`rules/releases_github.md`](./rules/releases_github.md): Regla operativa para el control de versiones y publicación de releases en GitHub (solo a petición explícita del usuario), empaquetando y subiendo en ventana externa visible tanto el paquete completo (`StratosNX-CFW.rar`) como la versión Light de XCI Loader NX (`StratosNX-XCI-Loader-Light.rar`).

## Documentos Maestros del Proyecto
- Plan técnico unificado: [`../PLAN_IMPLEMENTACION_XCI_LOADER.md`](../PLAN_IMPLEMENTACION_XCI_LOADER.md)
