@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-OpenCam.ps1" %*
set "status=%errorlevel%"
pause
exit /b %status%
