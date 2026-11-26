@echo off
setlocal
chcp 65001 >nul
set "BASE_DIR=%~dp0"
set "KEYS_SRC=%BASE_DIR%keys\prod.keys"
set "TOOLS_DIR=%TEMP%\nscb-desktop-tools"

if not exist "%TOOLS_DIR%" mkdir "%TOOLS_DIR%" >nul 2>&1

if exist "%KEYS_SRC%" (
    copy /Y "%KEYS_SRC%" "%BASE_DIR%prod.keys" >nul 2>&1
    copy /Y "%KEYS_SRC%" "%TOOLS_DIR%\prod.keys" >nul 2>&1
)

if exist "%BASE_DIR%nscb_rust.exe" (
    if not exist "%TOOLS_DIR%\nscb_rust.exe" (
        copy /Y "%BASE_DIR%nscb_rust.exe" "%TOOLS_DIR%\nscb_rust.exe" >nul 2>&1
    )
)

if not exist "%BASE_DIR%temp" mkdir "%BASE_DIR%temp" >nul 2>&1
if not exist "%BASE_DIR%salida_xci" mkdir "%BASE_DIR%salida_xci" >nul 2>&1

if not exist "%TOOLS_DIR%\settings.json" (
    powershell -NoProfile -Command "$s = @{ backendVersion = 'v0.1.18'; tempDir = '%BASE_DIR%temp' } | ConvertTo-Json; [System.IO.File]::WriteAllText('%TOOLS_DIR%\settings.json', $s, (New-Object System.Text.UTF8Encoding($false)))"
)

start "" "%BASE_DIR%nscb-desktop.exe"
endlocal
