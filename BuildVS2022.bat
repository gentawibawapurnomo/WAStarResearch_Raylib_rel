@echo off
setlocal
cd /d "%~dp0"
set "FINDER=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%FINDER%" goto :missing
set "MSB="
pushd "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -version "[17.0,18.0)" -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find MSBuild\Current\Bin\MSBuild.exe`) do set "MSB=%%i"
popd
if not defined MSB goto :missing
"%MSB%" "WAStarResearch.sln" /m /p:Platform=x64 /p:Configuration=Release /verbosity:minimal
if errorlevel 1 goto :failed
echo.
echo Build complete. Start.bat now uses your Visual Studio x64 Release build.
pause
exit /b 0
:missing
echo Install Visual Studio 2022 with Desktop development with C++, MSVC v143 and Windows SDK.
echo Or open WAStarResearch.sln and select Release x64.
:failed
pause
exit /b 1
