@echo off
chcp 65001 >nul
title StratosNX XCI Loader NX - Actualizar Base de Versiones
echo ===============================================================
echo   StratosNX XCI Loader NX - Generador de versions_db.tsv (PC)
echo ===============================================================
echo.
python "%~dp0actualizar_versiones_db.py"
if errorlevel 1 (
    echo.
    echo [ERROR] No se pudo completar la actualizacion. Verifica que Python 3 este instalado.
)
echo.
pause
