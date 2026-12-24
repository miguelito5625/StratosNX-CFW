# build_nx_game_manager.ps1 — Compila y empaqueta NX XCI Converter (NXXCIConverter.nro)
param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"
$AppDir   = $PSScriptRoot
$RepoRoot = Split-Path -Parent $AppDir
Set-Location $AppDir

$env:DEVKITPRO = "C:/devkitPro"
$env:PATH = "C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Program Files\Git\usr\bin;" + $env:PATH

if ($Clean) {
    & make clean
}

Write-Host "[MAKE] Compilando NXXCIConverter.nro via Makefile..."
& make -j8
if ($LASTEXITCODE -ne 0) {
    throw "Falló la compilación de NXXCIConverter.nro"
}

$nroSrc = Join-Path $AppDir "NXXCIConverter.nro"
$dstDir = Join-Path $RepoRoot "SD_card_root\switch\NXXCIConverter"
New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
$nroDst = Join-Path $dstDir "NXXCIConverter.nro"
Copy-Item $nroSrc $nroDst -Force

$hash = (Get-FileHash $nroDst -Algorithm SHA256).Hash
$size = (Get-Item $nroDst).Length
Write-Host "[OK] $nroDst ($size bytes) SHA256=$hash"
