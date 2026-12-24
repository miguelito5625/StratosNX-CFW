param(
    [switch]$SelfContained,
    [ValidateSet("Release", "Debug")]
    [string]$Configuration = "Release"
)

$ErrorActionPreference = "Stop"

$projectDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$nscbRoot   = Split-Path -Parent $projectDir
$csproj     = Join-Path $projectDir "AutoXciMerger.csproj"
$publishDir = Join-Path $projectDir "publish_tmp"
$targetExe  = Join-Path $nscbRoot "Auto_XCI_Merger.exe"

Write-Host "============================================================================" -ForegroundColor Cyan
Write-Host "  Compilando Auto XCI Merger (.NET 10 WPF -> Ejecutable .exe independiente)" -ForegroundColor Cyan
Write-Host "============================================================================" -ForegroundColor Cyan
Write-Host "Proyecto : $csproj"
Write-Host "Destino  : $targetExe"
Write-Host "Modo     : $(if ($SelfContained) { 'Self-Contained (incluye runtime .NET)' } else { 'Single-File ligero (usa .NET 10 Desktop instalado)' })"
Write-Host ""

if (Test-Path $publishDir) {
    Remove-Item -Recurse -Force $publishDir
}

$scFlag = if ($SelfContained) { "true" } else { "false" }

$publishArgs = @(
    "publish", $csproj,
    "-c", $Configuration,
    "-r", "win-x64",
    "--self-contained", $scFlag,
    "-p:PublishSingleFile=true",
    "-p:IncludeNativeLibrariesForSelfExtract=true",
    "-p:DebugType=none",
    "-p:DebugSymbols=false",
    "-o", $publishDir
)
if ($SelfContained) {
    $publishArgs += "-p:EnableCompressionInSingleFile=true"
}

& dotnet @publishArgs

if ($LASTEXITCODE -ne 0) {
    Write-Host "[ERROR] Falló la compilación de Auto_XCI_Merger.exe." -ForegroundColor Red
    exit $LASTEXITCODE
}

$builtExe = Join-Path $publishDir "Auto_XCI_Merger.exe"
if (-not (Test-Path $builtExe)) {
    Write-Host "[ERROR] No se encontró el ejecutable compilado en: $builtExe" -ForegroundColor Red
    exit 1
}

Copy-Item -Path $builtExe -Destination $targetExe -Force
Remove-Item -Recurse -Force $publishDir

$info = Get-Item $targetExe
$hash = (Get-FileHash -Algorithm SHA256 -Path $targetExe).Hash

Write-Host ""
Write-Host "[OK] Ejecutable generado correctamente:" -ForegroundColor Green
Write-Host "     Ruta   : $($info.FullName)"
Write-Host ("     Tamaño : {0:N2} MB ({1:N0} bytes)" -f ($info.Length / 1MB), $info.Length)
Write-Host "     SHA256 : $hash"
Write-Host ""

# Verificación de rutas relativas del backend
$nscbBackend = Join-Path $nscbRoot "nscb_rust.exe"
$keysPrimary = Join-Path $nscbRoot "keys\prod.keys"
$keysAlt     = Join-Path $nscbRoot "prod.keys"

Write-Host "Verificación del entorno NSCB_XCI_Merger:" -ForegroundColor Cyan
Write-Host ("  nscb_rust.exe : {0}" -f $(if (Test-Path $nscbBackend) { "OK ($nscbBackend)" } else { "NO ENCONTRADO" }))
Write-Host ("  prod.keys     : {0}" -f $(if (Test-Path $keysPrimary) { "OK ($keysPrimary)" } elseif (Test-Path $keysAlt) { "OK ($keysAlt)" } else { "NO ENCONTRADO" }))
