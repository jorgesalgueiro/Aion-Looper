param([int[]] $Blocks = @(64,128))
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
$hostPath=Join-Path $repo 'build/windows/Release/aion_mouse_host.exe'
if(!(Test-Path -LiteralPath $hostPath)){throw 'Build aion_mouse_host first.'}
if((Get-NetTCPConnection -LocalPort 9235 -State Listen -ErrorAction SilentlyContinue) -or (Get-Process -Name aion_mouse_host -ErrorAction SilentlyContinue)){throw 'Previous mouse host/CDP port is in use.'}
$stamp=(Get-Date).ToUniversalTime().ToString('yyyyMMddTHHmmssfffZ')
$runDir=Join-Path $repo ("build/agent-automation/runs/input-zigz-save-state-$stamp-" + [guid]::NewGuid().ToString('N').Substring(0,8))
New-Item -ItemType Directory -Path $runDir -Force | Out-Null
$logPath=Join-Path $runDir 'input-zigz-save-state.log'
$savedArguments=$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
$savedProfile=$env:WEBVIEW2_USER_DATA_FOLDER
$savedTestRun=$env:AION_MOUSE_TEST_RUN
$savedOut=$env:AION_INPUT_ZIGZ_OUT
# Each phase gets its own owned host process and WebView2 profile; the load
# phase therefore shares only the saved project archive with the save phase.
function Start-OwnedHost([int]$Block,[string]$Phase){
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS='--remote-debugging-address=127.0.0.1 --remote-debugging-port=9235 --disable-background-timer-throttling --disable-renderer-backgrounding'
    $env:AION_MOUSE_TEST_RUN=[guid]::NewGuid().ToString('N')
    $env:WEBVIEW2_USER_DATA_FOLDER=Join-Path $repo "build/input-zigz-save-state-profile-$Block-$Phase-$($env:AION_MOUSE_TEST_RUN)"
    $process=Start-Process -FilePath $hostPath -ArgumentList "$Block --steady-start" -WindowStyle Hidden -PassThru
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
    return $process
}
function Stop-OwnedHost($Process){
    if($Process -and !$Process.HasExited){$Process.CloseMainWindow() | Out-Null;if(!$Process.WaitForExit(10000)){throw "Owned INPUT 0 ZigZ saved-state host did not close: PID $($Process.Id)."}}
}
function Wait-CdpPortFree(){
    for($n=0;$n -lt 100;++$n){
        if(!(Get-NetTCPConnection -LocalPort 9235 -State Listen -ErrorAction SilentlyContinue)){return}
        Start-Sleep -Milliseconds 100
    }
    throw 'CDP port 9235 did not become free between owned hosts.'
}
try{
    $env:AION_INPUT_ZIGZ_OUT=$runDir
    foreach($block in $Blocks){
        if($block -notin @(64,128)){throw 'Use 64/128 samples.'}
        foreach($phase in @('save','load')){
            if($phase -eq 'load'){Wait-CdpPortFree}
            $preview=$null
            try{
                $preview=Start-OwnedHost $block $phase
                & 'C:/Program Files/nodejs/node.exe' (Join-Path $repo 'tests/InputZigZSaveStateUi.cjs') $block $phase 2>&1 | Tee-Object -FilePath $logPath -Append
                if($LASTEXITCODE -ne 0){throw "INPUT 0 ZigZ $phase round failed at $block samples."}
            }finally{
                Stop-OwnedHost $preview
                $preview=$null
                $env:AION_MOUSE_TEST_RUN=$savedTestRun
                $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
                $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            }
        }
        $receiptPath=Join-Path $runDir "input-zigz-save-state-$block-receipt.json"
        if(!(Test-Path -LiteralPath $receiptPath)){throw "Missing INPUT 0 ZigZ saved-state receipt for $block samples."}
        $receipt=Get-Content -Raw -LiteralPath $receiptPath | ConvertFrom-Json
        if(@($receipt.lostFields).Count -ne 0){throw "First saved-state round lost fields at $block samples: $($receipt.lostFields -join ',')"}
        if(@($receipt.secondRound.lostFields).Count -ne 0){throw "Second saved-state round lost fields at $block samples: $($receipt.secondRound.lostFields -join ',')"}
        $crossPath=Join-Path $runDir "input-zigz-cross-process-$block-receipt.json"
        if(!(Test-Path -LiteralPath $crossPath)){throw "Missing INPUT 0 ZigZ cross-process receipt for $block samples."}
        $cross=Get-Content -Raw -LiteralPath $crossPath | ConvertFrom-Json
        if($cross.phase -ne 'load' -or -not $cross.completed){throw "Cross-process saved-state round did not complete at $block samples."}
        if(@($cross.lostFields).Count -ne 0){throw "Cross-process saved-state round lost fields at $block samples: $($cross.lostFields -join ',')"}
    }
}finally{
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
    $env:AION_MOUSE_TEST_RUN=$savedTestRun
    $env:AION_INPUT_ZIGZ_OUT=$savedOut
}
Write-Output "Evidence: $runDir"
