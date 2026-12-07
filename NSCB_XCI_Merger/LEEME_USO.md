# NSCB Desktop + nscb_rust — Fusionador de Juegos Switch a Super XCI

Esta carpeta contiene **NSCB Desktop v2.7.3** (interfaz gráfica moderna en Tauri) y su motor nativo en Rust **nscb_rust v0.1.18** (port moderno de `NSC_BUILDER`), ya configurados con tus claves `prod.keys` para **fusionar Juego Base + Actualización + DLCs en un único archivo `.xci` (Super XCI)**.

## Por qué se eligió esta herramienta
- **Activa y moderna (2026):** Reescritura nativa en Rust sin dependencias de Python ni binarios obsoletos de 2020/2021 (`SAK` / `NSC_BUILDER` clásico).
- **Compatible con los juegos más recientes:** Deriva dinámicamente claves hasta **32 revisiones de `master_key` (`master_key_00`..`master_key_1f`)**, cubriendo Horizon OS 1.0 hasta FW 20 / 21 / 22 / 23 y futuros firmwares en cuanto dispongas de sus claves en `prod.keys`.
- **Acepta cualquier formato de entrada:** Puedes mezclar archivos `.nsp`, `.nsz`, `.xci` y `.xcz` directamente (descomprime `.nsz`/`.xcz` automáticamente en `temp\`).
- **Listo para StratosNX XCI Loader y consola real:** Elimina `titlerights` (`RightsId = 0`) re-cifrando la clave en el *Key Area* estándar del NCA y genera cabeceras XCI limpias (`HEAD`, `RomSize` automático, partición `secure` HFS0), evitando problemas de tickets faltantes.

---

## Contenido de la carpeta
- `Abrir_NSCB_Desktop.bat` — Sincroniza claves/motor y abre la interfaz gráfica (**recomendado**).
- `Fusionar_a_XCI.bat` — Fusión directa a `.xci` arrastrando archivos encima o con doble clic.
- `Verificar_XCI.bat` — Muestra qué Base/Update/DLC contiene un `.xci` y comprueba su integridad.
- `nscb-desktop.exe` — Aplicación gráfica (`v2.7.3`).
- `nscb_rust.exe` — Motor CLI nativo (`v0.1.18`).
- `keys\prod.keys` — Tus claves actualizadas (FW `23.0.0+`, `master_key_00`..`master_key_16`, 255 entradas) copiadas desde `C:\Users\exbinario\Downloads\prodkeys\Switch Keys 23.0.0`.
- `salida_xci\` — Carpeta de salida por defecto para los `.xci` fusionados.
- `temp\` — Carpeta temporal dedicada para descomprimir `.nsz`/`.xcz` grandes sin saturar el disco del sistema.

---

## Cómo utilizarlo

### Opción 1: Fusión automática para 1 o VARIOS juegos mezclados (`Fusionar_a_XCI.bat`) — Más fácil
> **Importante:** Un archivo `.xci` solo debe contener **1 juego** (su Base + su Actualización + sus DLCs). Si mezclas 2 juegos distintos en `Merge`, se crea un solo `.xci` multi-juego que la consola no puede ejecutar.

`Fusionar_a_XCI.bat` ahora **detecta automáticamente el Title ID interno de cada archivo** y genera **un `.xci` separado por cada juego**:
- **Arrastrar y soltar (archivos o carpeta entera):** Selecciona todos tus archivos (por ejemplo, Juego A + Update A + Juego B + Update B + DLCs) o arrastra directamente una **carpeta completa** encima de **`Fusionar_a_XCI.bat`**.
- **O doble clic:** Se abrirá un selector de archivos (`Ctrl + Clic` para marcar los archivos de uno o varios juegos).
- El script agrupa cada **Base + Update + DLC** según su `Base Title ID` real y guarda **un `.xci` independiente por juego** dentro de **`salida_xci\`**.

### Opción 2: Interfaz Gráfica (`Abrir_NSCB_Desktop.bat`)
1. Haz doble clic en **`Abrir_NSCB_Desktop.bat`**.
2. Según cuántos juegos quieras fusionar:
   - **Para 1 solo juego:** usa la pestaña **`Merge`** y añade únicamente el Base + Update + DLCs **de ese mismo juego**.
   - **Para varios juegos (generando 1 `.xci` por juego):**
     1. Organiza primero los archivos en **una subcarpeta por juego**, por ejemplo:
        ```text
        Mis_Juegos\
          ├── Juego_1\ (Base1.nsp + Update1.nsp + DLC1.nsp)
          └── Juego_2\ (Base2.nsp + Update2.nsp)
        ```
     2. Abre la pestaña **`Batch Merge`** (NO `Merge`).
     3. En **Source / Base Folder** elige la carpeta padre (`Mis_Juegos`), en **Output Folder** elige `NSCB_XCI_Merger\salida_xci`, en formato elige **`XCI`** y marca **`Exclude delta fragments` (`-n`)**.
     4. Pulsa **`Scan`** (verás listados `Juego_1`, `Juego_2`, etc.) y luego **`Merge`** → creará un `.xci` separado por cada subcarpeta.
3. *(Opcional)* Verifica los `.xci` resultantes en la pestaña **`Verify`** o arrastrándolos a `Verificar_XCI.bat`.

### Opción 3: Línea de comandos (PowerShell / CMD)
```powershell
.\nscb_rust.exe -d "C:\ruta\Base.nsp" "C:\ruta\Update.nsz" "C:\ruta\DLC1.nsp" -t xci -n --pv --keys .\keys\prod.keys -o .\salida_xci --temp-dir .\temp
```

---

## Estado de tus `prod.keys` (FW `23.0.0+`)
El archivo `keys\prod.keys` está actualizado con tu volcado de **Switch Keys 23.0.0** (`15,834 B`, **255 entradas**):
- Contiene las **23 claves maestras completas (`master_key_00` hasta `master_key_16`)** y todas las fuentes de derivación (`header_key`, `aes_kek_generation_source`, `aes_key_generation_source`, `titlekek_source`, `key_area_key_*_source`).
- **Compatible de inmediato con todos los juegos, actualizaciones y DLCs hasta Horizon OS `23.0.x`.**
- Si en el futuro actualizas a un firmware posterior (FW 24+), basta reemplazar **`NSCB_XCI_Merger\keys\prod.keys`** y los lanzadores sincronizarán las claves automáticamente.

## Uso del `.xci` final en tu Nintendo Switch (StratosNX XCI Loader)
- Copia el archivo `.xci` generado desde `salida_xci\` a `/games/` o `/xci/` en tu microSD (o memoria USB exFAT/NTFS).
- Si usas microSD en **FAT32** y el `.xci` supera los **4 GB**, recuerda dividirlo en partes `.xc0`, `.xc1`, etc. (o cargarlo desde USB en exFAT/NTFS sin dividir).
