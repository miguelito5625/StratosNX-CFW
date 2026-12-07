# StratosNX CFW — Guía Rápida de Instalación

## 1. Descargar la última versión
Descarga el último lanzamiento de **StratosNX CFW** desde [GitHub Releases](https://github.com/miguelito5625/StratosNX-CFW/releases).

## 2. Preparar la microSD
1. Descomprime el paquete en tu PC.
2. Copia y reemplaza el contenido de **`SD_card_root/`** en la raíz de tu tarjeta microSD.
3. Coloca tus respaldos `.xci` (o splits `.xc0`/`.xc1` si usas FAT32) en `/games/`, `/xci/` o en la raíz de la microSD (o en una unidad USB externa).

## 3. Arrancar la consola
1. Inicia **Hekate** mediante tu modchip, RCM loader o [TegraRcmGUI](https://github.com/eliboa/TegraRcmGUI/releases/latest) usando `bootloader/update.bin` (o `payload.bin`).
2. En Hekate selecciona **Atmosphere** (o tu entrada **CFW - FSS0 EMU / SYS**).
3. Al llegar al menú HOME verás la notificación confirmando que **StratosNX CFW** y el sysmódulo XCI Loader están activos.

## 4. Montar y jugar tus `.xci`
1. Abre **XCI Loader NX** desde el Álbum (Homebrew Menu) o utiliza **XCIFlow (HomeNX)**.
2. Selecciona el juego `.xci` desde microSD o USB y pulsa **[A]** para montarlo como cartucho virtual.
3. Vuelve al menú HOME y lanza el juego directamente sin instalarlo.
