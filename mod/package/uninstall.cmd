@echo off
rem gta2-online: removes the mod from the GTA2 folder this file is in (see uninstall.ps1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0uninstall.ps1" %*
pause
