@echo off
cd /d "%~dp0"
powershell -ExecutionPolicy Bypass -File "%~dp0serve_cfw.ps1" -WkfwFile "LBX1482_GTA6_V2_ULTIMATE.wkfw" -Md5File "LBX1482_GTA6_V2_ULTIMATE_MD5.bin" -Label "THIS ONE WORKS V2 (NO BOOTLOOP | SMOOTH 20 FX | PROFILE 6 RECORDER | CLEAN TRIGGERS)"
pause
