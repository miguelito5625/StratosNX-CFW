param(
    [ValidateSet("merge", "verify")]
    [string]$Mode = "merge",

    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]]$InputPaths
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Windows.Forms

$baseDir  = Split-Path -Parent $MyInvocation.MyCommand.Path
$nscbExe  = Join-Path $baseDir "nscb_rust.exe"
$keysFile = Join-Path $baseDir "keys\prod.keys"
$outDir   = Join-Path $baseDir "salida_xci"
$tempDir  = Join-Path $baseDir "temp"

$validExts = @(".nsp", ".nsz", ".xci", ".xcz")

New-Item -ItemType Directory -Force -Path $outDir, $tempDir | Out-Null

function Get-PackageMetadata {
    param([string]$FilePath)

    $prevErr = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    $lines = & $nscbExe --ADVfilelist $FilePath --keys $keysFile 2>&1
    $rc = $LASTEXITCODE
    $ErrorActionPreference = $prevErr

    if ($rc -ne 0) {
        return [PSCustomObject]@{
            Ok       = $false
            FilePath = $FilePath
            Error    = (($lines | ForEach-Object { "$_" }) -join " ").Trim()
        }
    }

    $entries = @()
    $currentTid = $null
    $currentName = $null
    $currentType = $null

    foreach ($raw in $lines) {
        $line = "$raw".Trim()
        if ($line -match '^CONTENT ID:\s*([0-9a-fA-F]{16})$') {
            if ($currentTid) {
                $entries += [PSCustomObject]@{ Tid = $currentTid; Name = $currentName; Type = $currentType }
            }
            $currentTid = $Matches[1].ToUpperInvariant()
            $currentName = $null
            $currentType = $null
        } elseif ($line -match '^-\s*Name:\s*(.+)$' -and -not $currentName) {
            $currentName = $Matches[1].Trim()
        } elseif ($line -match '^-\s*Content type:\s*(.+)$' -and -not $currentType) {
            $currentType = $Matches[1].Trim()
        }
    }
    if ($currentTid) {
        $entries += [PSCustomObject]@{ Tid = $currentTid; Name = $currentName; Type = $currentType }
    }

    if ($entries.Count -eq 0) {
        return [PSCustomObject]@{
            Ok       = $false
            FilePath = $FilePath
            Error    = "No se detecto ningun CONTENT ID valido en el paquete."
        }
    }

    # Determinar el Base Title ID y el rol principal del archivo
    $baseIds = New-Object System.Collections.Generic.HashSet[string]
    $hasBase = $false
    $hasUpd  = $false
    $hasDlc  = $false
    $bestName = $null

    foreach ($e in $entries) {
        $tidNum = [uint64]::Parse($e.Tid, [System.Globalization.NumberStyles]::HexNumber)
        $low12  = $tidNum -band [uint64]0xFFF

        if ($low12 -eq [uint64]0x000) {
            $baseNum = $tidNum
            $hasBase = $true
        } elseif ($low12 -eq [uint64]0x800) {
            $baseNum = $tidNum - [uint64]0x800
            $hasUpd = $true
        } else {
            # DLC: Base + 0x1000 + index (limpiar bits bajos 0..12 => 0x1FFF)
            $baseNum = $tidNum - ($tidNum -band [uint64]0x1FFF)
            $hasDlc = $true
        }

        [void]$baseIds.Add($baseNum.ToString("X16"))
        if ($e.Name -and (-not $bestName -or $low12 -eq [uint64]0x000)) {
            $bestName = $e.Name
        }
    }

    $role = if ($hasBase) { "BASE" } elseif ($hasUpd) { "UPD" } else { "DLC" }
    $primaryBaseId = ($baseIds | Select-Object -First 1)

    return [PSCustomObject]@{
        Ok          = $true
        FilePath    = $FilePath
        FileName    = [System.IO.Path]::GetFileName($FilePath)
        BaseTitleId = $primaryBaseId
        MultiGame   = ($baseIds.Count -gt 1)
        AllBaseIds  = @($baseIds)
        Role        = $role
        HasBase     = $hasBase
        HasUpdate   = $hasUpd
        HasDlc      = $hasDlc
        TitleName   = $bestName
    }
}

function Expand-SwitchInputs {
    param([string[]]$RawPaths)

    $resolved = New-Object System.Collections.Generic.List[string]
    $seen = New-Object System.Collections.Generic.HashSet[string]([System.StringComparer]::OrdinalIgnoreCase)

    foreach ($p in $RawPaths) {
        if ([string]::IsNullOrWhiteSpace($p)) { continue }
        $clean = $p.Trim('"')
        if (-not (Test-Path -LiteralPath $clean)) {
            Write-Host "[AVISO] No existe la ruta: $clean" -ForegroundColor Yellow
            continue
        }
        $item = Get-Item -LiteralPath $clean
        if ($item.PSIsContainer) {
            $found = Get-ChildItem -LiteralPath $item.FullName -Recurse -File | Where-Object {
                $validExts -contains $_.Extension.ToLowerInvariant()
            }
            foreach ($f in $found) {
                if ($seen.Add($f.FullName)) { $resolved.Add($f.FullName) }
            }
        } else {
            if ($validExts -contains $item.Extension.ToLowerInvariant()) {
                if ($seen.Add($item.FullName)) { $resolved.Add($item.FullName) }
            } else {
                Write-Host "[AVISO] Archivo ignorado (no es NSP/NSZ/XCI/XCZ): $($item.Name)" -ForegroundColor Yellow
            }
        }
    }

    return @($resolved)
}

if ($Mode -eq "merge") {
    $files = @()
    if ($InputPaths -and $InputPaths.Count -gt 0) {
        $files = Expand-SwitchInputs -RawPaths $InputPaths
    } else {
        $dlg = New-Object System.Windows.Forms.OpenFileDialog
        $dlg.Filter = "Archivos Nintendo Switch (*.nsp;*.nsz;*.xci;*.xcz)|*.nsp;*.nsz;*.xci;*.xcz|Todos los archivos (*.*)|*.*"
        $dlg.Title = "Selecciona archivos de 1 o VARIOS juegos (Base + Updates + DLCs). Se agruparan automaticamente por juego."
        $dlg.Multiselect = $true
        if ($dlg.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
            Write-Host "Operacion cancelada por el usuario."
            exit 0
        }
        $files = @($dlg.FileNames)
    }

    if ($files.Count -eq 0) {
        Write-Host "[ERROR] No se encontraron archivos .nsp/.nsz/.xci/.xcz validos." -ForegroundColor Red
        Read-Host "Presiona Enter para cerrar"
        exit 1
    }

    Write-Host "============================================================================"
    Write-Host "  NSCB Rust - Fusion Automatica por Juego (1 Super XCI por cada juego)"
    Write-Host "============================================================================"
    Write-Host "Analizando $($files.Count) archivo(s) para agruparlos por Title ID..."
    Write-Host ""

    $groups = [ordered]@{}
    $failedInspect = @()

    foreach ($f in $files) {
        $meta = Get-PackageMetadata -FilePath $f
        if (-not $meta.Ok) {
            Write-Host "  [ERROR] $([System.IO.Path]::GetFileName($f)): $($meta.Error)" -ForegroundColor Red
            $failedInspect += $meta
            continue
        }

        if ($meta.MultiGame) {
            Write-Host "  [AVISO] $($meta.FileName) ya contiene multiples juegos ($($meta.AllBaseIds -join ', ')) y no debe mezclarse asi." -ForegroundColor Yellow
        }

        $bid = $meta.BaseTitleId
        if (-not $groups.Contains($bid)) {
            $groups[$bid] = [PSCustomObject]@{
                BaseTitleId = $bid
                TitleName   = $meta.TitleName
                Items       = New-Object System.Collections.Generic.List[object]
            }
        }
        if ($meta.TitleName -and ($meta.HasBase -or -not $groups[$bid].TitleName)) {
            $groups[$bid].TitleName = $meta.TitleName
        }
        $groups[$bid].Items.Add($meta)
        Write-Host ("  [{0,-4}] [{1}] {2}" -f $meta.Role, $bid, $meta.FileName)
    }

    Write-Host ""
    Write-Host "Se detectaron $($groups.Count) juego(s) distinto(s):" -ForegroundColor Cyan
    Write-Host "Carpeta de salida: $outDir"
    Write-Host ""

    $okCount = 0
    $errCount = $failedInspect.Count
    $skipCount = 0
    $idx = 0

    foreach ($bid in $groups.Keys) {
        $idx++
        $g = $groups[$bid]
        $titleLabel = if ($g.TitleName) { $g.TitleName } else { "Juego $bid" }
        $hasBase = @($g.Items | Where-Object { $_.HasBase }).Count -gt 0

        # Ordenar: BASE primero, luego UPD, luego DLC
        $orderedItems = @(
            $g.Items | Sort-Object @{ Expression = { if ($_.HasBase) { 0 } elseif ($_.HasUpdate) { 1 } else { 2 } } }, FileName
        )

        Write-Host "----------------------------------------------------------------------------"
        Write-Host "[$idx/$($groups.Count)] $titleLabel [$bid] ($($orderedItems.Count) archivo(s))" -ForegroundColor White
        foreach ($it in $orderedItems) {
            Write-Host "    - [$($it.Role)] $($it.FileName)"
        }

        if (-not $hasBase) {
            Write-Host "  [OMITIDO] No se encontro el JUEGO BASE para [$bid] (solo Update/DLC). Sin el juego base no se puede crear un XCI jugable." -ForegroundColor Yellow
            $skipCount++
            continue
        }

        $groupFiles = @($orderedItems | ForEach-Object { $_.FilePath })
        $argsList = @("-d") + $groupFiles + @("-t", "xci", "-n", "--pv", "--keys", $keysFile, "-o", $outDir, "--temp-dir", $tempDir)

        $prevErr = $ErrorActionPreference
        $ErrorActionPreference = "Continue"
        & $nscbExe @argsList
        $rc = $LASTEXITCODE
        $ErrorActionPreference = $prevErr

        if ($rc -eq 0) {
            Write-Host "  [OK] XCI generado para $titleLabel [$bid]." -ForegroundColor Green
            $okCount++
        } else {
            Write-Host "  [ERROR] Fallo la fusion de $titleLabel [$bid] (codigo $rc)." -ForegroundColor Red
            $errCount++
        }
        Write-Host ""
    }

    Write-Host "============================================================================"
    Write-Host "Resumen final: $okCount XCI generado(s) | $skipCount omitido(s) | $errCount error(es)" -ForegroundColor Cyan
    Write-Host "Carpeta de salida: $outDir"
    Write-Host "============================================================================"
    Read-Host "Presiona Enter para cerrar"
    if ($errCount -gt 0) { exit 1 } else { exit 0 }
} else {
    $target = $null
    if ($InputPaths -and $InputPaths.Count -gt 0) {
        $target = $InputPaths[0].Trim('"')
    } else {
        $dlg = New-Object System.Windows.Forms.OpenFileDialog
        $dlg.Filter = "Archivos Nintendo Switch (*.nsp;*.nsz;*.xci;*.xcz)|*.nsp;*.nsz;*.xci;*.xcz|Todos los archivos (*.*)|*.*"
        $dlg.Title = "Selecciona el archivo XCI/NSP/NSZ/XCZ a inspeccionar y verificar"
        $dlg.Multiselect = $false
        if ($dlg.ShowDialog() -ne [System.Windows.Forms.DialogResult]::OK) {
            Write-Host "Operacion cancelada por el usuario."
            exit 0
        }
        $target = $dlg.FileName
    }

    Write-Host "============================================================================"
    Write-Host "  NSCB Rust - Contenido y Verificacion"
    Write-Host "============================================================================"
    Write-Host "Archivo: $target"
    Write-Host ""
    Write-Host "--- CONTENIDO DEL PAQUETE ---"
    & $nscbExe --ADVcontentlist $target --keys $keysFile
    Write-Host ""
    Write-Host "--- VERIFICACION DE DESCIFRADO (lv1) ---"
    & $nscbExe -v $target --vertype dec --keys $keysFile
    Write-Host ""
    Read-Host "Presiona Enter para cerrar"
}
