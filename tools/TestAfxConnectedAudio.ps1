param([int[]] $Blocks = @(64,128), [string] $PythonPath = '')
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
else{throw 'Pass -PythonPath for the connected AFX audio test.'}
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
            $env:WEBVIEW2_USER_DATA_FOLDER=Join-Path $repo "build/afx-connected-audio-profile-$block-$($env:AION_MOUSE_TEST_RUN)"
            $runDir=Join-Path $repo "build/windows/Release/wav-export-$block"
            foreach($name in 'afx-decision-command.json','afx-decision-ack','output-capture-start','output-capture-stop','output-capture-started','output-capture-rejected.json','output-capture.json','output-capture.bin','clip-float-request','clip-float.json','clip-float.bin','pause-audio','resume-audio','audio-paused','reconfigure','reconfigure-ack','pause-after-finalizing'){
                Remove-Item (Join-Path $runDir $name) -Force -ErrorAction SilentlyContinue
            }
            $preview=Start-Process -FilePath $hostPath -ArgumentList "$block --afx-decision --steady-start" -WindowStyle Hidden -PassThru
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            & node (Join-Path $repo 'tests/AfxConnectedAudio.cjs') $block
            if($LASTEXITCODE -ne 0){throw "AFX connected PCM failed at $block samples."}
        }finally{
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            $env:AION_MOUSE_TEST_RUN=$savedTestRun
            foreach($name in 'afx-decision-command.json','afx-decision-ack','output-capture-start','output-capture-stop','output-capture-started','clip-float-request','clip-float.json','clip-float.bin'){
                Remove-Item (Join-Path $runDir $name) -Force -ErrorAction SilentlyContinue
            }
            if($preview -and !$preview.HasExited){$preview.CloseMainWindow() | Out-Null;if(!$preview.WaitForExit(15000)){throw "Owned AFX connected test host did not close: PID $($preview.Id)."}}
        }
    }
}finally{
    $env:AION_CLI_PYTHON=$savedPython
}
