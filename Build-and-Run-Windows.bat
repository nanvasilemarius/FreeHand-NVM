@echo off
setlocal EnableExtensions EnableDelayedExpansion

REM ============================================================================
REM FreeHand-NVM (v0.1.6) — 1-Click Safeguarded Build & Run Launcher (Windows)
REM Compiles freehand_core.dll + Freehand.exe (ISO C99), runs 6/6 C99 unit
REM tests, verifies SHA-384 checksums, checks Python 3.10+, and launches app.
REM ============================================================================

cd /d "%~dp0"
set "REPO_ROOT=%CD%"
set "BUILD_SCRIPT=%REPO_ROOT%\desktop\native\build.ps1"
set "DIST_DIR=%REPO_ROOT%\desktop\native\dist"
set "APP_EXE=%DIST_DIR%\Freehand.exe"
set "CORE_DLL=%DIST_DIR%\freehand_core.dll"
set "SHA_FILE=%DIST_DIR%\SHA384SUMS-windows.txt"

echo.
echo [FreeHand-NVM] 1-Click Safeguarded Build ^& Run (Windows)
echo ------------------------------------------------------------

REM Safeguard 1: Ensure build script exists inside this repository.
if not exist "%BUILD_SCRIPT%" (
    echo [ERROR] Missing build script: "%BUILD_SCRIPT%"
    echo         Run this launcher from the FreeHand-NVM repository root.
    pause
    exit /b 1
)

REM Safeguard 2: Verify PowerShell is available.
where powershell >nul 2>&1
if errorlevel 1 (
    echo [ERROR] PowerShell was not found on PATH.
    pause
    exit /b 1
)

REM Safeguard 3: Verify Python 3.10+ (global py or python) is installed.
set "PY_CMD="
where py >nul 2>&1 && set "PY_CMD=py"
if not defined PY_CMD (
    where python >nul 2>&1 && set "PY_CMD=python"
)
if not defined PY_CMD (
    echo [ERROR] Python 3.10+ was not found on PATH.
    echo         Install Python 3.10 or newer from https://www.python.org/downloads/
    pause
    exit /b 1
)
%PY_CMD% -c "import sys; raise SystemExit(0 if sys.version_info >= (3, 10) else 1)" >nul 2>&1
if errorlevel 1 (
    echo [ERROR] Detected Python is older than 3.10. Please install Python 3.10+.
    pause
    exit /b 1
)

REM Safeguard 4: Verify C99 GCC compiler (MSYS2 UCRT64 or PATH) is available.
set "HAS_GCC="
if exist "C:\msys64\ucrt64\bin\gcc.exe" set "HAS_GCC=1"
if not defined HAS_GCC (
    where gcc >nul 2>&1 && set "HAS_GCC=1"
)
if not defined HAS_GCC (
    echo [ERROR] ISO C99 GCC compiler not found ^(expected C:\msys64\ucrt64\bin\gcc.exe or gcc on PATH^).
    echo         Install MSYS2 UCRT64 toolchain: pacman -S mingw-w64-ucrt-x86_64-gcc
    pause
    exit /b 1
)

REM Safeguard 5: Warn if an existing Freehand.exe instance is open.
tasklist /FI "IMAGENAME eq Freehand.exe" 2>nul | find /I "Freehand.exe" >nul
if not errorlevel 1 (
    echo [WARN]  Freehand.exe is currently running. Close it first if you want legacy dist synced cleanly.
)

echo [STEP 1/3] Compiling ISO C99 core DLL ^+ Win32/WebView2 shell and running 6/6 unit tests...
powershell -NoProfile -ExecutionPolicy Bypass -File "%BUILD_SCRIPT%" -Test
if errorlevel 1 (
    echo.
    echo [ERROR] Build or C99 unit tests failed. Refusing to launch.
    pause
    exit /b 1
)

REM Safeguard 6: Verify both built binaries and SHA-384 manifest exist and match.
if not exist "%APP_EXE%" (
    echo [ERROR] Compiled binary missing: "%APP_EXE%"
    pause
    exit /b 1
)
if not exist "%CORE_DLL%" (
    echo [ERROR] Compiled C99 ABI library missing: "%CORE_DLL%"
    pause
    exit /b 1
)

echo [STEP 2/3] Verifying SHA-384 integrity and Python C99 ABI binding...
powershell -NoProfile -ExecutionPolicy Bypass -Command ^
  "$lines = Get-Content -LiteralPath '%SHA_FILE%';" ^
  "foreach ($l in $lines) { $parts = $l -split '\s+', 2; if ($parts.Length -eq 2) { $p = Join-Path '%DIST_DIR%' $parts[1]; $h = (Get-FileHash -Algorithm SHA384 -LiteralPath $p).Hash.ToLowerInvariant(); if ($h -ne $parts[0].ToLowerInvariant()) { Write-Error ('SHA-384 mismatch for ' + $parts[1]); exit 1 } } }"
if errorlevel 1 (
    echo [ERROR] SHA-384 binary verification failed. Refusing to launch.
    pause
    exit /b 1
)

%PY_CMD% -I -c "import sys; sys.path.insert(0, 'src/freehand/runtime'); import native_core; assert native_core.engine_name() == 'c99-native', native_core.engine_name(); print('[OK]    Python runtime bound to:', native_core.native_library_path())"
if errorlevel 1 (
    echo [ERROR] Python runtime failed to bind freehand_core.dll ABI v1. Refusing to launch.
    pause
    exit /b 1
)

echo [STEP 3/3] Launching Freehand.exe...
start "" "%APP_EXE%"
exit /b 0
