@echo off
setlocal
cd /d "%~dp0"
set "folder=%~1"
if not defined folder set /p "folder=Run directory [results\review_default]: "
if not defined folder set "folder=results\review_default"
call tools\AnalyzeRun.bat "%folder%"
if errorlevel 1 goto failed
start "" "%folder%\analysis\report.html"
exit /b 0
:failed
echo Check the selected folder, Python 3.9+ and the error above.
pause
exit /b 1
