@echo off
net session >nul 2>&1
if %errorlevel% neq 0 (
    echo Launching DEBUG installation as Administrator...
    powershell -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs"
    exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0install_debug_driver.ps1"
echo.
pause
