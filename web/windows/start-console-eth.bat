@echo off
setlocal EnableExtensions
cd /d "%~dp0"

REM Ethernet: open console.html (default ws://11.11.11.11:8081/)

set "HTML=%~dp0console.html"
if not exist "%HTML%" (
    echo [eth] ERROR: not found %HTML%
    pause
    exit /b 1
)

echo [eth] opening %HTML%
echo [eth] WebSocket: ws://11.11.11.11:8081/
start "" "%HTML%"

echo.
echo Press any key to close this window. The browser can stay open.
pause >nul
exit /b 0
