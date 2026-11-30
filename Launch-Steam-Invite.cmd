@echo off
setlocal
set "preview=%~dp0.preview\Voidigo"
if not exist "%preview%\voidigo.exe" (
    echo Run Prepare-Preview.ps1 with -IsolatedProfile first. See README.md for setup.
    pause
    exit /b 1
)
start "" /D "%preview%" "%preview%\voidigo.exe" --voidigo-coop-steam-menu
exit /b %ERRORLEVEL%
