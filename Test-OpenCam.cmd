@echo off
rem Runs every OpenCam test: C# unit tests, web helper tests, setup tests, and the native camera self-test.
setlocal
pushd "%~dp0"
set "failed="

echo.
echo == C# tests
dotnet test tests\OpenCam.Tests\OpenCam.Tests.csproj --nologo --verbosity quiet
if errorlevel 1 set "failed=1"

echo.
echo == Web tests
node --test "tests/web/*.test.mjs"
if errorlevel 1 set "failed=1"

echo.
echo == Setup tests
powershell -NoProfile -ExecutionPolicy Bypass -File tests\setup\Install-OpenCam.Tests.ps1
if errorlevel 1 set "failed=1"

echo.
echo == Native camera self-test
if not exist build\windows-x64\OpenCam.CameraHost.exe (
    echo Skipped: run Build-OpenCam.cmd first.
    goto done
)
tasklist /fi "imagename eq OpenCam.exe" | find /i "OpenCam.exe" >nul
if not errorlevel 1 (
    echo Skipped: close OpenCam first. The self-test creates the camera pipe itself.
    goto done
)
build\windows-x64\OpenCam.CameraHost.exe --self-test
if errorlevel 1 set "failed=1"

:done
popd
echo.
if defined failed (
    echo Some tests failed.
    exit /b 1
)
echo All tests passed.
exit /b 0
