@echo off
setlocal
title Voidigo Steam Input Test
"%~dp0voidigo-steam-check.exe" input-join
set "test_result=%ERRORLEVEL%"
echo.
pause
exit /b %test_result%
