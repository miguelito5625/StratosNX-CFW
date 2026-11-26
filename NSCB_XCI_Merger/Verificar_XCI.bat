@echo off
setlocal
chcp 65001 >nul
set "BASE_DIR=%~dp0"
set "NSCB_EXE=%BASE_DIR%nscb_rust.exe"
set "KEYS_FILE=%BASE_DIR%keys\prod.keys"

if not exist "%KEYS_FILE%" (
    echo [ERROR] No se encontro "%KEYS_FILE%".
    pause
    exit /b 1
)

if "%~1"=="" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%BASE_DIR%fusionar_xci_helper.ps1" -Mode verify
    exit /b %ERRORLEVEL%
)

echo ============================================================================
echo   NSCB Rust - Inspeccionar y Verificar archivo Switch ^(XCI/NSP/NSZ/XCZ^)
echo ============================================================================
echo Archivo: %~1
echo.
echo --- CONTENIDO DEL PAQUETE ---
"%NSCB_EXE%" --ADVcontentlist "%~1" --keys "%KEYS_FILE%"
echo.
echo --- VERIFICACION DE DESCIFRADO ^(lv1^) ---
"%NSCB_EXE%" -v "%~1" --vertype dec --keys "%KEYS_FILE%"
echo.
pause
endlocal
