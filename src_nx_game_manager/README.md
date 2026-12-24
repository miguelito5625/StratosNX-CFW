# NX GAME MANAGER (v1.0.0)

Aplicación homebrew moderna para Nintendo Switch 1 (`.nro`) diseñada exclusivamente para listar juegos instalados en NAND y MicroSD, inspeccionar sus detalles y volcarlos/convertirlos a formato **`.xci`** en `/games/` (MicroSD o USB), con opción de desinstalar el título al finalizar conservando siempre las partidas guardadas (*save data*).

## Arquitectura Modular

```text
src_nx_game_manager/
├── Makefile                    # Build estándar de devkitPro para NXGameManager.nro
├── build_nx_game_manager.ps1   # Script auxiliar de compilación en Windows
├── icon.jpg                    # Ícono 256x256 del .nro
└── source/
    ├── main.c                  # Bucle 60 fps, navegación (D-Pad/Stick/Touch), modales y salida (+)
    ├── core/
    │   ├── logger.h / .c       # Log thread-safe en <carpeta_.nro>/nx_game_manager.log con fflush()
    │   ├── storage.h / .c      # MicroSD (statvfs) + USB hot-plug (libusbhsfs / StratosNX USB)
    │   ├── titles.h / .c       # Escaneo NS/NCM (NAND/SD), íconos JPEG, desinstalación segura sin tocar saves
    │   └── xci_builder.h / .c  # Constructor XCI/HFS0 en hilo secundario, tickets ES, split FAT32 4 GB y hash SHA-256
    └── ui/
        └── ui_renderer.h / .c  # Interfaz 1280x720 modo oscuro moderno a 60 fps (SDL2 + SDL2_ttf)
```

## Paquetes `dkp-pacman` Requeridos

Ejecuta el siguiente comando en tu entorno **devkitPro** (MSYS2 / Linux / macOS) para instalar todas las dependencias necesarias:

```bash
dkp-pacman -S --needed \
    switch-dev \
    switch-sdl2 \
    switch-sdl2_ttf \
    switch-freetype \
    switch-harfbuzz \
    switch-libpng \
    switch-libjpeg-turbo \
    switch-bzip2 \
    switch-zlib \
    switch-mesa \
    switch-libdrm_nouveau
```

### Soporte USB (`libusbhsfs`)
- **Instalación estándar (FAT12/16/32/exFAT — licencia ISC):**
  ```bash
  git clone --recursive https://github.com/DarkMatterCore/libusbhsfs.git
  cd libusbhsfs && make BUILD_TYPE=ISC install
  ```
- **Instalación completa con NTFS y EXT2/3/4 (licencia GPLv2+):**
  ```bash
  dkp-pacman -S --needed switch-ntfs-3g switch-lwext4
  git clone --recursive https://github.com/DarkMatterCore/libusbhsfs.git
  cd libusbhsfs && make BUILD_TYPE=GPL install
  ```
  Y compila con `make USBHSFS_GPL=1`.

## Compilación

```bash
cd src_nx_game_manager
make -j4
```

Esto generará **`NXGameManager.nro`**, listo para copiar en `sdmc:/switch/NXGameManager/NXGameManager.nro`.
