@echo off
rem Installs the ASI loader LE1Access needs (see LE1Access-install-loader.ps1).
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0LE1Access-install-loader.ps1"
echo.
pause
