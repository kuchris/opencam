# Tests the file handling in Install-OpenCam.ps1 against temporary folders, without admin rights.
# Run with: powershell -NoProfile -ExecutionPolicy Bypass -File tests\setup\Install-OpenCam.Tests.ps1
$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot '..\..\Install-OpenCam.ps1'

# Load only setup's functions; its main body needs admin rights and changes the system.
$ast = [System.Management.Automation.Language.Parser]::ParseFile((Resolve-Path $script), [ref]$null, [ref]$null)
foreach ($function in $ast.FindAll({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] }, $false)) {
    . ([scriptblock]::Create($function.Extent.Text))
}

$failures = 0
function Test-Case($name, [scriptblock]$body) {
    $work = Join-Path ([IO.Path]::GetTempPath()) "opencam-setup-$([Guid]::NewGuid())"
    New-Item -ItemType Directory $work | Out-Null
    try {
        & $body $work
        Write-Host "  passed  $name"
    } catch {
        $script:failures++
        Write-Host "  FAILED  $name`n          $_"
    } finally {
        Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    }
}
function Assert-True($condition, $message) { if (-not $condition) { throw $message } }
function Write-Files($directory, [hashtable]$files) {
    New-Item -ItemType Directory -Force $directory | Out-Null
    foreach ($name in $files.Keys) { Set-Content -LiteralPath (Join-Path $directory $name) -Value $files[$name] -NoNewline }
}
function Read-File($path) { Get-Content -LiteralPath $path -Raw }

Write-Host 'Install-OpenCam.ps1'

Test-Case 'finds only pages (.html, .js, .css)' {
    param($work)
    Write-Files $work @{ 'a.html' = '1'; 'b.js' = '2'; 'c.css' = '3'; 'd.js.br' = '4'; 'e.json' = '5' }
    $names = Get-WebFiles $work | Sort-Object
    Assert-True (($names -join ',') -eq 'a.html,b.js,c.css') "got $($names -join ',')"
    Assert-True (@(Get-WebFiles (Join-Path $work 'missing')).Count -eq 0) 'a missing folder should have no pages'
}

Test-Case 'copies new and changed pages and removes pages the build no longer has' {
    param($work)
    $build = Join-Path $work 'build'
    $installed = Join-Path $work 'installed'
    Write-Files $build @{ 'desktop.html' = 'new'; 'video.js' = 'new'; 'styles.css' = 'same' }
    Write-Files $installed @{ 'desktop.html' = 'old'; 'styles.css' = 'same'; 'retired.js' = 'old'; 'notes.txt' = 'keep' }
    Sync-WebFiles $build $installed
    Assert-True ((Read-File (Join-Path $installed 'desktop.html')) -eq 'new') 'changed page was not updated'
    Assert-True ((Read-File (Join-Path $installed 'video.js')) -eq 'new') 'new page was not copied'
    Assert-True (-not (Test-Path (Join-Path $installed 'retired.js'))) 'retired page was not removed'
    Assert-True (Test-Path (Join-Path $installed 'notes.txt')) 'a non-page file was removed'
}

Test-Case 'creates the pages folder on first install' {
    param($work)
    $build = Join-Path $work 'build'
    Write-Files $build @{ 'phone.html' = 'x' }
    Sync-WebFiles $build (Join-Path $work 'fresh\wwwroot')
    Assert-True (Test-Path (Join-Path $work 'fresh\wwwroot\phone.html')) 'page was not copied into a new folder'
}

Add-Type -Namespace OpenCamTests -Name Native -MemberDefinition @'
[DllImport("kernel32", SetLastError = true, CharSet = CharSet.Unicode)] public static extern IntPtr LoadLibraryW(string path);
[DllImport("kernel32", SetLastError = true)] public static extern bool FreeLibrary(IntPtr module);
'@

Test-Case 'replaces a DLL that Windows has loaded' {
    param($work)
    $dll = Join-Path ([Environment]::SystemDirectory) 'version.dll'
    $target = Join-Path $work 'OpenCamSource.dll'
    $newBuild = Join-Path $work 'new.dll'
    Copy-Item $dll $target
    [IO.File]::WriteAllBytes($newBuild, [IO.File]::ReadAllBytes($dll) + [byte[]](1, 2, 3))
    # Loading the copy locks it the way Frame Server locks OpenCamSource.dll.
    $module = [OpenCamTests.Native]::LoadLibraryW($target)
    Assert-True ($module -ne [IntPtr]::Zero) 'test setup: could not load the DLL'
    try {
        $plainCopyFailed = try { Copy-Item -LiteralPath $newBuild -Destination $target -Force; $false } catch { $true }
        Assert-True $plainCopyFailed 'test setup: a plain copy over the loaded DLL should fail'
        Copy-ChangedFile $newBuild $target
        Assert-True ((Get-FileHash $newBuild).Hash -eq (Get-FileHash $target).Hash) 'locked DLL was not replaced'
        Assert-True (@(Get-ChildItem $work -Filter '*.old').Count -eq 1) 'the old DLL was not moved aside'
    } finally {
        [void][OpenCamTests.Native]::FreeLibrary($module)
    }
    Remove-OldFiles $work
    Assert-True (@(Get-ChildItem $work -Filter '*.old').Count -eq 0) 'leftover .old file was not cleaned up once unloaded'
}

Test-Case 'uninstall removes pages and the empty folder' {
    param($work)
    $installed = Join-Path $work 'wwwroot'
    Write-Files $installed @{ 'a.html' = '1'; 'b.js' = '2' }
    Remove-OpenCamFiles $installed (Get-WebFiles $installed)
    Assert-True (-not (Test-Path $installed)) 'pages folder was left behind'
}

if ($failures) { Write-Host "$failures setup test(s) failed."; exit 1 }
Write-Host 'All setup tests passed.'
