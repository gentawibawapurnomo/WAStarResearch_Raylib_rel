@echo off
setlocal
cd /d "%~dp0"
if "%~1"=="" goto menu
set "BIN=portable"
if exist "bin\x64\Release\WAStarResearch.exe" set "BIN=bin\x64\Release"
"%BIN%\WAStarResearch.exe" %*
exit /b %errorlevel%
:menu
call Start.bat
