---
trigger: always_on
description: Procedimiento para actualizar versions_db.tsv de XCI Loader NX y sincronizarlo con la microSD UNICAMENTE cuando el usuario lo solicite explicitamente.
---

# Regla Operativa: Actualización de `versions_db.tsv` (XCI Loader NX)

**RESTRICCIÓN IMPORTANTE:** Ejecutar este procedimiento **ÚNICAMENTE cuando el usuario pida explícitamente** actualizar `versions_db.tsv` (o la base de versiones de XCI Loader NX). **NO** ejecutar `actualizar_versiones_db.py`, no descargar listas de versiones ni regenerar `versions_db.tsv` automáticamente en otros cambios de código, UI o CFW si el usuario no lo ha pedido.

Cuando el usuario solicite actualizar `versions_db.tsv` (la base de versiones comerciales/CNMT que lee **XCI Loader NX** para mostrar avisos `⚠ Update vX.Y.Z ↗ vA.B.C` y el badge `↑ Update`), seguir siempre este procedimiento:

## 1. Archivos Involucrados
- **Script generador (PC):** `For PC/actualizar_versiones_db.py` (lanzador manual: `For PC/Actualizar_Versiones_XCI_Loader.bat`).
- **Overrides manuales (prioridad máxima):** `For PC/versiones_comerciales_manual.tsv`
  - Formato por línea: `BaseTitleID|VersionComercial|Nombre` (ejemplo: `0100152000022000|4.0.1|Mario Kart 8 Deluxe`).
- **Base generada en el repositorio:** `SD_card_root/switch/XCI Loader NX/versions_db.tsv`
  - Formato por línea: `BaseTitleID|UltimaVersionCNMT|VersionComercial|Nombre`.
- **Destino en microSD:** `D:\switch\XCI Loader NX\versions_db.tsv` (o la unidad `D:`..`H:` que contenga `atmosphere\package3`).

## 2. Procedimiento de Actualización
1. **Actualizar versiones comerciales (si aplica):**
   - Si el usuario indica juegos concretos o pide revisar novedades comerciales, comprobar la versión comercial más reciente y verificar el `BaseTitleID` exacto (16 dígitos hexadecimales terminando en `000`; si hay duda, contrastar contra `HamletDuFromage/switch-cheats-db/versions.json` o `blawar/titledb`).
   - Añadir o actualizar las líneas correspondientes en `For PC/versiones_comerciales_manual.tsv` (y en `CURATED_COMMERCIAL_VERSIONS` de `For PC/actualizar_versiones_db.py` si son títulos principales).
2. **Regenerar `versions_db.tsv`:**
   - Ejecutar desde la raíz del repositorio:
     ```powershell
     python "For PC\actualizar_versiones_db.py"
     ```
   - El script descarga la lista global más reciente de `16BitWonder/nx-versions/versions.txt`, la fusiona con el diccionario curado y `versiones_comerciales_manual.tsv`, escribe `SD_card_root\switch\XCI Loader NX\versions_db.tsv` y calcula su SHA-256.
3. **Sincronizar con la microSD (si está conectada):**
   - El propio script detecta automáticamente si existe `<Unidad>:\atmosphere\package3` (en `D:`, `E:`, `F:`, `G:` o `H:`), copia `versions_db.tsv` a `<Unidad>:\switch\XCI Loader NX\versions_db.tsv` y verifica que el hash SHA-256 coincida al 100 %.
   - Confirmar en la respuesta la unidad detectada y el SHA-256 verificado.
   - Si la microSD **no** está conectada, indicarlo explícitamente al usuario y señalar que `SD_card_root\switch\XCI Loader NX\versions_db.tsv` ya quedó actualizado y listo para copiar.
   - **No hace falta recompilar `XCI Loader NX.nro`** cuando solo cambia `versions_db.tsv`, ya que la app lo lee dinámicamente desde la SD al iniciar o al re-escanear con `[X]`.
4. **Control de versiones (Git + Push a GitHub):**
   - Guardar los cambios en un commit local y subirlos con barra de progreso en tiempo real a `https://github.com/miguelito5625/Stardust-XCI-LOADER` siguiendo `control_versiones_git.md`.
