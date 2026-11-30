@echo off
setlocal
set "preview=%~dp0.preview\Voidigo"
if not exist "%preview%\voidigo.exe" (
    echo Run Prepare-Preview.ps1 with -IsolatedProfile first. See README.md for setup.
    pause
    exit /b 1
)
set "mode=--voidigo-coop-steam-menu"
if /I "%~1"=="shared-run" set "mode=--voidigo-coop-shared-run"
start "" /D "%preview%" "%preview%\voidigo.exe" %mode%
exit /b %ERRORLEVEL%
