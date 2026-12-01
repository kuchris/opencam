@echo off
setlocal
set "root=%~dp0"
set "output=%root%build\windows-x64"
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" (
    echo Visual Studio 2022 Build Tools with the C++ desktop workload is required.
    exit /b 1
)
for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "vspath=%%i"
if not defined vspath (
    echo The x64 MSVC build tools were not found.
    exit /b 1
)
call "%vspath%\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 exit /b 1
if not exist "%output%" mkdir "%output%"
if not exist "%output%" exit /b 1
pushd "%output%"
cl /nologo /std:c++20 /W4 /EHsc /permissive- /MT /O2 /DWIN32_LEAN_AND_MEAN /DNOMINMAX /LD "%root%camera\OpenCamSource.cpp" /link /OUT:OpenCamSource.dll /DEF:"%root%camera\OpenCamSource.def" mfplat.lib mf.lib mfuuid.lib ole32.lib uuid.lib
if errorlevel 1 goto build_failed
cl /nologo /std:c++20 /W4 /EHsc /permissive- /MT /O2 /DWIN32_LEAN_AND_MEAN /DNOMINMAX "%root%camera\OpenCam.cpp" /link /OUT:OpenCam.CameraHost.exe mfplat.lib mf.lib mfreadwrite.lib mfuuid.lib mfsensorgroup.lib ole32.lib user32.lib
if errorlevel 1 goto build_failed
popd
rem vcvars64 sets Platform=x64; clear it so .NET builds here and from the command line share one output folder.
set "Platform="
dotnet publish "%root%app\OpenCam.csproj" -c Release -r win-x64 --self-contained false -p:PublishSingleFile=true -p:DebugType=None -o "%output%"
if errorlevel 1 exit /b 1
rem Setup needs these files; every page in app\wwwroot must also reach the output.
for %%f in (OpenCam.exe OpenCam.CameraHost.exe OpenCamSource.dll WebView2Loader.dll) do (
    if not exist "%output%\%%f" (
        echo Build output is missing %%f.
        exit /b 1
    )
)
for %%f in ("%root%app\wwwroot\*") do (
    if not exist "%output%\wwwroot\%%~nxf" (
        echo Build output is missing wwwroot\%%~nxf.
        exit /b 1
    )
)
echo Built OpenCam in "%output%".
exit /b 0

:build_failed
popd
exit /b 1
