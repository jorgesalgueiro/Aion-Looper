param([string]$AppPath = '', [switch]$IncludeNativeUi)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (!$AppPath) { $AppPath = Join-Path $repo 'build/windows/AionLooper_artefacts/Release/Standalone/Aion-Looper.exe' }
if (!(Test-Path -LiteralPath $AppPath)) { throw 'Build the Standalone first.' }
if (Get-Process -Name 'Aion-Looper' -ErrorAction SilentlyContinue) { throw 'Leave the existing user Standalone untouched; close it before this test.' }
if (Get-NetTCPConnection -LocalPort 9234 -State Listen -ErrorAction SilentlyContinue) { throw 'CDP port 9234 is in use.' }
$settingsPath = Join-Path $env:APPDATA 'Aion-Looper/Aion-Looper.settings'
$existed = Test-Path -LiteralPath $settingsPath
$original = if ($existed) { [IO.File]::ReadAllBytes($settingsPath) } else { $null }
$saved = @{}
foreach ($key in @('WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS','WEBVIEW2_USER_DATA_FOLDER','AION_CLI_DIR','AION_CLI_PYTHON')) {
    $saved[$key] = [Environment]::GetEnvironmentVariable($key,'Process')
}
$app = $null
try {
    [xml]$settings = if ($existed) { [Text.Encoding]::UTF8.GetString($original) } else { '<PROPERTIES />' }
    foreach ($node in @($settings.PROPERTIES.VALUE)) {
        if ($node.name -eq 'filterState') { [void]$node.ParentNode.RemoveChild($node) }
        if ($node.name -eq 'shouldMuteInput') { $node.SetAttribute('val','1') }
    }
    New-Item -ItemType Directory -Path (Split-Path -Parent $settingsPath) -Force | Out-Null
    $settings.Save($settingsPath)
    $run = [guid]::NewGuid().ToString('N')
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = '--remote-debugging-address=127.0.0.1 --remote-debugging-port=9234 --disable-background-timer-throttling --disable-renderer-backgrounding'
    $env:WEBVIEW2_USER_DATA_FOLDER = Join-Path $repo "build/afx-standalone-profile-$run"
    $env:AION_CLI_DIR = Join-Path $repo "build/afx-standalone-cli-$run"
    if (!$env:AION_CLI_PYTHON) { throw 'Set AION_CLI_PYTHON to the configured Python interpreter.' }
    $app = Start-Process -FilePath (Resolve-Path -LiteralPath $AppPath).Path -WindowStyle Hidden -PassThru
    if ($IncludeNativeUi) {
        & node (Join-Path $repo 'tests/NativeUiSmoke.cjs')
        if ($LASTEXITCODE -ne 0) { throw 'Native Standalone smoke failed.' }
    }
    & node (Join-Path $repo 'tests/AfxStandaloneSmoke.cjs')
    if ($LASTEXITCODE -ne 0) { throw 'AFX Standalone bridge/CLI smoke failed.' }
} finally {
    if ($app -and !$app.HasExited) {
        [void]$app.CloseMainWindow()
        if (!$app.WaitForExit(10000)) { Stop-Process -Id $app.Id -Force; $app.WaitForExit() }
    }
    if ($existed) { [IO.File]::WriteAllBytes($settingsPath,$original) }
    elseif (Test-Path -LiteralPath $settingsPath) { Remove-Item -LiteralPath $settingsPath }
    foreach ($key in $saved.Keys) { [Environment]::SetEnvironmentVariable($key,$saved[$key],'Process') }
    Write-Output 'Original Standalone settings restored.'
}
