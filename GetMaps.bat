@echo off
setlocal
cd /d "%~dp0"
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\GetMaps.ps1"
set "RC=%errorlevel%"
if not "%RC%"=="0" echo If offline, copy dao-map.zip from https://movingai.com/benchmarks/dao/dao-map.zip into assets and retry.
if /i not "%~1"=="auto" pause
exit /b %RC%
