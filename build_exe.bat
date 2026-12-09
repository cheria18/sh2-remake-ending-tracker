@echo off
rem Rebuilds dist\SH2EndingTracker.exe from SH2EndingTracker.spec. All artifacts stay inside this folder.
setlocal
cd /d "%~dp0"
set "TEMP=%CD%\.tmp"
set "TMP=%CD%\.tmp"
set "PIP_CACHE_DIR=%CD%\.pip_cache"
set "PYINSTALLER_CONFIG_DIR=%CD%\.tmp\pyinstaller"
if not exist ".tmp" mkdir ".tmp"
if not exist ".venv\Scripts\python.exe" (
    python -m venv .venv
    ".venv\Scripts\python.exe" -m pip install -r requirements.txt
)
".venv\Scripts\python.exe" -m PyInstaller --noconfirm --clean --distpath dist --workpath build SH2EndingTracker.spec
if errorlevel 1 (
    echo BUILD FAILED
    exit /b 1
)
echo.
echo Built: %CD%\dist\SH2EndingTracker.exe
endlocal
