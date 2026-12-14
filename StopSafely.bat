@echo off
setlocal
cd /d "%~dp0"
echo This requests a safe stop of the selected default console run.
choice /c 12340 /n /m "1 Quick test, 2 Reviewer, 3 Original full, 4 Original smoke, 0 Cancel: "
if errorlevel 5 exit /b 0
if errorlevel 4 (set "RUN=smoke") else if errorlevel 3 (set "RUN=full") else if errorlevel 2 (set "RUN=review") else (set "RUN=quick")
if not exist "results\%RUN%_default\plan.csv" exit /b 1
echo stop>"results\%RUN%_default\STOP_REQUESTED"
echo Wait until the active process has exited before resuming.
pause
