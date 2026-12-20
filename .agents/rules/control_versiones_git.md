---
trigger: always_on
description: Regla obligatoria de control de versiones con Git (commit local y push automatico normal a GitHub y GitLab) tras cada modificacion en el proyecto.
---

# Regla Obligatoria: Control de Versiones con Git y Push Automático a GitHub y GitLab

> **Requisito previo obligatorio:** Antes de iniciar cualquier tarea solicitada por el usuario, comprobar si hay cambios nuevos en GitHub (`origin`) y sincronizarlos automáticamente en local sin preguntar al usuario siguiendo [`verificar_cambios_github.md`](./verificar_cambios_github.md).

Cada vez que el usuario solicite realizar modificaciones en el proyecto (código fuente de `src_xci_loader`, código fuente de Atmosphère en `repoatmosphere/`, scripts, configuraciones, UI o binarios desplegados):

0. **Repositorio único unificado (sin `.git` internos):**
   - Todo el código fuente de Atmosphère vive integrado dentro de **`repoatmosphere/`** en la raíz de `StratosNX-CFW` (sin carpeta `.git` interna, igual que `repohomenx/`).
   - **Nunca** inicializar un repositorio Git separado dentro de `repoatmosphere/` ni hacer commits divididos en copias externas (`atmosfork/`). Todo cambio en Atmosphère, apps, sysmódulo, configuraciones o `SD_card_root/` se versiona en **un solo commit único** en `StratosNX-CFW` y se sube junto a GitHub y GitLab.

1. **Guardar cada cambio como un único commit local al finalizar las modificaciones:**
   - Ejecutar `git add .` y `git commit -am "<resumen claro y conciso de los cambios>"` en la raíz del repositorio (`StratosNX-CFW`).
   - En Windows/PowerShell, asegurar que `C:\Program Files\Git\bin` esté en `$env:PATH` si `git` no responde directamente.
   - Si el usuario pide explícitamente diagnosticar *"sin modificar nada"*, no crear commits vacíos, no hacer `push` ni modificar archivos.

2. **Push automático normal a los repositorios remotos (GitHub y GitLab):**
   - Repositorios remotos destino:
     - **GitHub** (remoto `origin`): **`https://github.com/miguelito5625/StratosNX-CFW.git`**
     - **GitLab** (remoto `gitlab`): **`https://gitlab.com/plusware-group/stratosnx-cfw.git`**
   - Inmediatamente después de crear el commit, ejecutar el push normal a ambos remotos:
     ```powershell
     git push -u origin master
     git push gitlab master
     ```
     (o la rama actual si fuera distinta de `master`).
   - Notificar al usuario una vez que ambos `push` hayan terminado correctamente indicando el hash del commit subido.
   - Si alguno de los `push` falla por credenciales/autenticación o por algún archivo que supere el límite de tamaño del remoto (ej. 100 MB en GitHub), informar el error exacto al usuario indicando qué remoto falló y detenerse sin forzar `--force` ni reescribir historial sin autorización explícita.

3. **Reversión segura a versiones anteriores:**
   - Cuando el usuario pida revertir un cambio que no funcionó o no le gustó, usar `git log --oneline -n 15` para identificar el commit objetivo y volver limpiamente a la versión anterior (`git revert` o `git checkout` / `git reset` según corresponda al alcance solicitado), recompilando si aplica y sincronizando el commit resultante con `git push` a ambos remotos (`origin` y `gitlab`).
