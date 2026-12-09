# build_portvault.ps1 — Compila y empaqueta PortVault NX (.nro)
param(
    [switch]$DeploySD
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $RepoRoot

$env:DEVKITPRO = "C:/devkitPro"
$env:PATH = "C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Program Files\Git\usr\bin;" + $env:PATH

New-Item -ItemType Directory -Force -Path "src_portvault\build" | Out-Null

$CFLAGS = @(
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-O2", "-Wall", "-Wextra", "-D__SWITCH__",
    "-IC:/devkitPro/libnx/include",
    "-IC:/devkitPro/libusbhsfs/include",
    "-IC:/devkitPro/portlibs/switch/include",
    "-IC:/devkitPro/portlibs/switch/include/SDL2",
    "-IC:/devkitPro/portlibs/switch/include/freetype2",
    "-Isrc_portvault/source"
)

$LDFLAGS = @(
    "-specs=C:/devkitPro/libnx/switch.specs",
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-LC:/devkitPro/libnx/lib",
    "-LC:/devkitPro/libusbhsfs/lib",
    "-LC:/devkitPro/portlibs/switch/lib"
)

$sources = @(
    @("src_portvault/source/pv_storage.c",  "src_portvault/build/pv_storage.o"),
    @("src_portvault/source/pv_transfer.c", "src_portvault/build/pv_transfer.o"),
    @("src_portvault/source/pv_ui.c",       "src_portvault/build/pv_ui.o"),
    @("src_portvault/source/main.c",        "src_portvault/build/main.o")
)

foreach ($s in $sources) {
    Write-Host "[CC] $($s[0])"
    & aarch64-none-elf-gcc @CFLAGS -c $s[0] -o $s[1]
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $($s[0])" }
}

Write-Host "[LD] src_portvault/build/portvault_nx.elf"
& aarch64-none-elf-gcc @LDFLAGS `
    src_portvault/build/main.o `
    src_portvault/build/pv_storage.o `
    src_portvault/build/pv_transfer.o `
    src_portvault/build/pv_ui.o `
    -lusbhsfs `
    -lSDL2_ttf -lfreetype -lharfbuzz -lpng16 -lbz2 -lz `
    -lSDL2 -lEGL -lglapi -ldrm_nouveau `
    -ljpeg `
    -lnx -lm -lstdc++ `
    -o src_portvault/build/portvault_nx.elf
if ($LASTEXITCODE -ne 0) { throw "Linking failed" }

Write-Host "[NACP] src_portvault/build/portvault_nx.nacp"
& nacptool --create "PortVault NX" "StratosNX CFW Team" "1.2.0" src_portvault/build/portvault_nx.nacp
if ($LASTEXITCODE -ne 0) { throw "nacptool failed" }

Write-Host "[NRO] src_portvault/build/PortVault NX.nro"
& elf2nro src_portvault/build/portvault_nx.elf "src_portvault/build/PortVault NX.nro" `
    --icon=src_portvault/icon.jpg `
    --nacp=src_portvault/build/portvault_nx.nacp
if ($LASTEXITCODE -ne 0) { throw "elf2nro failed" }

$dstDir = "SD_card_root\switch\PortVault NX"
New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
Copy-Item "src_portvault\build\PortVault NX.nro" "$dstDir\PortVault NX.nro" -Force

$hash = (Get-FileHash "$dstDir\PortVault NX.nro" -Algorithm SHA256).Hash
$size = (Get-Item "$dstDir\PortVault NX.nro").Length
Write-Host "[OK] $dstDir\PortVault NX.nro ($size B) SHA256=$hash"

if ($DeploySD) {
    $sdDrive = $null
    foreach ($d in @("D:", "E:", "F:", "G:", "H:")) {
        if (Test-Path "$d\atmosphere\package3") { $sdDrive = $d; break }
    }
    if ($sdDrive) {
        New-Item -ItemType Directory -Force -Path "$sdDrive\switch\PortVault NX" | Out-Null
        Copy-Item "$dstDir\PortVault NX.nro" "$sdDrive\switch\PortVault NX\PortVault NX.nro" -Force
        $sdHash = (Get-FileHash "$sdDrive\switch\PortVault NX\PortVault NX.nro" -Algorithm SHA256).Hash
        Write-Host "[SYNC] Copiado a $sdDrive\switch\PortVault NX\PortVault NX.nro SHA256=$sdHash"
    } else {
        Write-Host "[INFO] MicroSD con atmosphere\package3 no detectada; listo en $dstDir\PortVault NX.nro"
    }
}
