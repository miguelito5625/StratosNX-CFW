---
trigger: always_on
description: Regla obligatoria de control de versiones local con Git tras cada modificacion en el proyecto.
---

# Regla Obligatoria: Control de Versiones Local con Git

Cada vez que el usuario solicite realizar modificaciones en el proyecto (código fuente, scripts, configuraciones, UI o binarios desplegados):

1. **Guardar cada cambio como un commit local al finalizar las modificaciones:**
   - Ejecutar `git add .` y `git commit -am "<resumen claro y conciso de los cambios>"` en la raíz del repositorio (`StarDustCFWPack-master`).
   - En Windows/PowerShell, asegurar que `C:\Program Files\Git\bin` esté en `$env:PATH` si `git` no responde directamente.
   - Si el usuario pide explícitamente diagnosticar *"sin modificar nada"*, no crear commits vacíos ni modificar archivos.

2. **Reversión segura a versiones anteriores:**
   - Cuando el usuario pida revertir un cambio que no funcionó o no le gustó, usar `git log --oneline -n 15` para identificar el commit objetivo y volver limpiamente a la versión anterior (`git revert` o `git checkout` / `git reset` según corresponda al alcance solicitado), recompilando si aplica.

3. **Alcance estrictamente local:**
   - Nunca hacer `git push` a ningún remoto a menos que el usuario lo solicite explícitamente.
