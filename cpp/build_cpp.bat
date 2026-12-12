@echo off
rem Reproducible single-file C++20 MSVC x64 release build (/MD + Control Flow Guard)
rem for SH2EndingTracker.exe + test_parity.exe.
rem All intermediates, temporary files, and outputs stay strictly inside D:\antigrav\sh2_ending_tracker\cpp\build.
setlocal
cd /d "%~dp0"

if exist "build\obj" rmdir /s /q "build\obj"
if exist "build\release" rmdir /s /q "build\release"
if exist "build\test_parity.exe" del /f /q "build\test_parity.exe"

mkdir "build\obj"
mkdir "build\release"
if not exist "build\tmp" mkdir "build\tmp"

set "TEMP=%CD%\build\tmp"
set "TMP=%CD%\build\tmp"

rem Locate Visual Studio 2022 vcvars64.bat via vswhere or standard paths
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        if exist "%%i\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
    )
)
if "%VCVARS%"=="" (
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" (
        set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    ) else if exist "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" (
        set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    )
)
if "%VCVARS%"=="" (
    echo ERROR: Could not locate Visual Studio 2022 x64 vcvars64.bat.
    exit /b 1
)

call "%VCVARS%" >nul
if errorlevel 1 (
    echo ERROR: Failed to initialize MSVC x64 environment.
    exit /b 1
)

echo [1/3] Compiling Win32 resources (icon.ico + VERSIONINFO)...
rc.exe /nologo /I "%CD%" /I "%CD%\src" /fo "build\obj\resources.res" "src\resources.rc"
if errorlevel 1 (
    echo ERROR: rc.exe failed.
    exit /b 1
)

echo [2/3] Compiling x64 SH2EndingTracker.exe (/std:c++20 /O2 /MD /guard:cf /SUBSYSTEM:WINDOWS)...
cl.exe /nologo /std:c++20 /O2 /MD /guard:cf /EHsc /utf-8 /W4 /DNDEBUG /DUNICODE /D_UNICODE ^
    /Fo"build\obj\\" ^
    "src\parser.cpp" "src\scoring.cpp" "src\gui.cpp" "src\main.cpp" ^
    /link /NOLOGO /SUBSYSTEM:WINDOWS /MACHINE:X64 ^
    /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /OPT:REF /OPT:ICF /DEBUG:NONE /INCREMENTAL:NO ^
    /MANIFEST:EMBED /MANIFESTUAC:"level='asInvoker' uiAccess='false'" ^
    /OUT:"build\release\SH2EndingTracker.exe" ^
    "build\obj\resources.res" ^
    user32.lib gdi32.lib comdlg32.lib shell32.lib ole32.lib dwmapi.lib d2d1.lib dwrite.lib
if errorlevel 1 (
    echo ERROR: SH2EndingTracker.exe compilation/link failed.
    exit /b 1
)

echo [3/3] Compiling console parity test runner build\test_parity.exe (/MD /guard:cf)...
cl.exe /nologo /std:c++20 /O2 /MD /guard:cf /EHsc /utf-8 /W4 /DNDEBUG /DUNICODE /D_UNICODE ^
    /Fo"build\obj\test_parity.obj" ^
    "src\test_parity.cpp" ^
    /link /NOLOGO /SUBSYSTEM:CONSOLE /MACHINE:X64 ^
    /GUARD:CF /DYNAMICBASE /NXCOMPAT /HIGHENTROPYVA /OPT:REF /OPT:ICF /DEBUG:NONE /INCREMENTAL:NO ^
    /OUT:"build\test_parity.exe" ^
    "build\obj\parser.obj" "build\obj\scoring.obj" ^
    user32.lib shell32.lib
if errorlevel 1 (
    echo ERROR: test_parity.exe compilation/link failed.
    exit /b 1
)

echo.
echo Built release GUI:   %CD%\build\release\SH2EndingTracker.exe
echo Built parity runner: %CD%\build\test_parity.exe

powershell -NoProfile -Command "$zp = 'build\release\SH2EndingTracker_cpp.zip'; if (Test-Path $zp) { Remove-Item $zp -Force }; Add-Type -AssemblyName System.IO.Compression.FileSystem; $z = [System.IO.Compression.ZipFile]::Open($zp, 'Create'); [System.IO.Compression.ZipFileExtensions]::CreateEntryFromFile($z, 'build\release\SH2EndingTracker.exe', 'SH2EndingTracker.exe', 'Optimal') | Out-Null; $z.Dispose()"
if errorlevel 1 (
    echo ERROR: Failed to package SH2EndingTracker_cpp.zip.
    exit /b 1
)
echo Built release zip:   %CD%\build\release\SH2EndingTracker_cpp.zip
endlocal
