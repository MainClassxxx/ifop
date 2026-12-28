@echo off
setlocal EnableExtensions
cd /d "%~dp0"

REM ADB: forward 8081, then open console-adb.html (default ws://127.0.0.1:8081/)
REM Keep this window open while using the console.

set "HTML=%~dp0console-adb.html"
if not exist "%HTML%" (
    echo [adb] ERROR: not found %HTML%
    pause
    exit /b 1
)

where adb >nul 2>&1
if errorlevel 1 (
    echo [adb] ERROR: adb not found. Install Android platform-tools and add to PATH
    pause
    exit /b 1
)

adb get-state >nul 2>&1
if errorlevel 1 (
    echo [adb] ERROR: no adb device. Connect the board first
    pause
    exit /b 1
)

echo [adb] adb forward tcp:8081 tcp:8081
adb forward --remove tcp:8081 >nul 2>&1
adb forward tcp:8081 tcp:8081
if errorlevel 1 (
    echo [adb] ERROR: adb forward failed
    pause
    exit /b 1
)

echo [adb] opening %HTML%
echo [adb] WebSocket: ws://127.0.0.1:8081/
echo [adb] Do NOT close this window while using the console.
start "" "%HTML%"

echo [adb] Press any key to stop and remove port forward
pause >nul

adb forward --remove tcp:8081 >nul 2>&1
echo [adb] port forward removed
exit /b 0
