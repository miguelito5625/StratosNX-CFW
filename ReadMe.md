# StratosNX CFW (XCI Loader + HomeNX)

> **[Read in English](ReadMeEN.md)**

**StratosNX CFW** es un paquete CFW personalizado para Nintendo Switch basado en **Atmosphère** y combinado con **HomeNX** (reemplazo del menú HOME) para cargar juegos en formato `.xci` como cartuchos virtuales sin instalarlos, tanto desde microSD como desde unidades USB.

![XCIFlow - Cartuchos virtuales](screenshots/image%20(1).jpg)

---

## Funciones principales

- **XCI Loader NX (Cartucho Virtual):** Montaje directo de archivos `.xci` (incluyendo splits `.xc0`/`.xc1` en FAT32) mediante sysmódulo dedicado y parche `fs.mitm` integrado en Atmosphère (`package3`), sin ocupar espacio adicional instalando el juego.
- **XCIFlow (HomeNX + XCI Loader):** Interfaz CoverFlow 3D minimalista en reemplazo del menú HOME con tres vistas rápidas (**Cartuchos**, **Apps instaladas** y **Apps NRO**).
- **Ranura virtual animada y Ambient Glow:** Inserción visual del cartucho con iluminación dinámica según la carátula, caché local de portadas (`VGCB`) en microSD y retorno rápido al menú HOME sin bloqueos de E/S USB.
- **Soporte USB directo (XCI y Homebrew/Ports):** Lectura de archivos `.xci` desde la carpeta `games/` y ejecución directa de aplicaciones homebrew/NRO ubicadas en una carpeta `switch/` en la raíz de cualquier almacenamiento USB, ideal para ejecutar ports pesados desde USB sin llenar la microSD.
- **Información en tiempo real:** Barra superior con espacio libre/usado en microSD y USB, estado de red y batería, reloj/fecha, selector de usuario estilo Switch HOME y badges de `Update`, `DLC` y tamaño.
- **Base de versiones y compatibilidad:** Avisos de actualización mediante `versions_db.tsv`, soporte para cabeceras NACP comprimidas (HOS 20+) y compatibilidad probada en **Horizon OS 23.0.1** con **Atmosphère 1.12.3** (soporte base hasta **HOS 23.6.0**).
- **Bootmenu StratosNX mejorado:**
  - **Salida de video por HDMI:** Visualización directa del menú de arranque en pantalla externa/TV al estar en el dock.
  - **Control con botones físicos:** Navegación y selección completas mediante los botones de **Volumen (+/-)** y **Power**.
  - **Control inalámbrico por Bluetooth:** Soporte para moverse por el menú utilizando **Joy-Con** o **Pro Controller** conectados por Bluetooth.
  - **Creación de emuNAND (emuMMC) integrada:** Permite crear la emuMMC directamente desde el bootmenu. *(Requisito: contar con una partición sin asignar de al menos **10 GB** en la microSD).*

---

## Capturas

| Inserción en ranura virtual | Apps instaladas | Apps NRO |
| :---: | :---: | :---: |
| ![Ranura virtual](screenshots/image%20(2).jpg) | ![Apps instaladas](screenshots/image%20(3).jpg) | ![Apps NRO](screenshots/image%20(4).jpg) |

| Bootmenu StratosNX — Creación de emuMMC |
| :---: |
| ![Bootmenu - Creación de emuMMC](screenshots/image%20(5).jpg) |

---

## Instalación rápida

En la sección de **Releases** de GitHub encontrarás dos opciones según tus necesidades:

### Opción 1 — Paquete completo (`StratosNX-CFW.rar`)
Ideal si quieres la experiencia completa de **StratosNX CFW** (Bootmenu StratosNX, Atmosphère modificado, HomeNX/XCIFlow, XCI Loader NX y complementos).

1. Extrae el contenido de `StratosNX-CFW.rar` (o copia `SD_card_root/`) en la raíz de tu microSD.
2. Arranca la consola mediante Hekate / Atmosphère (`package3` incluido).
3. Abre **XCI Loader NX** o utiliza el menú **XCIFlow (HomeNX)** para montar tus `.xci` desde microSD o USB y lanzar tus juegos o homebrew.

### Opción 2 — Versión Light (`StratosNX-XCI-Loader-Light.rar`) para usuarios que ya tienen Atmosphère
Pensada para quienes **ya cuentan con su propia instalación de Atmosphère** y solo desean añadir **XCI Loader NX** sin sobrescribir sus configuraciones (`system_settings.ini`, `exosphere.ini`, `hekate_ipl.ini`, `hosts`), temas, HomeNX ni demás homebrews.

- **¿Qué incluye?**
  - `atmosphere/package3` (con los 4 KIPs modificados: `ams_mitm`, `sm`, `ncm` y `loader`, basado en **Atmosphère 1.12.3**), junto con `atmosphere/stratosphere.romfs` y `bootloader/payloads/fusee.bin` para mantener la compatibilidad de versión.
  - `atmosphere/contents/4200000000000562/` (sysmódulo XCI Loader: `exefs.nsp`, `flags/boot2.flag` y `toolbox.json`).
  - `switch/XCI Loader NX/` (`XCI Loader NX.nro` y `versions_db.tsv`) y `stratosnx.ini` en la raíz.
  - Complementos incluidos: `switch/.overlays/XCI-Loader-Overlay.ovl` (para Ultrahand/Tesla) y `switch/xci_loader/xci_loader.nro` (interfaz clásica).
- **Instalación:**
  1. Copia y pega el contenido de `StratosNX-XCI-Loader-Light.rar` en la raíz de tu microSD aceptando sobrescribir los archivos base de Atmosphère (`package3`, `stratosphere.romfs` y `fusee.bin`).
  2. Asegúrate de tener tus parches de firma / `sys-patch` activos y verifica que **no existan KIPs sueltos obsoletos** (`ams_mitm.kip`, `ncm.kip`, `sm.kip` o `loader.kip`) dentro de `atmosphere/kips/`.
  3. Reinicia la consola y abre **XCI Loader NX** desde el Homebrew Menu (o el overlay si usas Ultrahand/Tesla).

---

## Compatibilidad

> [!NOTE]
> Actualmente, el desarrollo y las pruebas de **StratosNX CFW** se han realizado principalmente en **Horizon OS (firmware) 23.0.1** y el paquete incorpora **Atmosphère 1.12.3** (con soporte básico hasta **Horizon OS 23.6.0**). Aunque algunos componentes podrían funcionar en otras versiones del sistema, no se garantiza la estabilidad ni el comportamiento esperado fuera de este entorno probado.

---

## Base del proyecto

- Paquete CFW basado en **Atmosphère**, **Hekate** y **HomeNX / SwitchU**.

---

## Aviso de uso

> [!IMPORTANT]
> Este proyecto está diseñado exclusivamente para la preservación y ejecución de copias de seguridad en formato `.xci` obtenidas de cartuchos físicos que el usuario posea legítimamente. **StratosNX CFW** no fomenta, promueve ni da soporte a la piratería ni a la distribución o uso de software obtenido de forma no autorizada.
