@echo off
setlocal
cd /d "%~dp0"
py -3 -c "import sys;sys.exit(sys.version_info < (3,9))" >nul 2>&1
if errorlevel 1 goto python
py -3 tools\export.py %*
goto finish
:python
python tools\export.py %*
:finish
if errorlevel 1 echo Export failed. Check the message above.
pause
