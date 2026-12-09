param([int[]] $Blocks = @(64,128), [string] $PythonPath = '', [string] $Selector = '')
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
$hostPath=Join-Path $repo 'build/windows/Release/aion_mouse_host.exe'
if(!(Test-Path -LiteralPath $hostPath)){throw 'Build aion_mouse_host first.'}
if((Get-NetTCPConnection -LocalPort 9235 -State Listen -ErrorAction SilentlyContinue) -or (Get-Process -Name aion_mouse_host -ErrorAction SilentlyContinue)){throw 'Previous mouse host/CDP port is in use.'}
$python=$PythonPath
if(!$python){
    $cache=Join-Path $repo 'build/windows/CMakeCache.txt'
    if(Test-Path -LiteralPath $cache){
        $line=Select-String -Path $cache -Pattern '^Python3_EXECUTABLE:[^=]*=(.+)$' | Select-Object -First 1
        if($line){$python=$line.Matches[0].Groups[1].Value}
    }
}
if($python){$python=(Resolve-Path -LiteralPath $python).Path}
else{throw 'Pass -PythonPath for the connected full preset audio test.'}
$savedArguments=$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
$savedProfile=$env:WEBVIEW2_USER_DATA_FOLDER
$savedTestRun=$env:AION_MOUSE_TEST_RUN
$savedPython=$env:AION_CLI_PYTHON
try{
    $env:AION_CLI_PYTHON=$python
    foreach($block in $Blocks){
        if($block -notin @(64,128)){throw 'Use 64/128 samples.'}
        $preview=$null
        $runDir=Join-Path $repo "build/windows/Release/wav-export-$block"
        try{
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS='--remote-debugging-address=127.0.0.1 --remote-debugging-port=9235 --disable-background-timer-throttling --disable-renderer-backgrounding'
            $env:AION_MOUSE_TEST_RUN=[guid]::NewGuid().ToString('N')
            $env:WEBVIEW2_USER_DATA_FOLDER=Join-Path $repo "build/full-preset-connected-profile-$block-$($env:AION_MOUSE_TEST_RUN)"
            foreach($name in 'cli-endpoint.json','output-capture-start','output-capture-stop','output-capture-started','output-capture-armed','output-capture-rejected.json','output-capture.json','output-capture.bin','clip-float-request','clip-float.json','clip-float.bin','reconfigure','reconfigure-ack','pause-audio','resume-audio','audio-paused','input-pulse','pause-after-bank','pause-after-bank-armed','bank-paused','pause-after-handoff','handoff-armed','handoff-paused','step-audio','step-paused','state-save','state-load','state-save-ack','state-load-ack'){
                Remove-Item (Join-Path $runDir $name) -Force -ErrorAction SilentlyContinue
            }
            Get-ChildItem (Join-Path $runDir 'state-saved-*.bin') -ErrorAction SilentlyContinue | Remove-Item -Force -ErrorAction SilentlyContinue
            $attempt=0
            while($true){
                $attempt++
                $env:WEBVIEW2_USER_DATA_FOLDER=Join-Path $repo "build/full-preset-connected-profile-$block-$($env:AION_MOUSE_TEST_RUN)-a$attempt"
                $preview=Start-Process -FilePath $hostPath -ArgumentList "$block --steady-start" -WindowStyle Hidden -PassThru
                Start-Sleep -Seconds 5
                $preview.Refresh()
                $hostState="attempt=$attempt pid=$($preview.Id) exited=$($preview.HasExited)"
                if($preview.HasExited){$hostState+=" code=$($preview.ExitCode)"}
                else{
                    try{$json=(Invoke-WebRequest -UseBasicParsing 'http://127.0.0.1:9235/json' -TimeoutSec 3).StatusCode;$hostState+=" cdp=$json"}
                    catch{$hostState+=" cdp=ERR:$($_.Exception.Message)"}
                }
                Write-Output $hostState
                if(-not $preview.HasExited -and $hostState -match 'cdp=200'){break}
                if($attempt -ge 3){throw "owned host did not start after $attempt attempts: $hostState"}
                if(-not $preview.HasExited){$preview.CloseMainWindow() | Out-Null;if(-not $preview.WaitForExit(8000)){$preview.Kill()}}
                Start-Sleep -Seconds 2
            }
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            & node (Join-Path $repo 'tests/FullPresetConnectedAudio.cjs') $block $Selector
            if($LASTEXITCODE -ne 0){throw "connected full preset PCM failed at $block samples (selector '$Selector')."}
        }finally{
            if($preview){$preview.Refresh();if($preview.HasExited){Write-Output "Owned host already exited: PID=$($preview.Id) code=$($preview.ExitCode)"}}
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            $env:AION_MOUSE_TEST_RUN=$savedTestRun
            foreach($name in 'reconfigure','reconfigure-ack','output-capture-start','output-capture-stop','output-capture-started','output-capture-armed','clip-float-request','pause-after-handoff','handoff-armed','handoff-paused','step-audio','step-paused'){
                Remove-Item (Join-Path $runDir $name) -Force -ErrorAction SilentlyContinue
            }
            if($preview -and !$preview.HasExited){$preview.CloseMainWindow() | Out-Null;if(!$preview.WaitForExit(15000)){throw "Owned full preset connected host did not close: PID $($preview.Id)."}}
        }
    }
}finally{
    $env:AION_CLI_PYTHON=$savedPython
}
