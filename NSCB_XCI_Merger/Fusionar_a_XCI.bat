@echo off
setlocal
chcp 65001 >nul
set "BASE_DIR=%~dp0"
set "KEYS_FILE=%BASE_DIR%keys\prod.keys"

if not exist "%KEYS_FILE%" (
    echo [ERROR] No se encontro "%KEYS_FILE%".
    echo Coloca tu prod.keys en la carpeta "keys" y vuelve a intentar.
    pause
    exit /b 1
)

if "%~1"=="" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%BASE_DIR%fusionar_xci_helper.ps1" -Mode merge
    exit /b %ERRORLEVEL%
)

powershell -NoProfile -ExecutionPolicy Bypass -File "%BASE_DIR%fusionar_xci_helper.ps1" -Mode merge %*
exit /b %ERRORLEVEL%
