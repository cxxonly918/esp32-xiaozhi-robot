@echo off
chcp 65001 >nul
cd /d "%~dp0"
set PYTHONUTF8=1
title Xiaozhi AI Server
python -u server_ai.py
echo.
echo Server stopped.
pause
