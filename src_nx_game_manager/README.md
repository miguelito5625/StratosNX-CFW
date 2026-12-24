# NX XCI Converter (v1.0.0)

Aplicación homebrew moderna para Nintendo Switch 1 (`.nro`) en modo oscuro (1280×720, 60 fps) con dos modos de operación:

1. **Convertir Juegos Instalados:** Lista los juegos instalados (> 500 MB) en NAND y MicroSD, inspecciona sus detalles y los vuelca a formato **`.xci`** en `/games/` (MicroSD o USB), ofreciendo desinstalar el título al finalizar conservando siempre las partidas guardadas (*save data*). Bloquea la conversión del juego anfitrión cuando se abre en modo Title Override `(R)`.
2. **Convertir Archivos en Almacenamiento:** Explorador de archivos simple (MicroSD y USB) con selección múltiple persistente entre carpetas/unidades para `.nsp`, `.nsz`, `.xci` y `.xcz`, análisis automático de encabezados/CNMT, **validación obligatoria de archivo Base** y construcción por lotes de **Super XCI** unificados (Base + Update + DLCs) con descompresión NCZ (Zstandard + AES-128-CTR por hardware) al vuelo y división automática FAT32 de 4 GB (`.xc0`/`.xc1`).

## Arquitectura Modular

```text
src_nx_game_manager/
├── Makefile                        # Build devkitPro para NXXCIConverter.nro
├── build_nx_game_manager.ps1       # Script auxiliar de compilación en Windows
├── icon.jpg                        # Ícono 256x256 del .nro
└── source/
    ├── main.c                      # Bucle 60 fps, pantallas, navegación (D-Pad/Stick/Touch) y modales
    ├── core/
    │   ├── logger.h / .c           # Log thread-safe en <carpeta_.nro>/nx_xci_converter.log con fflush()
    │   ├── storage.h / .c          # MicroSD (statvfs) + USB hot-plug (libusbhsfs / StratosNX USB)
    │   ├── titles.h / .c           # Escaneo NS/NCM (NAND/SD), NACP (incl. HOS 20+ DEFLATE), íconos JPEG
    │   ├── xci_builder.h / .c      # Constructor XCI/HFS0 desde juegos instalados (hilo secundario)
    │   ├── file_browser.h / .c     # Explorador simple MicroSD/USB, filtro .nsp/.nsz/.xci/.xcz y selección múltiple
    │   ├── pkg_analyzer.h / .c     # Analizador PFS0/HFS0/CNMT/NACP/NCZ, agrupación y validación de Base
    │   ├── super_xci_builder.h/.c  # Ensamblador Super XCI por lotes con streaming Zstd+AES-CTR para NSZ/XCZ
    │   └── zstd_wrapper.h / .c     # Wrapper Zstandard 1.5.7 (reutiliza libstratosphere/source/util/zstd.inc)
    └── ui/
        ├── app_icon_data.h         # Datos RGBA del ícono moderno
        └── ui_renderer.h / .c      # Interfaz 1280x720 modo oscuro moderno a 60 fps (SDL2 + SDL2_ttf)
```

## Compilación

```bash
cd src_nx_game_manager
make -j8
```

Genera **`NXXCIConverter.nro`**, listo para copiar en `sdmc:/switch/NXXCIConverter/NXXCIConverter.nro`.
