@echo off
rem One-click install: asks which game (Motor Raid and/or Manx TT) and which cabinet (Twin or DX), checks the ROMs,
rem fetches the compiler if needed (asks first) and builds that game to its own exe. Run it again for another one.
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\install.ps1"
pause
