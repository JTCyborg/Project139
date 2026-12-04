@echo off
setlocal
cd /d "%~dp0"

set "LOG_FILE=%~1"
if "%LOG_FILE%"=="" set "LOG_FILE=PROJECT_LOG.md"

if not exist "%LOG_FILE%" (
    echo ERROR: Log file not found: "%LOG_FILE%"
    echo Create PROJECT_LOG.md or pass the path to an existing log file.
    pause
    exit /b 1
)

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

git add -- "%LOG_FILE%"
if errorlevel 1 goto :failed

git diff --cached --quiet -- "%LOG_FILE%"
if not errorlevel 1 (
    echo No changes to the log. Nothing to commit.
    pause
    exit /b 0
)

for /f "delims=" %%B in ('git branch --show-current') do set "CURRENT_BRANCH=%%B"
if "%CURRENT_BRANCH%"=="" (
    echo ERROR: Could not determine the current branch.
    goto :failed
)

echo.
echo Committing log: %LOG_FILE%
git commit --only -m "Update project log" -- "%LOG_FILE%"
if errorlevel 1 goto :failed

echo.
echo Pushing branch %CURRENT_BRANCH% to origin...
git push origin HEAD
if errorlevel 1 goto :failed

echo.
echo Log committed and pushed successfully.
pause
exit /b 0

:failed
echo.
echo ERROR: Log synchronization failed.
echo The local commit, if created, has not been discarded.
pause
exit /b 1
