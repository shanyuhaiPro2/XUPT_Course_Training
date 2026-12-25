@echo off
chcp 65001 >nul
cd /d "%~dp0"
title XUPT Express Station GUI
echo Starting XUPT Express Station Visual UI...
echo Keep this window open while using the browser.
echo.
python web_gui.py
echo.
pause
