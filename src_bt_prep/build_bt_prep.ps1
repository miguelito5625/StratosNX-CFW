# build_bt_prep.ps1 - Compila y empaqueta StratosBTPrep v2.0 (.nro con SDL2 + SDL2_ttf)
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
    "-IC:/devkitPro/portlibs/switch/include",
    "-IC:/devkitPro/portlibs/switch/include/SDL2",
    "-IC:/devkitPro/portlibs/switch/include/freetype2",
    "-Isrc_bt_prep/source",
    "-Isrc_bootloader/stage2/bt"
)

$LDFLAGS = @(
    "-specs=C:/devkitPro/libnx/switch.specs",
    "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-fPIE",
    "-LC:/devkitPro/libnx/lib",
    "-LC:/devkitPro/portlibs/switch/lib"
)

$sources = @(
    @("src_bt_prep/source/bt_prep_core.c", "src_bt_prep/build/bt_prep_core.o"),
    @("src_bt_prep/source/bt_prep_ui.c",   "src_bt_prep/build/bt_prep_ui.o"),
    @("src_bt_prep/source/main.c",         "src_bt_prep/build/main.o")
)

foreach ($s in $sources) {
    Write-Host "[CC] $($s[0])"
    & aarch64-none-elf-gcc @CFLAGS -c $s[0] -o $s[1]
    if ($LASTEXITCODE -ne 0) { throw "Compilation failed: $($s[0])" }
}

Write-Host "[LD] src_bt_prep/build/stratos_bt_prep.elf"
& aarch64-none-elf-gcc @LDFLAGS `
    src_bt_prep/build/bt_prep_core.o `
    src_bt_prep/build/bt_prep_ui.o `
    src_bt_prep/build/main.o `
    -lSDL2_ttf -lfreetype -lharfbuzz -lpng16 -lbz2 -lz `
    -lSDL2 -lEGL -lglapi -ldrm_nouveau `
    -lnx -lm -lstdc++ `
    -o src_bt_prep/build/stratos_bt_prep.elf
if ($LASTEXITCODE -ne 0) { throw "Linking failed" }

Write-Host "[NACP] src_bt_prep/build/stratos_bt_prep.nacp"
& nacptool --create "StratosBTPrep" "StratosNX CFW Team" "2.0.0" src_bt_prep/build/stratos_bt_prep.nacp
if ($LASTEXITCODE -ne 0) { throw "nacptool failed" }

$iconArg = @()
if (Test-Path "src_bt_prep\icon.jpg") {
    $iconArg = @("--icon=src_bt_prep/icon.jpg")
}

Write-Host "[NRO] src_bt_prep/build/StratosBTPrep.nro"
& elf2nro src_bt_prep/build/stratos_bt_prep.elf src_bt_prep/build/StratosBTPrep.nro `
    @iconArg `
    --nacp=src_bt_prep/build/stratos_bt_prep.nacp
if ($LASTEXITCODE -ne 0) { throw "elf2nro failed" }

$dstDir = "SD_card_root\switch\StratosBTPrep"
New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
Copy-Item "src_bt_prep\build\StratosBTPrep.nro" "$dstDir\StratosBTPrep.nro" -Force

$hash = (Get-FileHash "$dstDir\StratosBTPrep.nro" -Algorithm SHA256).Hash
$size = (Get-Item "$dstDir\StratosBTPrep.nro").Length
Write-Host "[OK] $dstDir\StratosBTPrep.nro ($size B) SHA256=$hash"
