param([int[]] $Blocks = @(64,128), [string] $PythonPath = '')
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
$hostPath=Join-Path $repo 'build/windows/Release/aion_mouse_host.exe'
if(!(Test-Path -LiteralPath $hostPath)){throw 'Build aion_mouse_host first.'}
if((Get-NetTCPConnection -LocalPort 9235 -State Listen -ErrorAction SilentlyContinue) -or (Get-Process -Name aion_mouse_host -ErrorAction SilentlyContinue)){throw 'Previous mouse host/CDP port is in use.'}
# The flow seeds the occupied letter and the "letter taken" case through the real
# external CLI. Prefer the configured interpreter; the Store 'python' alias is not usable.
$python=$PythonPath
if(!$python){
    $cache=Join-Path $repo 'build/windows/CMakeCache.txt'
    if(Test-Path -LiteralPath $cache){
        $line=Select-String -Path $cache -Pattern '^Python3_EXECUTABLE:[^=]*=(.+)$' | Select-Object -First 1
        if($line){$python=$line.Matches[0].Groups[1].Value}
    }
}
if($python){$python=(Resolve-Path -LiteralPath $python).Path}
else{throw 'Pass -PythonPath for the AFX decision UI test.'}
$savedArguments=$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
$savedProfile=$env:WEBVIEW2_USER_DATA_FOLDER
$savedTestRun=$env:AION_MOUSE_TEST_RUN
$savedPython=$env:AION_CLI_PYTHON
try{
    $env:AION_CLI_PYTHON=$python
    foreach($block in $Blocks){
        if($block -notin @(64,128)){throw 'Use 64/128 samples.'}
        $preview=$null
        try{
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS='--remote-debugging-address=127.0.0.1 --remote-debugging-port=9235 --disable-background-timer-throttling --disable-renderer-backgrounding'
            $env:AION_MOUSE_TEST_RUN=[guid]::NewGuid().ToString('N')
            $env:WEBVIEW2_USER_DATA_FOLDER=Join-Path $repo "build/afx-decision-ui-profile-$block-$($env:AION_MOUSE_TEST_RUN)"
            $runDir=Join-Path $repo "build/windows/Release/wav-export-$block"
            Remove-Item (Join-Path $runDir 'afx-decision-command.json') -Force -ErrorAction SilentlyContinue
            Remove-Item (Join-Path $runDir 'afx-decision-ack') -Force -ErrorAction SilentlyContinue
            $preview=Start-Process -FilePath $hostPath -ArgumentList "$block --afx-decision --steady-start" -WindowStyle Hidden -PassThru
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            & node (Join-Path $repo 'tests/AfxDecisionUi.cjs') $block
            if($LASTEXITCODE -ne 0){throw "AFX decision UI failed at $block samples."}
        }finally{
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            $env:AION_MOUSE_TEST_RUN=$savedTestRun
            Remove-Item (Join-Path $repo "build/windows/Release/wav-export-$block/afx-decision-command.json") -Force -ErrorAction SilentlyContinue
            Remove-Item (Join-Path $repo "build/windows/Release/wav-export-$block/afx-decision-ack") -Force -ErrorAction SilentlyContinue
            if($preview -and !$preview.HasExited){$preview.CloseMainWindow() | Out-Null;if(!$preview.WaitForExit(10000)){throw "Owned AFX decision test host did not close: PID $($preview.Id)."}}
        }
    }
}finally{
    $env:AION_CLI_PYTHON=$savedPython
}
