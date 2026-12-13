# build_bt_prep.ps1 - Compila y empaqueta StratosBTPrep.nro (devkitA64 + libnx)
$ErrorActionPreference = "Stop"
$RepoRoot = Split-Path -Parent $PSScriptRoot
Set-Location $RepoRoot

$env:DEVKITPRO = "C:/devkitPro"
$env:PATH = "C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\Program Files\Git\usr\bin;" + $env:PATH

New-Item -ItemType Directory -Force -Path "src_bt_prep\build" | Out-Null

$CFLAGS = @(
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-O2", "-Wall", "-Wextra", "-D__SWITCH__",
    "-IC:/devkitPro/libnx/include",
    "-Isrc_bootloader/stage2/bt"
)

$LDFLAGS = @(
    "-specs=C:/devkitPro/libnx/switch.specs",
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-LC:/devkitPro/libnx/lib"
)

Write-Host "[CC] src_bt_prep/source/main.c"
& aarch64-none-elf-gcc @CFLAGS -c src_bt_prep/source/main.c -o src_bt_prep/build/main.o
if ($LASTEXITCODE -ne 0) { throw "Compilation failed: src_bt_prep/source/main.c" }

Write-Host "[LD] src_bt_prep/build/stratos_bt_prep.elf"
& aarch64-none-elf-gcc @LDFLAGS src_bt_prep/build/main.o -lnx -o src_bt_prep/build/stratos_bt_prep.elf
if ($LASTEXITCODE -ne 0) { throw "Linking failed" }

Write-Host "[NACP] src_bt_prep/build/stratos_bt_prep.nacp"
& nacptool --create "StratosBTPrep" "StratosNX CFW Team" "1.0.0" src_bt_prep/build/stratos_bt_prep.nacp
if ($LASTEXITCODE -ne 0) { throw "nacptool failed" }

Write-Host "[NRO] src_bt_prep/build/StratosBTPrep.nro"
& elf2nro src_bt_prep/build/stratos_bt_prep.elf src_bt_prep/build/StratosBTPrep.nro `
    --nacp=src_bt_prep/build/stratos_bt_prep.nacp
if ($LASTEXITCODE -ne 0) { throw "elf2nro failed" }

$dstDir = "SD_card_root\switch\StratosBTPrep"
New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
Copy-Item "src_bt_prep\build\StratosBTPrep.nro" "$dstDir\StratosBTPrep.nro" -Force

$hash = (Get-FileHash "$dstDir\StratosBTPrep.nro" -Algorithm SHA256).Hash
$size = (Get-Item "$dstDir\StratosBTPrep.nro").Length
Write-Host "[OK] $dstDir\StratosBTPrep.nro ($size B) SHA256=$hash"
