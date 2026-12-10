param([int]$Block = 64)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$hostPath = Join-Path $repo 'build/windows/Release/aion_mouse_host.exe'
$node = 'C:/Program Files/nodejs/node.exe'
$python = 'C:/Users/jorge/.cache/codex-runtimes/codex-primary-runtime/dependencies/python/python.exe'
if (!(Test-Path -LiteralPath $hostPath)) { throw 'Build target aion_mouse_host first.' }
if ($Block -notin @(64, 128)) { throw 'Supported block sizes: 64, 128.' }
if (Get-NetTCPConnection -LocalPort 9235 -State Listen -ErrorAction SilentlyContinue) { throw 'CDP port 9235 is already in use.' }
if (Get-Process -Name aion_mouse_host -ErrorAction SilentlyContinue) { throw 'An existing mouse test host is running.' }
$savedArguments = $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
$savedProfile = $env:WEBVIEW2_USER_DATA_FOLDER
$savedDirectory = $env:AION_PROJECT_SAVE_UI_DIR
$savedPython = $env:AION_CLI_PYTHON
$run = [guid]::NewGuid().ToString('N')
$directory = Join-Path $repo "build/windows/Release/wav-export-$Block"
$profile = Join-Path $repo "build/project-save-ui-profile-$Block-$run"
New-Item -ItemType Directory -Force -Path $directory | Out-Null
Remove-Item -LiteralPath (Join-Path $directory 'project-ui.aionp') -Force -ErrorAction SilentlyContinue
$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = '--remote-debugging-address=127.0.0.1 --remote-debugging-port=9235 --disable-background-timer-throttling --disable-renderer-backgrounding'
$env:WEBVIEW2_USER_DATA_FOLDER = $profile
$env:AION_PROJECT_SAVE_UI_DIR = $directory
$env:AION_CLI_PYTHON = $python
$preview = $null
try {
    $preview = Start-Process -FilePath $hostPath -ArgumentList "$Block" -WindowStyle Hidden -PassThru
    $ready = $false
    for ($n = 0; $n -lt 120; $n++) {
        if (Get-NetTCPConnection -LocalPort 9235 -State Listen -ErrorAction SilentlyContinue) { $ready = $true; break }
        Start-Sleep -Milliseconds 250
    }
    if (!$ready) { throw 'WebView2 CDP port 9235 did not open.' }
    & $node (Join-Path $repo 'tests/ProjectSaveUi.cjs')
    if ($LASTEXITCODE -ne 0) { throw "Project save UI test failed with exit code $LASTEXITCODE" }
}
finally {
    if ($preview -and !$preview.HasExited) { Stop-Process -Id $preview.Id -Force -ErrorAction SilentlyContinue }
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = $savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER = $savedProfile
    $env:AION_PROJECT_SAVE_UI_DIR = $savedDirectory
    $env:AION_CLI_PYTHON = $savedPython
    Remove-Item -LiteralPath $profile -Recurse -Force -ErrorAction SilentlyContinue
}
