@echo off
rem gta2-online: adds the mod to the GTA2 folder this file is in (see install.ps1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install.ps1" %*
pause
