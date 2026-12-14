@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0"
set "BIN=portable"
if exist "bin\x64\Release\WAStarResearch.exe" set "BIN=bin\x64\Release"
if not exist "%BIN%\WAStarResearch.exe" goto failed
echo.
echo   WAStar Research Lab   /   Windows x64
echo   Engine: %BIN%\WAStarResearch.exe
echo.
echo   1   Quick test       10 batches, all five modes, offline
echo   2   Reviewer        120 batches, 3450 requests, game maps and BFS
echo   3   Original full   648 batches, 37800 requests
echo   4   Open Raylib dashboard
echo   5   Prepare or verify the three game maps
echo   6   Original smoke   36 batches
echo   7   Run all measurements, original full then reviewer
echo   0   Exit
echo.
set "NAME=default"
if /i "%~1"=="review" goto review
if /i "%~1"=="quick" goto quick
if /i "%~1"=="gui" goto gui
choice /c 12345670 /n /m "Choose [1-7,0]: "
if errorlevel 8 exit /b 0
if errorlevel 7 goto both
if errorlevel 6 goto smoke
if errorlevel 5 goto maps
if errorlevel 4 goto gui
if errorlevel 3 goto full
if errorlevel 2 goto review
if errorlevel 1 goto quick
exit /b 1
:quick
call :run --review-smoke quick
goto finish
:review
call GetMaps.bat auto
if errorlevel 1 goto failed
call :run --review review
goto finish
:full
call :run --full full
goto finish
:smoke
call :run --smoke smoke
goto finish
:both
call GetMaps.bat auto
if errorlevel 1 goto failed
call :run --full full
if errorlevel 1 goto failed
if exist "results\full_%NAME%\STOP_REQUESTED" goto finish
call :run --review review
goto finish
:maps
call GetMaps.bat
exit /b %errorlevel%
:gui
if not exist "%BIN%\WAStarResearchGUI.exe" goto failed
start "" "%BIN%\WAStarResearchGUI.exe"
exit /b 0
:run
set "RESULT=results\%~2_%NAME%"
echo Results: %RESULT%
echo Use StopSafely.bat to stop after the current input or batch.
if exist "%RESULT%\STOP_REQUESTED" del /q "%RESULT%\STOP_REQUESTED"
"%BIN%\WAStarResearch.exe" %~1 "%RESULT%"
if errorlevel 1 exit /b 1
if exist "%RESULT%\STOP_REQUESTED" exit /b 0
call tools\AnalyzeRun.bat "%RESULT%"
if errorlevel 1 echo Analysis unavailable. Measurements are saved. Use Analyze.bat after installing Python 3.9+.
exit /b 0
:finish
if errorlevel 1 goto failed
echo.
echo See results in %RESULT%
if exist "%RESULT%\analysis\report.html" echo Open %RESULT%\analysis\report.html in your browser.
pause
exit /b 0
:failed
echo.
echo Check the error above. To build the x64 executables locally use BuildVS2022.bat.
pause
exit /b 1
