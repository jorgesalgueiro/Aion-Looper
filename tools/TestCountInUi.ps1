$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
if (Get-NetTCPConnection -LocalPort 9234 -State Listen -ErrorAction SilentlyContinue) { throw 'CDP port 9234 is already in use. Close the previous test session first.' }
$savedArguments = $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
$savedProfile = $env:WEBVIEW2_USER_DATA_FOLDER
$settingsPath = Join-Path $env:APPDATA 'Aion-Looper/Aion-Looper.settings'
$settingsExisted = Test-Path -LiteralPath $settingsPath
$originalSettings = $null
if ($settingsExisted) { $originalSettings = [IO.File]::ReadAllBytes($settingsPath) }
$preview = $null
try {
    if ($settingsExisted) {
        # Parse the original bytes so XML encoding markers stay out of the document.
        $settings = [Xml.XmlDocument]::new()
        $settings.XmlResolver = $null
        $stream = [IO.MemoryStream]::new($originalSettings, $false)
        try { $settings.Load($stream) } finally { $stream.Dispose() }
        foreach ($node in @($settings.PROPERTIES.VALUE)) {
            if ($node.name -eq 'filterState') { [void]$node.ParentNode.RemoveChild($node) }
        }
        $settings.Save($settingsPath)
    }
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = '--remote-debugging-address=127.0.0.1 --remote-debugging-port=9234 --disable-background-timer-throttling --disable-renderer-backgrounding'
    $env:WEBVIEW2_USER_DATA_FOLDER = Join-Path $repo 'build/countin-ui-profile'
    $preview = Start-Process -FilePath (Join-Path $repo 'build/windows/AionLooper_artefacts/Release/Standalone/Aion-Looper.exe') -WindowStyle Hidden -PassThru
    Write-Output "Native UI test started: PID $($preview.Id)"
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = $savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER = $savedProfile
    & node (Join-Path $repo 'tests/CountInWebAudio.cjs')
    if ($LASTEXITCODE -ne 0) { throw 'Original WebAudio count-in sound comparison failed.' }
    & node (Join-Path $repo 'tests/NudgeWebAudio.cjs')
    if ($LASTEXITCODE -ne 0) { throw 'Tiny-clip WebAudio nudge regression failed.' }
    & node (Join-Path $repo 'tests/LiveInputWebAudio.cjs')
    if ($LASTEXITCODE -ne 0) { throw 'Live input WebAudio downmix comparison failed.' }
    & node (Join-Path $repo 'tests/StutterWebAudio.cjs')
    if ($LASTEXITCODE -ne 0) { throw 'Stutter WebAudio comparison failed.' }
    & node (Join-Path $repo 'tests/NativeUiSmoke.cjs')
    if ($LASTEXITCODE -ne 0) { throw 'Native UI smoke failed.' }
} finally {
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS = $savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER = $savedProfile
    try {
        if ($preview) {
            $preview.Refresh()
            Write-Output ("Native UI process before owned cleanup: PID={0}, exited={1}, exitCode={2}" -f $preview.Id,$preview.HasExited,$(if ($preview.HasExited) { $preview.ExitCode } else { 'running' }))
        }
        if ($preview -and !$preview.HasExited) {
            $preview.CloseMainWindow() | Out-Null
            if (!$preview.WaitForExit(10000)) { throw "Test app did not shut down: PID $($preview.Id)." }
        }
    } finally {
        if ($settingsExisted) {
            [IO.File]::WriteAllBytes($settingsPath, $originalSettings)
        } elseif (Test-Path -LiteralPath $settingsPath) {
            Remove-Item -LiteralPath $settingsPath -Force
        }
    }
}
