# Guía rápida: cómo iniciar CardsNX o el Menú HOME original

En este paquete ya viene **CardsNX** preactivado como Menú HOME (con la página **XCI** integrada para montar y lanzar archivos `.xci` sin instalarlos).

---

## 1. Cómo funciona la activación

Atmosphère carga el reemplazo del Menú HOME mediante dos archivos en la microSD:

- `sdmc:/atmosphere/contents/0100000000001000/exefs.nsp` — activa el reemplazo del Menú HOME (`qlaunch`).
- `sdmc:/config/SwitchU/frontend.txt` — define el estilo al arrancar:
  - `cards` → inicia **CardsNX** (recomendado, con la página **XCI**).
  - Si está vacío o no dice `cards` → inicia **HomeNX** (estilo Wii U).

---

## 2. Cambiar entre CardsNX y el Menú HOME original desde la consola (NXToggle)

1. Abre el **Homebrew Menu (`hbmenu`)** (desde la página **Homebrew** de CardsNX o manteniendo **R** al abrir un juego/Álbum).
2. Ejecuta **`NXToggle`** (`sdmc:/switch/NXToggle/NXToggle.nro`).
3. En **NXToggle**:
   - **Activar o desactivar el reemplazo de HOME:** pulsa el botón principal para encender o apagar **CardsNX / HomeNX** como Menú HOME.
   - **Elegir estilo:** selecciona **CardsNX** (o **HomeNX**) si deseas cambiar la interfaz.
   - **Reiniciar:** pulsa **`Restart now`** (Reiniciar ahora) para aplicar el cambio en el siguiente arranque.
4. Si desactivaste el reemplazo, la consola volverá a iniciar el **Menú HOME original de Nintendo**. Para volver a **CardsNX**, abre de nuevo **`NXToggle`**, actívalo y reinicia.

---

## 3. Usar CardsNX sin reemplazar el Menú HOME original

Si prefieres mantener el **Menú HOME original de Nintendo** al encender la consola y abrir CardsNX solo cuando lo necesites:

1. Desactiva el reemplazo en **`NXToggle`** y reinicia la consola (entrarás al HOME original).
2. Cuando quieras usar la interfaz de CardsNX y su página **XCI**, abre **`hbmenu`** y ejecuta **`CardsNX`** (`sdmc:/switch/CardsNX/CardsNX.nro`).

> Nota: También puedes abrir `sdmc:/switch/HomeNX/HomeNX.nro` desde `hbmenu`, que respetará lo configurado en `sdmc:/config/SwitchU/frontend.txt` (`cards` para abrir CardsNX).

---

## 4. Cambiar manualmente desde PC o lector microSD (recuperación rápida)

Si en algún momento necesitas volver al **Menú HOME original** sin entrar a la consola:

- **Volver al Menú HOME original:**
  - Renombra o elimina la carpeta:
    - `atmosphere\contents\0100000000001000` (por ejemplo a `0100000000001000-homenx-off`), o bien renombra `exefs.nsp` a `exefs.nsp.disabled`.
- **Volver a activar CardsNX como Menú HOME:**
  - Restaura `atmosphere\contents\0100000000001000\exefs.nsp`.
  - Verifica que `config\SwitchU\frontend.txt` contenga `cards`.

---

## 5. Logs útiles en caso de revisión

- **CardsNX / SwitchU:** `sdmc:/config/SwitchU/logs/` y `sdmc:/config/CardsNX/`
- **XCI Loader (sysmódulo y montaje VGC):** `sdmc:/atmosphere/logs/vgc_debug.log`
