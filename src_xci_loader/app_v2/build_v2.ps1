# build_v2.ps1 — Compila y empaqueta StratosNX XCI Loader v2 sin tocar xci_loader v1
param(
    [switch]$RegenAssets,
    [switch]$RebuildForwarder,
    [switch]$DeploySD
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
Set-Location $RepoRoot

$env:DEVKITPRO = "C:/devkitPro"
$env:PATH = "C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Program Files\Git\usr\bin;" + $env:PATH

if ($RegenAssets) {
    python src_xci_loader\app_v2\gen_assets.py
}

if ($RebuildForwarder -or -not (Test-Path "src_xci_loader\app_v2\vgc_v2_forwarder_blob.c")) {
    Write-Host "[FWD] Generando y verificando forwarder Home Screen..."
    python src_xci_loader\forwarder\build_forwarder.py
    if ($LASTEXITCODE -ne 0) { throw "Forwarder build failed" }
}

New-Item -ItemType Directory -Force -Path "src_xci_loader\build" | Out-Null

$CFLAGS = @(
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-O3", "-Wall", "-Wextra", "-D__SWITCH__",
    "-IC:/devkitPro/libnx/include",
    "-IC:/devkitPro/portlibs/switch/include",
    "-Isrc_xci_loader/common",
    "-Isrc_xci_loader/app_v2"
)
$CFLAGS_RENDER = $CFLAGS + @("-ffast-math", "-funroll-loops")
$LDFLAGS = @(
    "-specs=C:/devkitPro/libnx/switch.specs",
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-LC:/devkitPro/libnx/lib",
    "-LC:/devkitPro/portlibs/switch/lib"
)

$sources = @(
    @("src_xci_loader/common/vgc_core.c",               "src_xci_loader/build/v2_vgc_core.o",       $false),
    @("src_xci_loader/common/vgc_debug.c",              "src_xci_loader/build/v2_vgc_debug.o",      $false),
    @("src_xci_loader/app_v2/vgc_v2_data.c",            "src_xci_loader/build/v2_data.o",           $false),
    @("src_xci_loader/app_v2/vgc_v2_audio.c",           "src_xci_loader/build/v2_audio.o",          $false),
    @("src_xci_loader/app_v2/vgc_v2_forwarder.c",       "src_xci_loader/build/v2_forwarder.o",      $false),
    @("src_xci_loader/app_v2/vgc_v2_forwarder_blob.c",  "src_xci_loader/build/v2_forwarder_blob.o", $false),
    @("src_xci_loader/app_v2/vgc_v2_jingles.c",         "src_xci_loader/build/v2_jingles.o",        $false),
    @("src_xci_loader/app_v2/vgc_v2_nextendo.c",        "src_xci_loader/build/v2_nextendo.o",       $false),
    @("src_xci_loader/app_v2/vgc_v2_render.c",          "src_xci_loader/build/v2_render.o",         $true),
    @("src_xci_loader/app_v2/main.c",                   "src_xci_loader/build/v2_main.o",           $true)
)

foreach ($s in $sources) {
    Write-Host "[CC] $($s[0])"
    $flags = if ($s[2]) { $CFLAGS_RENDER } else { $CFLAGS }
    & aarch64-none-elf-gcc @flags -c $s[0] -o $s[1]
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $($s[0])" }
}

Write-Host "[LD] src_xci_loader/build/xci_loader_v2.elf"
& aarch64-none-elf-gcc @LDFLAGS `
    src_xci_loader/build/v2_main.o `
    src_xci_loader/build/v2_data.o `
    src_xci_loader/build/v2_audio.o `
    src_xci_loader/build/v2_forwarder.o `
    src_xci_loader/build/v2_forwarder_blob.o `
    src_xci_loader/build/v2_jingles.o `
    src_xci_loader/build/v2_nextendo.o `
    src_xci_loader/build/v2_render.o `
    src_xci_loader/build/v2_vgc_core.o `
    src_xci_loader/build/v2_vgc_debug.o `
    -lvorbisidec -logg -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lnx -lm -o src_xci_loader/build/xci_loader_v2.elf
if ($LASTEXITCODE -ne 0) { throw "Linking failed" }

Write-Host "[NACP] src_xci_loader/build/xci_loader_v2.nacp"
& nacptool --create "XCI Loader NX" "StratosNX CFW Team" "2.1.0" src_xci_loader/build/xci_loader_v2.nacp
if ($LASTEXITCODE -ne 0) { throw "nacptool failed" }

Write-Host "[NRO] src_xci_loader/build/XCI Loader NX.nro"
& elf2nro src_xci_loader/build/xci_loader_v2.elf "src_xci_loader/build/XCI Loader NX.nro" `
    --icon=src_xci_loader/app_v2/icon_v2.jpg `
    --nacp=src_xci_loader/build/xci_loader_v2.nacp
if ($LASTEXITCODE -ne 0) { throw "elf2nro failed" }

$dstDir = "SD_card_root\switch\XCI Loader NX"
New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
Copy-Item "src_xci_loader\build\XCI Loader NX.nro" "$dstDir\XCI Loader NX.nro" -Force

if (Test-Path "SD_card_root\switch\xci_loader_v2") {
    Remove-Item "SD_card_root\switch\xci_loader_v2" -Recurse -Force
}

$hash = (Get-FileHash "$dstDir\XCI Loader NX.nro" -Algorithm SHA256).Hash
$size = (Get-Item "$dstDir\XCI Loader NX.nro").Length
Write-Host "[OK] $dstDir\XCI Loader NX.nro ($size B) SHA256=$hash"

if ($DeploySD) {
    $sdDrive = $null
    foreach ($d in @("D:", "E:", "F:", "G:", "H:")) {
        if (Test-Path "$d\atmosphere\package3") { $sdDrive = $d; break }
    }
    if ($sdDrive) {
        New-Item -ItemType Directory -Force -Path "$sdDrive\switch\XCI Loader NX" | Out-Null
        Copy-Item "$dstDir\XCI Loader NX.nro" "$sdDrive\switch\XCI Loader NX\XCI Loader NX.nro" -Force
        if (Test-Path "$sdDrive\switch\xci_loader_v2") {
            Remove-Item "$sdDrive\switch\xci_loader_v2" -Recurse -Force
        }
        Write-Host "[SYNC] Copiado tambien a $sdDrive\switch\XCI Loader NX\XCI Loader NX.nro"
    } else {
        Write-Host "[INFO] MicroSD con atmosphere\package3 no detectada; listo en $dstDir\XCI Loader NX.nro"
    }
}
