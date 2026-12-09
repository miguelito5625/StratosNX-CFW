# build_switchsweep.ps1 — Compila y empaqueta SwitchSweep NX (.nro)
param(
    [switch]$DeploySD
)

$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $RepoRoot

$env:DEVKITPRO = "C:/devkitPro"
$env:PATH = "C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Program Files\Git\usr\bin;" + $env:PATH

New-Item -ItemType Directory -Force -Path "src_switchsweep\build" | Out-Null

$CFLAGS = @(
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-O2", "-Wall", "-Wextra", "-D__SWITCH__",
    "-IC:/devkitPro/libnx/include",
    "-IC:/devkitPro/libusbhsfs/include",
    "-IC:/devkitPro/portlibs/switch/include",
    "-IC:/devkitPro/portlibs/switch/include/SDL2",
    "-IC:/devkitPro/portlibs/switch/include/freetype2",
    "-Isrc_switchsweep/source"
)

$LDFLAGS = @(
    "-specs=C:/devkitPro/libnx/switch.specs",
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-LC:/devkitPro/libnx/lib",
    "-LC:/devkitPro/libusbhsfs/lib",
    "-LC:/devkitPro/portlibs/switch/lib"
)

$sources = @(
    @("src_switchsweep/source/sw_storage.c", "src_switchsweep/build/sw_storage.o"),
    @("src_switchsweep/source/sw_ui.c",      "src_switchsweep/build/sw_ui.o"),
    @("src_switchsweep/source/main.c",       "src_switchsweep/build/main.o")
)

foreach ($s in $sources) {
    Write-Host "[CC] $($s[0])"
    & aarch64-none-elf-gcc @CFLAGS -c $s[0] -o $s[1]
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $($s[0])" }
}

Write-Host "[LD] src_switchsweep/build/switchsweep_nx.elf"
& aarch64-none-elf-gcc @LDFLAGS `
    src_switchsweep/build/main.o `
    src_switchsweep/build/sw_storage.o `
    src_switchsweep/build/sw_ui.o `
    -lusbhsfs `
    -lSDL2_ttf -lfreetype -lharfbuzz -lpng16 -lbz2 -lz `
    -lSDL2 -lEGL -lglapi -ldrm_nouveau `
    -ljpeg `
    -lnx -lm -lstdc++ `
    -o src_switchsweep/build/switchsweep_nx.elf
if ($LASTEXITCODE -ne 0) { throw "Linking failed" }

Write-Host "[NACP] src_switchsweep/build/switchsweep_nx.nacp"
& nacptool --create "SwitchSweep NX" "StratosNX CFW Team" "1.0.0" src_switchsweep/build/switchsweep_nx.nacp
if ($LASTEXITCODE -ne 0) { throw "nacptool failed" }

Write-Host "[NRO] src_switchsweep/build/SwitchSweep NX.nro"
& elf2nro src_switchsweep/build/switchsweep_nx.elf "src_switchsweep/build/SwitchSweep NX.nro" `
    --icon=src_switchsweep/icon.jpg `
    --nacp=src_switchsweep/build/switchsweep_nx.nacp
if ($LASTEXITCODE -ne 0) { throw "elf2nro failed" }

$dstDir = "SD_card_root\switch\SwitchSweep NX"
New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
Copy-Item "src_switchsweep\build\SwitchSweep NX.nro" "$dstDir\SwitchSweep NX.nro" -Force

$hash = (Get-FileHash "$dstDir\SwitchSweep NX.nro" -Algorithm SHA256).Hash
$size = (Get-Item "$dstDir\SwitchSweep NX.nro").Length
Write-Host "[OK] $dstDir\SwitchSweep NX.nro ($size B) SHA256=$hash"

if ($DeploySD) {
    $sdDrive = $null
    foreach ($d in @("D:", "E:", "F:", "G:", "H:")) {
        if (Test-Path "$d\atmosphere\package3") { $sdDrive = $d; break }
    }
    if ($sdDrive) {
        New-Item -ItemType Directory -Force -Path "$sdDrive\switch\SwitchSweep NX" | Out-Null
        Copy-Item "$dstDir\SwitchSweep NX.nro" "$sdDrive\switch\SwitchSweep NX\SwitchSweep NX.nro" -Force
        $sdHash = (Get-FileHash "$sdDrive\switch\SwitchSweep NX\SwitchSweep NX.nro" -Algorithm SHA256).Hash
        Write-Host "[SYNC] Copiado a $sdDrive\switch\SwitchSweep NX\SwitchSweep NX.nro SHA256=$sdHash"
    } else {
        Write-Host "[INFO] MicroSD con atmosphere\package3 no detectada; listo en $dstDir\SwitchSweep NX.nro"
    }
}
