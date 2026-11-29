param([int[]] $Blocks = @(64,128),[switch] $LearnOnly)
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
$hostPath=Join-Path $repo 'build/windows/Release/aion_mouse_host.exe'
if(!(Test-Path -LiteralPath $hostPath)){throw 'Build aion_mouse_host first.'}
if((Get-NetTCPConnection -LocalPort 9236 -State Listen -ErrorAction SilentlyContinue) -or (Get-Process -Name aion_mouse_host -ErrorAction SilentlyContinue)){throw 'Previous mouse host/CDP port is in use.'}
$savedArguments=$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
$savedProfile=$env:WEBVIEW2_USER_DATA_FOLDER
$savedTestRun=$env:AION_MOUSE_TEST_RUN
if(!$LearnOnly){
 & 'C:/Program Files/nodejs/node.exe' (Join-Path $repo 'tests/GrizWorkletOracle.cjs')
 if($LASTEXITCODE -ne 0){throw 'Isolated original Griz worklet oracle failed.'}
}
foreach($block in $Blocks){
 if($block -notin @(64,128)){throw 'Use 64/128 samples.'}
 $preview=$null
 try{
  $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS='--remote-debugging-address=127.0.0.1 --remote-debugging-port=9236 --disable-background-timer-throttling --disable-renderer-backgrounding'
  $env:AION_MOUSE_TEST_RUN=[guid]::NewGuid().ToString('N')
  $env:WEBVIEW2_USER_DATA_FOLDER=Join-Path $repo "build/griz-mouse-profile-$block-$($env:AION_MOUSE_TEST_RUN)"
  $preview=Start-Process -FilePath $hostPath -ArgumentList "$block --steady-start" -WindowStyle Hidden -PassThru
  $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
  $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
  $grizScriptArguments=@((Join-Path $repo 'tests/GrizUi.cjs'),$block)
  if($LearnOnly){$grizScriptArguments+='--learn-only'}
  & 'C:/Program Files/nodejs/node.exe' @grizScriptArguments
  if($LASTEXITCODE -ne 0){throw "Griz UI failed at $block samples."}
 }finally{
  $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
  $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
  $env:AION_MOUSE_TEST_RUN=$savedTestRun
  if($preview -and !$preview.HasExited){$preview.CloseMainWindow() | Out-Null;if(!$preview.WaitForExit(10000)){throw "Owned Griz test host did not close: PID $($preview.Id)."}}
 }
}
