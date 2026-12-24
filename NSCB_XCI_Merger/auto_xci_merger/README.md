# Auto XCI Merger — Aplicación de escritorio independiente para `NSCB_XCI_Merger`

Interfaz gráfica minimalista en tema oscuro (estética `NSCB Desktop`) dedicada exclusivamente a detectar, agrupar por **Title ID real** y empaquetar lotes de juegos de Nintendo Switch en archivos **Super `.xci`** únicos (`Base + Update + DLC`), reutilizando el motor `nscb_rust.exe` y las claves `keys\prod.keys` existentes en `NSCB_XCI_Merger`.

## Características clave
- **Entrada multiformato → Salida siempre Super `.xci`:** Acepta `.xci`, `.nsp`, `.nsz` y `.xcz` mezclados entre sí. Descomprime automáticamente `.nsz`/`.xcz` al vuelo y empaqueta cada juego en un único `.xci` libre de *titlerights*.
- **Agrupación real por Title ID (CNMT):** Inspecciona cada archivo con `nscb_rust.exe --ADVfilelist` sin depender del nombre de carpetas o archivos. Identifica Base (`...000`), Update (`...800`) y DLCs (`Base + 0x1000 + índice`), seleccionando automáticamente el Update más reciente si existen varias versiones y marcando avisos para Updates/DLCs huérfanos sin juego base.
- **Flujo secuencial en 3 estados:**
  1. **Estado inicial:** Área amplia de Drag & Drop + `Buscar Carpetas...`, `Carpeta de destino` y botón `INICIAR CONVERSIÓN` deshabilitados.
  2. **Archivos cargados:** Dropzone compacta en la parte superior con botón `Limpiar lista`, tarjetas de juegos agrupados (ícono desde caché NUTDB si existe, Title ID, badges `BASE`/`UPDATE`/`DLC`, vista previa `→ Output: ...xci`, estado y botón discreto para quitar juegos), habilitación de `Carpeta de destino` y activación en verde esmeralda de `INICIAR CONVERSIÓN` cuando existen juegos válidos y carpeta de destino elegida.
  3. **Conversión en lote:** Procesamiento secuencial en segundo plano con progreso general y por juego, botón para cancelar limpiamente entre juegos, verificación previa de espacio en disco y panel desplegable de logs reales del backend (`nscb_rust`).

## Estructura del módulo
```text
NSCB_XCI_Merger/
├── Auto_XCI_Merger.exe              <-- Ejecutable compilado listo para usar
├── nscb_rust.exe                    <-- Backend reutilizado (sin modificar)
├── keys/prod.keys                   <-- Claves reutilizadas (sin modificar)
└── auto_xci_merger/
    ├── AutoXciMerger.csproj
    ├── App.xaml / App.xaml.cs
    ├── MainWindow.xaml / MainWindow.xaml.cs
    ├── Models/
    │   ├── SwitchPackageInfo.cs
    │   ├── GameGroup.cs
    │   └── ConversionModels.cs
    ├── Services/
    │   ├── BackendLocator.cs        <-- Resolución automática de rutas relativas
    │   ├── PackageScanner.cs        <-- Escaneo recursivo + parser --ADVfilelist
    │   ├── TitleGrouper.cs          <-- Agrupación por Title ID y selección de Update más reciente
    │   ├── SuperXciConverter.cs     <-- Conversión secuencial a Super .xci y control de espacio
    │   └── IconResolver.cs          <-- Caché de íconos NUTDB con fallback monograma
    ├── Converters/ValueConverters.cs
    ├── Themes/DarkTheme.xaml
    ├── Assets/app.ico
    ├── build.ps1
    └── Compilar_Auto_XCI_Merger.bat
```

## Compilación
Desde PowerShell en la raíz del repositorio (requiere .NET 10 SDK):

```powershell
# Compilación single-file ligera (~400 KB, usa el runtime .NET 10 Desktop instalado)
powershell -ExecutionPolicy Bypass -File "NSCB_XCI_Merger\auto_xci_merger\build.ps1"

# Compilación 100 % autocontenida (para PCs sin runtime .NET instalado)
powershell -ExecutionPolicy Bypass -File "NSCB_XCI_Merger\auto_xci_merger\build.ps1" -SelfContained
```

También puedes hacer doble clic en `NSCB_XCI_Merger\auto_xci_merger\Compilar_Auto_XCI_Merger.bat`.
El ejecutable resultante se genera en `NSCB_XCI_Merger\Auto_XCI_Merger.exe` y resuelve automáticamente las rutas relativas hacia `nscb_rust.exe`, `keys\prod.keys`, `temp\` y `salida_xci\`.
