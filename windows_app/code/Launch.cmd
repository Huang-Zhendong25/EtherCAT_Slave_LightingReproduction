@echo off
setlocal
pushd "%~dp0"
set "PYTHONUTF8=1"
if exist ".venv\Scripts\python.exe" (
  ".venv\Scripts\python.exe" -B main.py
) else (
  python -B main.py
)
if errorlevel 1 pause
popd
endlocal
