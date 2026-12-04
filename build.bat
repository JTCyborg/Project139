@echo off
setlocal
cd /d "%~dp0"

set "ARCH=x64"
if /I "%~1"=="x86" set "ARCH=Win32"
if /I "%~1"=="x64" set "ARCH=x64"

set "BUILD_DIR=build-%ARCH%"

echo ========================================
echo  Project139 - CMake Build
echo  Architecture: %ARCH%
echo  Configuration: Release
echo ========================================

where cmake >nul 2>nul
if errorlevel 1 (
    echo ERROR: CMake was not found in PATH.
    echo Install CMake and the Visual Studio C++ workload.
    pause
    exit /b 1
)

cmake -S "%~dp0" -B "%~dp0%BUILD_DIR%" -A %ARCH%
if errorlevel 1 goto :failed

cmake --build "%~dp0%BUILD_DIR%" --config Release --parallel
if errorlevel 1 goto :failed

echo.
echo Build completed.
echo Executable: %BUILD_DIR%\Release\Project139.exe
pause
exit /b 0

:failed
echo.
echo ERROR: Build failed. See the compiler output above.
pause
exit /b 1
