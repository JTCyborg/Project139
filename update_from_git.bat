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
if not defined CURRENT_BRANCH (
    echo ERROR: Detached HEAD state. Switch to a branch before updating.
    pause
    exit /b 1
)

echo.
echo Current branch: %CURRENT_BRANCH%
echo Keeping existing build directories; CMake will regenerate them when needed.

for /f "delims=" %%S in ('git status --porcelain') do (
    echo ERROR: Local changes detected. Commit or stash them before updating.
    git status --short
    pause
    exit /b 1
)

echo.
echo Fetching origin...
git fetch origin
if errorlevel 1 goto :failed

echo.
echo Fast-forwarding %CURRENT_BRANCH%...
git pull --ff-only origin "%CURRENT_BRANCH%"
if errorlevel 1 goto :failed

echo.
echo Update completed on branch %CURRENT_BRANCH%.
pause
exit /b 0

:failed
echo.
echo ERROR: Update failed. Local files were not reset or overwritten by this script.
pause
exit /b 1
