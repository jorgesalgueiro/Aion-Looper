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
try{
    $env:AION_INPUT_ZIGZ_OUT=$runDir
    foreach($block in $Blocks){
        if($block -notin @(64,128)){throw 'Use 64/128 samples.'}
        $preview=$null
        try{
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS='--remote-debugging-address=127.0.0.1 --remote-debugging-port=9235 --disable-background-timer-throttling --disable-renderer-backgrounding'
            $env:AION_MOUSE_TEST_RUN=[guid]::NewGuid().ToString('N')
            $env:WEBVIEW2_USER_DATA_FOLDER=Join-Path $repo "build/input-zigz-save-state-profile-$block-$($env:AION_MOUSE_TEST_RUN)"
            $preview=Start-Process -FilePath $hostPath -ArgumentList "$block --steady-start" -WindowStyle Hidden -PassThru
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            & 'C:/Program Files/nodejs/node.exe' (Join-Path $repo 'tests/InputZigZSaveStateUi.cjs') $block 2>&1 | Tee-Object -FilePath $logPath -Append
            if($LASTEXITCODE -ne 0){throw "INPUT 0 ZigZ saved-state round trip failed at $block samples."}
            $receiptPath=Join-Path $runDir "input-zigz-save-state-$block-receipt.json"
            if(!(Test-Path -LiteralPath $receiptPath)){throw "Missing INPUT 0 ZigZ saved-state receipt for $block samples."}
            $receipt=Get-Content -Raw -LiteralPath $receiptPath | ConvertFrom-Json
            if(@($receipt.lostFields).Count -ne 0){throw "First saved-state round lost fields at $block samples: $($receipt.lostFields -join ',')"}
            if(@($receipt.secondRound.lostFields).Count -ne 0){throw "Second saved-state round lost fields at $block samples: $($receipt.secondRound.lostFields -join ',')"}
        }finally{
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            $env:AION_MOUSE_TEST_RUN=$savedTestRun
            if($preview -and !$preview.HasExited){$preview.CloseMainWindow() | Out-Null;if(!$preview.WaitForExit(10000)){throw "Owned INPUT 0 ZigZ saved-state host did not close: PID $($preview.Id)."}}
        }
    }
}finally{
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
    $env:AION_MOUSE_TEST_RUN=$savedTestRun
    $env:AION_INPUT_ZIGZ_OUT=$savedOut
}
Write-Output "Evidence: $runDir"
