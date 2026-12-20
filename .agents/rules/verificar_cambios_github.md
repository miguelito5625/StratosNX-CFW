---
trigger: always_on
description: Regla obligatoria para verificar si existen cambios nuevos en GitHub (origin) antes de realizar cualquier tarea solicitada por el usuario.
---

# Regla Obligatoria: Verificar Cambios Nuevos en GitHub Antes de Cualquier Tarea

**OBLIGATORIO:** Antes de realizar **cualquier cosa** que pida el usuario (modificaciones, compilaciones, despliegues, diagnósticos o consultas sobre el repositorio), el agente **DEBE** comprobar primero si existen cambios nuevos en GitHub (`origin`: `https://github.com/miguelito5625/StratosNX-CFW.git`).

## 1. Comprobación Inicial Obligatoria
1. En Windows/PowerShell, asegurar que `C:\Program Files\Git\bin` esté en `$env:PATH` si `git` no responde directamente.
2. Ejecutar una consulta al remoto de GitHub y comparar la rama local con la remota:
   ```powershell
   git fetch origin
   git status -sb
   git log HEAD..origin/master --oneline
   ```
   *(Usar el nombre de la rama remota actual si fuera distinta de `master`.)*

## 2. Cómo Proceder Según el Resultado
- **Sin cambios nuevos en GitHub (`HEAD` al día con `origin/master`):**
  - Continuar normalmente con la petición del usuario.
- **Hay commits nuevos en GitHub y el árbol local está limpio (sin divergencia):**
  - Sincronizar primero con `git pull --ff-only origin master` (o la rama actual).
  - Informar brevemente al usuario que se integraron cambios nuevos desde GitHub (indicando el resumen/hash) y continuar con su solicitud.
- **Hay commits nuevos en GitHub junto con cambios locales sin confirmar o historial divergente (no aplica `--ff-only`):**
  - **NO** descartar ni sobreescribir trabajo local (`git reset --hard`, `git push --force`, etc.).
  - Detenerse, mostrar al usuario los commits nuevos en GitHub y el estado local, y pedir confirmación sobre cómo integrarlos antes de continuar.
- **Error de red o autenticación al ejecutar `git fetch origin`:**
  - Informar explícitamente al usuario que no se pudo comprobar si hay cambios nuevos en GitHub (mostrando el error) y confirmar si desea continuar trabajando con la copia local.
