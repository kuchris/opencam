param(
    [switch]$Uninstall,
    [switch]$Elevated,
    [string]$LogPath
)

$ErrorActionPreference = 'Stop'
$isAdmin = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)

if (-not $isAdmin) {
    if ($Elevated) { throw 'Administrator permissions are required for setup.' }
    $log = Join-Path ([IO.Path]::GetTempPath()) "OpenCam-Setup-$PID.log"
    $setupArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $PSCommandPath + '"'), '-Elevated',
        '-LogPath', ('"' + $log + '"'))
    if ($Uninstall) { $setupArgs += '-Uninstall' }
    $process = Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -Verb RunAs `
        -ArgumentList $setupArgs -WindowStyle Hidden -PassThru -Wait
    $reason = if (Test-Path -LiteralPath $log) { (Get-Content -LiteralPath $log -Raw).Trim() } else { '' }
    Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
    if ($process.ExitCode -ne 0) {
        if ($reason) { throw "OpenCam setup failed: $reason" }
        throw "OpenCam setup failed (exit $($process.ExitCode))."
    }
    if ($Uninstall) { Write-Host 'OpenCam was uninstalled.' }
    else { Write-Host "OpenCam was installed in $env:ProgramFiles\OpenCam." }
    exit 0
}

# The elevated copy runs in a hidden window, so pass any error back to the visible one.
trap {
    if ($LogPath) { "$_" | Set-Content -LiteralPath $LogPath -Encoding UTF8 }
    break
}

if (-not [Environment]::Is64BitProcess) { throw 'Run setup using 64-bit PowerShell.' }
$appDirectory = Join-Path $env:ProgramFiles 'OpenCam'
$classKey = 'SOFTWARE\Classes\CLSID\{A0DD165D-43A5-4A9B-934A-0E411FFB5555}'
$dllPath = Join-Path $appDirectory 'OpenCamSource.dll'
$exePath = Join-Path $appDirectory 'OpenCam.exe'
# Must match Receiver.PhonePort. The rule keeps its original name so existing installs aren't left with two rules.
$phonePort = 8765
$firewallRule = 'OpenCamPhone-LAN-TCP-8765'
$webDirectory = Join-Path $appDirectory 'wwwroot'
$appFiles = @('OpenCam.exe', 'OpenCam.CameraHost.exe', 'OpenCamSource.dll', 'WebView2Loader.dll')

# The pages are whatever .html, .js and .css files the build produced, so adding one needs no change here.
function Get-WebFiles($directory) {
    if (-not (Test-Path -LiteralPath $directory -PathType Container)) { return @() }
    @(Get-ChildItem -LiteralPath $directory -File |
        Where-Object { $_.Extension -in '.html', '.js', '.css' } |
        ForEach-Object Name)
}

# Windows Camera Frame Server can keep OpenCamSource.dll loaded after OpenCam closes.
# A loaded file can't be overwritten or deleted, but it can be renamed out of the way.
function Move-LockedFile($file) {
    $aside = "$file.$([DateTime]::Now.ToString('yyyyMMddHHmmssfff')).old"
    Move-Item -LiteralPath $file -Destination $aside
}

function Remove-OldFiles($base) {
    if (Test-Path -LiteralPath $base -PathType Container) {
        Get-ChildItem -LiteralPath $base -Filter '*.old' -File | ForEach-Object {
            Remove-Item -LiteralPath $_.FullName -ErrorAction SilentlyContinue
        }
    }
}

function Copy-ChangedFile($source, $target) {
    if ((Test-Path -LiteralPath $target -PathType Leaf) -and
        (Get-FileHash -LiteralPath $source).Hash -eq (Get-FileHash -LiteralPath $target).Hash) { return }
    try {
        Copy-Item -LiteralPath $source -Destination $target -Force
    } catch [System.IO.IOException], [System.UnauthorizedAccessException] {
        Move-LockedFile $target
        Copy-Item -LiteralPath $source -Destination $target -Force
    }
}

function Remove-OpenCamFiles($base, $fileNames) {
    foreach ($fileName in $fileNames) {
        $file = Join-Path $base $fileName
        if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { continue }
        try { Remove-Item -LiteralPath $file }
        catch [System.IO.IOException], [System.UnauthorizedAccessException] { Move-LockedFile $file }
    }
    Remove-OldFiles $base
    if ((Test-Path -LiteralPath $base -PathType Container) -and
        -not (Get-ChildItem -LiteralPath $base -Force | Select-Object -First 1)) {
        [IO.Directory]::Delete($base)
    }
}

# Copies the built pages and removes any an earlier version installed that this build no longer has.
function Sync-WebFiles($source, $target) {
    $files = Get-WebFiles $source
    [IO.Directory]::CreateDirectory($target) | Out-Null
    foreach ($file in $files) { Copy-ChangedFile (Join-Path $source $file) (Join-Path $target $file) }
    $stale = @(Get-WebFiles $target | Where-Object { $_ -notin $files })
    if ($stale) { Remove-OpenCamFiles $target $stale }
}

# Everything below runs only when the script is executed, not when tests load its functions.
if (Get-Process -Name OpenCam,OpenCam.CameraHost -ErrorAction SilentlyContinue) {
    throw 'Close OpenCam before running setup.'
}

if ($Uninstall) {
    [Microsoft.Win32.Registry]::LocalMachine.DeleteSubKeyTree($classKey, $false)
    Get-NetFirewallRule -Name $firewallRule -ErrorAction SilentlyContinue | Remove-NetFirewallRule
    Remove-OpenCamFiles $webDirectory (Get-WebFiles $webDirectory)
    Remove-OpenCamFiles $appDirectory $appFiles
    Write-Host 'OpenCam was uninstalled.'
    exit 0
}

$buildDirectory = Join-Path $PSScriptRoot 'build\windows-x64'
$buildWebDirectory = Join-Path $buildDirectory 'wwwroot'
$missing = $appFiles | Where-Object { -not (Test-Path -LiteralPath (Join-Path $buildDirectory $_) -PathType Leaf) }
if ($missing -or -not (Get-WebFiles $buildWebDirectory)) { throw 'Run Build-OpenCam.cmd before installing OpenCam.' }

# Frame Server keeps the camera DLL loaded and would keep running the old code after an update.
# Stopping it is safe once OpenCam is closed; Windows starts it again when an app opens a camera.
Get-Service -Name FrameServer, FrameServerMonitor -ErrorAction SilentlyContinue |
    Where-Object Status -eq 'Running' | Stop-Service -Force -ErrorAction SilentlyContinue
Remove-OldFiles $appDirectory
Sync-WebFiles $buildWebDirectory $webDirectory
foreach ($fileName in $appFiles) {
    Copy-ChangedFile (Join-Path $buildDirectory $fileName) (Join-Path $appDirectory $fileName)
}
$serverKey = [Microsoft.Win32.Registry]::LocalMachine.CreateSubKey("$classKey\InprocServer32")
try {
    $serverKey.SetValue('ThreadingModel', 'Both', [Microsoft.Win32.RegistryValueKind]::String)
    $serverKey.SetValue('', $dllPath, [Microsoft.Win32.RegistryValueKind]::String)
} finally {
    $serverKey.Dispose()
}
$rule = Get-NetFirewallRule -Name $firewallRule -ErrorAction SilentlyContinue
if ($rule) {
    $rule | Get-NetFirewallApplicationFilter | Set-NetFirewallApplicationFilter -Program $exePath | Out-Null
} else {
    New-NetFirewallRule -Name $firewallRule -DisplayName 'OpenCam iPhone pairing (private LAN)' `
        -Direction Inbound -Action Allow -Profile Private -RemoteAddress LocalSubnet `
        -Protocol TCP -LocalPort $phonePort -Program $exePath | Out-Null
}
Write-Host "OpenCam was installed in $appDirectory."
