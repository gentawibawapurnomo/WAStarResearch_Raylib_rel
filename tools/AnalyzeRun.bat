@echo off
setlocal
py -3 -c "import sys;sys.exit(sys.version_info < (3,9))" >nul 2>&1
if errorlevel 1 goto fallback
py -3 "%~dp0analyze.py" "%~1"
exit /b %errorlevel%
:fallback
python -c "import sys;sys.exit(sys.version_info < (3,9))" >nul 2>&1
if errorlevel 1 exit /b 1
python "%~dp0analyze.py" "%~1"
exit /b %errorlevel%
