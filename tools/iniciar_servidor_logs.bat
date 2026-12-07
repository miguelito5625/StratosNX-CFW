@echo off
title VGC LIVE LOG SERVER - Nintendo Switch (192.168.1.18:5620)
color 0A
cd /d "%~dp0.."
python -u "tools\vgc_log_server.py" --host 0.0.0.0 --port 5620
pause
