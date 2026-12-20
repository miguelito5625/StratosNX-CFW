---
trigger: always_on
description: Regla obligatoria para verificar y sincronizar automaticamente cambios nuevos desde GitHub (origin) al proyecto local sin preguntar al usuario antes de realizar cualquier tarea.
---

# Regla Obligatoria: Verificar y Sincronizar Cambios de GitHub Antes de Cualquier Tarea

**OBLIGATORIO:** Antes de realizar **cualquier cosa** que pida el usuario (modificaciones, compilaciones, despliegues, diagnósticos o consultas sobre el repositorio), el agente **DEBE** comprobar si existen cambios nuevos en GitHub (`origin`: `https://github.com/miguelito5625/StratosNX-CFW.git`) y **sincronizarlos automáticamente en el proyecto local sin preguntarle al usuario**.

## 1. Comprobación y Sincronización Inicial Obligatoria
1. En Windows/PowerShell, asegurar que `C:\Program Files\Git\bin` esté en `$env:PATH` si `git` no responde directamente.
2. Consultar el remoto de GitHub y comprobar si hay commits nuevos respecto a la copia local:
   ```powershell
   git fetch origin
   git status -sb
   git log HEAD..origin/master --oneline
   ```
   *(Usar el nombre de la rama remota actual si fuera distinta de `master`.)*

## 2. Sincronización Automática (Sin Preguntar al Usuario)
- **Sin cambios nuevos en GitHub (`HEAD` al día con `origin/master`):**
  - Continuar directamente con la petición del usuario.
- **Hay commits nuevos en GitHub y el árbol local está limpio (sin divergencia):**
  - **Sincronizar de inmediato y sin pedir permiso** ejecutando:
    ```powershell
    git pull --ff-only origin master
    ```
    *(o la rama actual).*
  - Continuar inmediatamente con la solicitud del usuario (mencionando brevemente en la respuesta qué commits se sincronizaron desde GitHub).
- **Hay commits nuevos en GitHub junto con cambios locales sin confirmar o commits locales divergentes:**
  - Intentar sincronizar automáticamente **sin preguntar al usuario** preservando el trabajo local:
    ```powershell
    git pull --rebase --autostash origin master
    ```
  - Si la sincronización finaliza limpia sin conflictos, continuar directamente con la petición del usuario indicando lo sincronizado.
  - **Únicamente** si ocurre un conflicto real de merge/rebase que impida completar la sincronización automáticamente, abortar el rebase (`git rebase --abort`) para no dañar cambios locales, mostrar el conflicto exacto al usuario y pedir indicaciones. **Nunca** descartar trabajo local con `git reset --hard` ni usar `git push --force`.
- **Error de red o autenticación al ejecutar `git fetch origin`:**
  - Informar explícitamente al usuario que no se pudo comprobar ni sincronizar con GitHub (mostrando el error) y confirmar si desea continuar trabajando con la copia local.
