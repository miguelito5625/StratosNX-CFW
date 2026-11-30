---
trigger: always_on
description: Regla obligatoria de control de versiones con Git (commit local y push automatico normal a GitHub) tras cada modificacion en el proyecto.
---

# Regla Obligatoria: Control de Versiones con Git y Push Automático a GitHub

Cada vez que el usuario solicite realizar modificaciones en el proyecto (código fuente, scripts, configuraciones, UI o binarios desplegados):

1. **Guardar cada cambio como un commit local al finalizar las modificaciones:**
   - Ejecutar `git add .` y `git commit -am "<resumen claro y conciso de los cambios>"` en la raíz del repositorio (`StarDustCFWPack-master`).
   - En Windows/PowerShell, asegurar que `C:\Program Files\Git\bin` esté en `$env:PATH` si `git` no responde directamente.
   - Si el usuario pide explícitamente diagnosticar *"sin modificar nada"*, no crear commits vacíos, no hacer `push` ni modificar archivos.

2. **Push automático normal al repositorio remoto:**
   - Repositorio remoto destino: **`https://github.com/miguelito5625/Stardust-XCI-LOADER`** (remoto `origin`: `https://github.com/miguelito5625/Stardust-XCI-LOADER.git`).
   - Inmediatamente después de crear el commit, ejecutar un push normal:
     ```powershell
     git push -u origin master
     ```
     (o la rama actual si fuera distinta de `master`).
   - Notificar al usuario una vez que el `push` haya terminado correctamente indicando el hash del commit subido.
   - Si el `push` falla por credenciales/autenticación o por algún archivo que supere el límite de 100 MB de GitHub, informar el error exacto al usuario y detenerse sin forzar `--force` ni reescribir historial sin autorización explícita.

3. **Reversión segura a versiones anteriores:**
   - Cuando el usuario pida revertir un cambio que no funcionó o no le gustó, usar `git log --oneline -n 15` para identificar el commit objetivo y volver limpiamente a la versión anterior (`git revert` o `git checkout` / `git reset` según corresponda al alcance solicitado), recompilando si aplica y sincronizando el commit resultante con `git push`.
