@echo off
setlocal
cd /d "%~dp0"

echo ========================================
echo  Project139 - Update from Git
echo ========================================

where git >nul 2>nul
if errorlevel 1 (
    echo ERROR: Git was not found in PATH.
    pause
    exit /b 1
)

git rev-parse --is-inside-work-tree >nul 2>nul
if errorlevel 1 (
    echo ERROR: This folder is not a Git repository.
    pause
    exit /b 1
)

for /f "delims=" %%B in ('git branch --show-current') do set "CURRENT_BRANCH=%%B"
if not "%CURRENT_BRANCH%"=="main" (
    echo ERROR: Expected branch main, current branch is "%CURRENT_BRANCH%".
    echo Switch to main before running this update script.
    pause
    exit /b 1
)

echo.
echo Removing previous build directories...
if exist "build-x64\" (
    rmdir /s /q "build-x64"
    if exist "build-x64\" (
        echo ERROR: Could not remove build-x64.
        pause
        exit /b 1
    )
)
if exist "build-x86\" (
    rmdir /s /q "build-x86"
    if exist "build-x86\" (
        echo ERROR: Could not remove build-x86.
        pause
        exit /b 1
    )
)

git status --porcelain
for /f "delims=" %%S in ('git status --porcelain') do (
    echo ERROR: Local changes detected. Commit or stash them before updating.
    pause
    exit /b 1
)

echo.
echo Fetching origin...
git fetch origin
if errorlevel 1 goto :failed

echo.
echo Fast-forwarding main...
git pull --ff-only origin main
if errorlevel 1 goto :failed

echo.
echo Update completed.
pause
exit /b 0

:failed
echo.
echo ERROR: Update failed. Local files were not reset or overwritten by this script.
pause
exit /b 1
