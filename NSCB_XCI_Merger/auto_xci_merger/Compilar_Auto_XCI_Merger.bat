@echo off
setlocal
chcp 65001 >nul
set "SCRIPT_DIR=%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%SCRIPT_DIR%build.ps1" %*
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" (
    echo.
    echo [ERROR] La compilacion termino con codigo %RC%.
    pause
    exit /b %RC%
)
echo.
echo Listo. Puedes ejecutar "Auto_XCI_Merger.exe" desde la carpeta NSCB_XCI_Merger.
pause
endlocal
