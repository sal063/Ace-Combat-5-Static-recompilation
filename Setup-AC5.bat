@echo off
rem Double-click to build Ace Combat 5 from your own disc image. See README.md.
rem Asks before downloading or installing anything.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\setup\setup_windows.ps1" %*
echo.
pause
