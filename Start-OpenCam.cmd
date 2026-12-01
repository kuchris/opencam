@echo off
setlocal
set "receiver=%ProgramFiles%\OpenCam\OpenCam.exe"
if not exist "%receiver%" (
    echo Run Install-OpenCam.cmd before starting OpenCam.
    pause
    exit /b 1
)
start "" "%receiver%" %*
