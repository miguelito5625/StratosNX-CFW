# Carpeta `.agents/` — Contexto y Reglas para Agentes de IA

Esta carpeta contiene el contexto persistente y las reglas operativas del proyecto **StarDust CFW Pack — XCI Loader (Virtual GameCard)**.

## Contenido
- [`rules/contexto_proyecto.md`](./rules/contexto_proyecto.md): Regla `always_on` que Antigravity carga automáticamente en cada sesión dentro de este workspace. Define:
  - La plataforma objetivo (`Nintendo Switch Mariko V2`, `HOS 23.0.1`, `Atmosphère 1.12.2`).
  - Las rutas de código fuente, compilación y despliegue (`SD_card_root/` y `D:\`).
  - Las reglas técnicas críticas para no reintroducir errores ya resueltos.
- [`rules/control_versiones_git.md`](./rules/control_versiones_git.md): Regla `always_on` para hacer commit tras cada modificación y ejecutar `push` automático al repositorio `https://github.com/miguelito5625/Stardust-XCI-LOADER` mostrando una barra de progreso en tiempo real mediante [`scripts/git_push_progress.py`](./scripts/git_push_progress.py).
- [`scripts/git_push_progress.py`](./scripts/git_push_progress.py): Script auxiliar que valida el remoto `origin`, muestra el resumen de cambios a subir y ejecuta `git push --progress` renderizando una barra de avance en tiempo real (porcentaje, objetos, MiB transferidos y velocidad).
- [`rules/despliegue_microsd_y_limpieza_logs.md`](./rules/despliegue_microsd_y_limpieza_logs.md): Regla `always_on` obligatoria para preparar cada nueva versión en la microSD `D:\`: identificación exacta y limpieza segura únicamente de logs/reportes previos, verificación de limpieza y sincronización con validación SHA-256.
- [`rules/actualizacion_versions_db_tsv.md`](./rules/actualizacion_versions_db_tsv.md): Regla `always_on` con el procedimiento para actualizar la base local `versions_db.tsv` de **XCI Loader NX** desde PC (`For PC/actualizar_versiones_db.py` y `For PC/versiones_comerciales_manual.tsv`) y sincronizarla con verificación SHA-256 a la microSD si está conectada (ejecutar **solo** cuando el usuario lo pida explícitamente, nunca en cada cambio).

## Documentos Maestros del Proyecto
- Plan técnico unificado: [`../PLAN_IMPLEMENTACION_XCI_LOADER.md`](../PLAN_IMPLEMENTACION_XCI_LOADER.md)
