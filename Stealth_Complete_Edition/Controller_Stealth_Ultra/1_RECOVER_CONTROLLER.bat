@echo off
cd /d "%~dp0"
powershell -ExecutionPolicy Bypass -File "%~dp0recover_stealth.ps1"
pause
