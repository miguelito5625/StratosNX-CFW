# Regla Operativa: Descarga y Conversión de Jingles de Juegos (`jinglesgames/`)

Cuando el usuario solicite buscar, descargar, reemplazar o convertir sonidos cortos (*jingles*) por `TitleID` para los cartuchos de **HomeNX (XCIFlow)**, seguir siempre este procedimiento:

## 1. Archivos Involucrados
- **Carpeta de destino en el repositorio:** `jinglesgames/`
- **Script generador y conversor (Python):** `jinglesgames/descargar_jingle.py`
  - Requiere `ffmpeg` en `PATH` o el paquete `imageio-ffmpeg` (ya instalado en Python), más `numpy` y `requests`.
- **Catálogos generados automáticamente:**
  - `jinglesgames/catalog.json` (metadatos completos: `title_id`, `game_name`, `file`, `clip_title`, `source_url`, `duration_sec`, `size_bytes`, `sample_rate`, `channels`, `codec`, `sha256`).
  - `jinglesgames/catalog.tsv` (tabla rápida `BaseTitleID|Archivo|DuracionSec|TamanoBytes|Juego|Clip|Fuente`).
- **Archivos de audio resultantes:** `jinglesgames/<BASETITLEID>.ogg` (16 dígitos hexadecimales en **MAYÚSCULAS**, siempre normalizados a `BaseTitleID` terminado en `000`).

## 2. Formato Óptimo Obligatorio para HomeNX (`SDL2_mixer` + `vorbisidec`)
Todo sonido descargado o proporcionado localmente **DEBE** convertirse siempre mediante `jinglesgames/descargar_jingle.py` antes de guardarlo en `jinglesgames/`:
- **Contenedor / Códec:** Ogg Vorbis (`.ogg`, `libvorbis`, `-q:a 4`, ~112–128 kbps VBR, ~18–55 KB por clip).
- **Frecuencia y canales:** `44100 Hz`, **Estéreo (`2` canales)** — coincide 1:1 con `Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 4096)` en `repohomenx/projects/cards/src/Audio.cpp` sin remuestreo en tiempo real.
- **Limpieza y volumen:**
  - Eliminación de offset DC y recorte automático de silencio inicial y final.
  - Duración máxima acotada (por defecto `2.8` s; ajustable con `--max-dur`, idealmente entre `1.0` s y `3.2` s).
  - Normalización equilibrada (`-14 dBFS` RMS activo, pico máximo `-1.5 dBFS`) para sonar parejo junto a `cart_insert` y el resto de SFX sin distorsionar.
  - Fade-in de `5 ms` y fade-out suave al final (sin chasquidos).
  - Sin metadatos ni carátulas incrustadas (`-map_metadata -1 -vn`).

## 3. Procedimiento de Uso del Script
1. **Escanear una carpeta de juegos (opcional, p. ej. `F:\games`):**
   ```powershell
   python jinglesgames/descargar_jingle.py scan "F:\games"
   ```
2. **Buscar un sonido corto limpio y reconocible del juego:**
   ```powershell
   python jinglesgames/descargar_jingle.py search "<nombre del juego>"
   python jinglesgames/descargar_jingle.py search "<nombre del juego>" --source archive
   ```
   - Priorizar efectos/jingles oficiales cortos (fanfarrias de objeto, *room clear*, *final lap*, *special trick*, etc.) desde **Internet Archive** (`archive.org`, OSTs oficiales de Switch) y **MyInstants** (`myinstants.com`), evitando clips meme, gritos o fuentes bloqueadas por CAPTCHA/Cloudflare.
3. **Descargar y convertir al formato óptimo por `TitleID`:**
   ```powershell
   python jinglesgames/descargar_jingle.py download <BASETITLEID> `
     --name "<Nombre del Juego>" `
     --url "<URL_DIRECTA_AUDIO>" `
     --clip "<Descripción breve del sonido>" `
     --max-dur 2.8
   ```
   - También admite `--file "<ruta_local>"` para convertir un audio local (`.mp3`, `.wav`, `.flac`, `.ogg`, `.m4a`, `.opus`) y `--start <seg>` si conviene recortar desde un punto concreto.
4. **Verificar integridad de todos los `.ogg`:**
   ```powershell
   python jinglesgames/descargar_jingle.py verify
   ```
   - Confirmar que todos marquen `[OK]` (duración válida, audio audible sin silencio ni errores de decodificación).
5. **Control de versiones (Git):**
   - Guardar los cambios en un commit local y subirlo a GitHub (`origin`) y GitLab (`gitlab`) siguiendo `control_versiones_git.md`.
