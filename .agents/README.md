# Carpeta `.agents/` — Contexto y Reglas para Agentes de IA

Esta carpeta contiene el contexto persistente y las reglas operativas del proyecto **StarDust CFW Pack — XCI Loader (Virtual GameCard)**.

## Contenido
- [`rules/contexto_proyecto.md`](./rules/contexto_proyecto.md): Regla `always_on` que Antigravity carga automáticamente en cada sesión dentro de este workspace. Define:
  - La plataforma objetivo (`Nintendo Switch Mariko V2`, `HOS 23.0.1`, `Atmosphère 1.12.2`).
  - Las rutas de código fuente, compilación y despliegue (`SD_card_root/` y `F:\`).
  - Las reglas técnicas críticas para no reintroducir errores ya resueltos.
  - La obligación de registrar en [`../HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md`](../HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md) **únicamente** cambios, errores y soluciones de **Atmosphère y todo lo necesario para cargar archivos `.xci` sin instalarlos** (excluyendo herramientas externas de PC o temas no relacionados).

## Documentos Maestros del Proyecto
- Plan técnico unificado: [`../PLAN_IMPLEMENTACION_XCI_LOADER.md`](../PLAN_IMPLEMENTACION_XCI_LOADER.md)
- Historial vivo de cambios, errores y soluciones: [`../HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md`](../HISTORIAL_CAMBIOS_ERRORES_SOLUCIONES.md)
