# build_overlay.ps1 — Compila StratosNX XCI Loader Overlay (.ovl) para Ultrahand / Tesla
param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $RepoRoot

$env:DEVKITPRO = "C:/devkitPro"
$env:PATH = "C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Program Files\Git\usr\bin;" + $env:PATH

$BuildDir = "src_xci_overlay\build"
if ($Clean -and (Test-Path $BuildDir)) {
    Remove-Item $BuildDir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$COMMON_FLAGS = @(
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-Os", "-Wall", "-Wextra", "-ffunction-sections", "-fdata-sections",
    "-D__SWITCH__",
    "-isystem", "C:/devkitPro/libnx/include",
    "-isystem", "src_xci_overlay/include",
    "-Isrc_xci_overlay/source",
    "-Isrc_xci_loader/common"
)

$CFLAGS   = $COMMON_FLAGS + @("-std=gnu11")
$CXXFLAGS = $COMMON_FLAGS + @("-std=gnu++20", "-fno-exceptions")

$LDFLAGS = @(
    "-specs=C:/devkitPro/libnx/switch.specs",
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-Wl,--gc-sections",
    "-Wl,-Map,$BuildDir/XCI-Loader-Overlay.map",
    "-LC:/devkitPro/libnx/lib"
)

$cSources = @(
    @("src_xci_loader/common/vgc_core.c",  "$BuildDir/vgc_core.o"),
    @("src_xci_loader/common/vgc_debug.c", "$BuildDir/vgc_debug.o")
)

$cppSources = @(
    @("src_xci_overlay/source/vgc_overlay_backend.cpp", "$BuildDir/vgc_overlay_backend.o"),
    @("src_xci_overlay/source/main.cpp",                "$BuildDir/main.o")
)

foreach ($s in $cSources) {
    Write-Host "[CC]  $($s[0])"
    & aarch64-none-elf-gcc @CFLAGS -c $s[0] -o $s[1]
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $($s[0])" }
}

foreach ($s in $cppSources) {
    Write-Host "[CXX] $($s[0])"
    & aarch64-none-elf-g++ @CXXFLAGS -c $s[0] -o $s[1]
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $($s[0])" }
}

Write-Host "[LD]  $BuildDir/XCI-Loader-Overlay.elf"
& aarch64-none-elf-g++ @LDFLAGS `
    "$BuildDir/main.o" `
    "$BuildDir/vgc_overlay_backend.o" `
    "$BuildDir/vgc_core.o" `
    "$BuildDir/vgc_debug.o" `
    -lnx -lm -o "$BuildDir/XCI-Loader-Overlay.elf"
if ($LASTEXITCODE -ne 0) { throw "Linking failed" }

Write-Host "[SIZE]"
& aarch64-none-elf-size "$BuildDir/XCI-Loader-Overlay.elf"

Write-Host "[NACP] $BuildDir/XCI-Loader-Overlay.nacp"
& nacptool --create "XCI Loader" "StratosNX CFW Team" "1.0.0" "$BuildDir/XCI-Loader-Overlay.nacp"
if ($LASTEXITCODE -ne 0) { throw "nacptool failed" }

Write-Host "[OVL] $BuildDir/XCI-Loader-Overlay.ovl"
& elf2nro "$BuildDir/XCI-Loader-Overlay.elf" "$BuildDir/XCI-Loader-Overlay.ovl" `
    --nacp="$BuildDir/XCI-Loader-Overlay.nacp"
if ($LASTEXITCODE -ne 0) { throw "elf2nro failed" }

$DstDir = "SD_card_root\switch\.overlays"
New-Item -ItemType Directory -Force -Path $DstDir | Out-Null
$DstPath = "$DstDir\XCI-Loader-Overlay.ovl"
Copy-Item "$BuildDir\XCI-Loader-Overlay.ovl" $DstPath -Force

$hash = (Get-FileHash $DstPath -Algorithm SHA256).Hash
$size = (Get-Item $DstPath).Length
Write-Host "[OK]  $DstPath ($size B) SHA256=$hash"
