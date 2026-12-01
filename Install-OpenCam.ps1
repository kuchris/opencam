param(
    [switch]$Uninstall,
    [switch]$Elevated
)

$ErrorActionPreference = 'Stop'
$isAdmin = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator)

if (-not $isAdmin) {
    if ($Elevated) { throw 'Administrator permissions are required for setup.' }
    $setupArgs = @('-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', ('"' + $PSCommandPath + '"'), '-Elevated')
    if ($Uninstall) { $setupArgs += '-Uninstall' }
    $process = Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -Verb RunAs `
        -ArgumentList $setupArgs -WindowStyle Hidden -PassThru -Wait
    if ($process.ExitCode -ne 0) { throw "OpenCam setup failed (exit $($process.ExitCode))." }
    if ($Uninstall) { Write-Host 'OpenCam was uninstalled.' }
    else { Write-Host "OpenCam was installed in $env:ProgramFiles\OpenCam." }
    exit 0
}

if (-not [Environment]::Is64BitProcess) { throw 'Run setup using 64-bit PowerShell.' }
$appDirectory = Join-Path $env:ProgramFiles 'OpenCam'
$classKey = 'SOFTWARE\Classes\CLSID\{A0DD165D-43A5-4A9B-934A-0E411FFB5555}'
$dllPath = Join-Path $appDirectory 'OpenCamSource.dll'
$exePath = Join-Path $appDirectory 'OpenCam.exe'
$legacyDirectory = Join-Path $appDirectory 'Phone'
$firewallRule = 'OpenCamPhone-LAN-TCP-8765'
$webFiles = @('common.js', 'desktop.html', 'desktop.js', 'phone.html', 'phone.js', 'styles.css')
$webDirectory = Join-Path $appDirectory 'wwwroot'
$legacyWebDirectory = Join-Path $legacyDirectory 'wwwroot'
$appFiles = @('OpenCam.exe', 'OpenCam.CameraHost.exe', 'OpenCamSource.dll', 'WebView2Loader.dll')

function Copy-ChangedFile($source, $target) {
    if ((Test-Path -LiteralPath $target -PathType Leaf) -and
        (Get-FileHash -LiteralPath $source).Hash -eq (Get-FileHash -LiteralPath $target).Hash) { return }
    Copy-Item -LiteralPath $source -Destination $target -Force
}

function Remove-OpenCamFiles($base, $fileNames) {
    foreach ($fileName in $fileNames) {
        $file = Join-Path $base $fileName
        if (Test-Path -LiteralPath $file -PathType Leaf) { Remove-Item -LiteralPath $file }
    }
    if ((Test-Path -LiteralPath $base -PathType Container) -and
        -not (Get-ChildItem -LiteralPath $base -Force | Select-Object -First 1)) {
        [IO.Directory]::Delete($base)
    }
}

if (Get-Process -Name OpenCam,OpenCamPhone,OpenCam.CameraHost -ErrorAction SilentlyContinue) {
    throw 'Close OpenCam before running setup.'
}

if ($Uninstall) {
    [Microsoft.Win32.Registry]::LocalMachine.DeleteSubKeyTree($classKey, $false)
    Get-NetFirewallRule -Name $firewallRule -ErrorAction SilentlyContinue | Remove-NetFirewallRule
    Remove-OpenCamFiles $legacyWebDirectory $webFiles
    Remove-OpenCamFiles $legacyDirectory @('OpenCamPhone.exe')
    Remove-OpenCamFiles $webDirectory $webFiles
    Remove-OpenCamFiles $appDirectory $appFiles
    Write-Host 'OpenCam was uninstalled.'
    exit 0
}

$buildDirectory = Join-Path $PSScriptRoot 'build\windows-x64'
foreach ($fileName in ($appFiles + @($webFiles | ForEach-Object { "wwwroot\$_" }))) {
    if (-not (Test-Path -LiteralPath (Join-Path $buildDirectory $fileName) -PathType Leaf)) {
        throw 'Run Build-OpenCam.cmd before installing OpenCam.'
    }
}

[IO.Directory]::CreateDirectory($webDirectory) | Out-Null
foreach ($fileName in $appFiles) {
    Copy-ChangedFile (Join-Path $buildDirectory $fileName) (Join-Path $appDirectory $fileName)
}
foreach ($webFile in $webFiles) {
    Copy-ChangedFile (Join-Path $buildDirectory "wwwroot\$webFile") (Join-Path $webDirectory $webFile)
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
        -Protocol TCP -LocalPort 8765 -Program $exePath | Out-Null
}
Remove-OpenCamFiles $legacyWebDirectory $webFiles
Remove-OpenCamFiles $legacyDirectory @('OpenCamPhone.exe')
Write-Host "OpenCam was installed in $appDirectory."
