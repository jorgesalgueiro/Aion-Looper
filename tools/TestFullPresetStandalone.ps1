param([string] $PythonPath = '')
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
$app=Join-Path $repo 'build/windows/AionLooper_artefacts/Release/Standalone/Aion-Looper.exe'
if(!(Test-Path -LiteralPath $app)){throw 'Build AionLooper_Standalone first.'}
if(Get-NetTCPConnection -LocalPort 9236 -State Listen -ErrorAction SilentlyContinue){throw 'CDP port 9236 is already in use.'}
# The smoke spawns the real tools/aion.py. Prefer the configured interpreter; the
# Windows Store 'python' alias is not usable.
$python=$PythonPath
if(!$python){
    $cache=Join-Path $repo 'build/windows/CMakeCache.txt'
    if(Test-Path -LiteralPath $cache){
        $line=Select-String -Path $cache -Pattern '^Python3_EXECUTABLE:[^=]*=(.+)$' | Select-Object -First 1
        if($line){$python=$line.Matches[0].Groups[1].Value}
    }
}
if($python){$python=(Resolve-Path -LiteralPath $python).Path}
else{throw 'Pass -PythonPath for the Standalone FULL PRESET smoke.'}
$savedArguments=$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
$savedProfile=$env:WEBVIEW2_USER_DATA_FOLDER
$savedRoot=$env:AION_CLI_DIR
$savedPython=$env:AION_CLI_PYTHON
$run=[guid]::NewGuid().ToString('N')
$preview=$null
try{
    # Isolated CLI root and browser profile: this instance never uses (or closes)
    # a user's running app or its default CLI mailbox.
    $env:AION_CLI_DIR=Join-Path $repo "build/full-preset-standalone-$run"
    $env:AION_CLI_PYTHON=$python
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS='--remote-debugging-address=127.0.0.1 --remote-debugging-port=9236 --disable-background-timer-throttling --disable-renderer-backgrounding'
    $env:WEBVIEW2_USER_DATA_FOLDER=Join-Path $repo "build/full-preset-standalone-profile-$run"
    $preview=Start-Process -FilePath $app -WindowStyle Hidden -PassThru
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
    & node (Join-Path $repo 'tests/FullPresetStandaloneSmoke.cjs')
    if($LASTEXITCODE -ne 0){throw 'Standalone FULL PRESET apply/get smoke failed.'}
}finally{
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
    $env:AION_CLI_DIR=$savedRoot
    $env:AION_CLI_PYTHON=$savedPython
    if($preview -and !$preview.HasExited){$preview.CloseMainWindow() | Out-Null;if(!$preview.WaitForExit(10000)){throw "Owned Standalone smoke did not close: PID $($preview.Id)."}}
}
