$ErrorActionPreference = "Continue"
$env:DEVKITPRO = "C:/devkitPro"
$env:PATH = "C:\devkitPro\devkitA64\bin;C:\devkitPro\tools\bin;C:\devkitPro\msys2\usr\bin;C:\Users\exbinario\AppData\Local\SwitchBuildTools\cmake\bin;C:\Program Files\Git\bin;C:\Program Files\Git\usr\bin;" + $env:PATH

$srcDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$bldDir = Join-Path $srcDir "build"
$repoRoot = Split-Path -Parent $srcDir

# Ensure submodules exist if freshly cloned
$subMap = @{
    "submodules\borealis"            = "https://github.com/nadrino/borealis.git"
    "submodules\cpp-generic-toolbox" = "https://github.com/nadrino/cpp-generic-toolbox.git"
    "submodules\libtesla"            = "https://github.com/nadrino/libtesla.git"
    "submodules\simple-cpp-logger"   = "https://github.com/nadrino/simple-cpp-logger.git"
}
foreach ($kv in $subMap.GetEnumerator()) {
    $subPath = Join-Path $srcDir $kv.Key
    if (-not (Test-Path (Join-Path $subPath ".git"))) {
        Write-Host "[SUBMODULE] Cloning $($kv.Key)..."
        git clone --depth 1 $kv.Value $subPath
    }
}

New-Item -ItemType Directory -Force -Path $bldDir | Out-Null
cmake -G "Unix Makefiles" `
  -DCMAKE_MAKE_PROGRAM="C:/devkitPro/tools/bin/make.exe" `
  -DCMAKE_TOOLCHAIN_FILE="$srcDir/cmake/devkita64-libnx.cmake" `
  -DCMAKE_BUILD_TYPE=Release `
  -S "$srcDir" -B "$bldDir"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build "$bldDir" -- -j8
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$nro = Join-Path $bldDir "src\Applications\SimpleModManager\FastModManager.nro"
$dstDir = Join-Path $repoRoot "SD_card_root\switch\FastModManager"
New-Item -ItemType Directory -Force -Path $dstDir | Out-Null
Copy-Item -LiteralPath $nro -Destination (Join-Path $dstDir "FastModManager.nro") -Force
Write-Host "[OK] Built and staged: $(Join-Path $dstDir 'FastModManager.nro')"
(Get-FileHash (Join-Path $dstDir "FastModManager.nro") -Algorithm SHA256).Hash
