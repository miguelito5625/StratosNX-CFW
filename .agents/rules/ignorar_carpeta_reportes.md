---
trigger: always_on
description: Regla obligatoria para ignorar completamente la carpeta reportes/ en cualquier tarea del proyecto salvo solicitud explicita del usuario, para ahorrar tokens de entrada.
---

# Regla Obligatoria: Ignorar la Carpeta `reportes/`

**OBLIGATORIO:** Cada vez que el usuario pida cualquier tarea relacionada con el proyecto, **ignorar totalmente la carpeta `reportes/`** (y todo su contenido y subdirectorios) para ahorrar tokens de entrada.

## 1. Prohibiciones por Defecto
A menos que el usuario lo solicite explícitamente:
- **NO** listar el contenido de `reportes/` ni incluirla en exploraciones generales del repositorio.
- **NO** leer archivos dentro de `reportes/`.
- **NO** ejecutar búsquedas (`grep`, `find`, `Get-ChildItem -Recurse`, etc.) que incluyan `reportes/`; excluirla explícitamente al buscar en la raíz del proyecto.
- **NO** analizar, resumir ni referenciar reportes históricos almacenados en `reportes/` como contexto automático.

## 2. Única Excepción
- Acceder a `reportes/` **únicamente** cuando el usuario pida de forma explícita revisar, buscar, leer, crear o modificar algo específico dentro de `reportes/`.
- Incluso en ese caso, limitar la lectura exclusivamente a los archivos concretos que correspondan a la petición del usuario.
