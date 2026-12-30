param(
  [Parameter(Mandatory=$true)][string]$ExePath,
  [Parameter(Mandatory=$true)][string]$CliPath,
  [string]$SmokeScript = '',
  [int]$BlockSize=128,
  [string]$CliPython='C:/Users/jorge/.cache/codex-runtimes/codex-primary-runtime/dependencies/python/python.exe',
  [string]$NodeExe='C:/Program Files/nodejs/node.exe'
)
$ErrorActionPreference='Stop'
if (!(Test-Path -LiteralPath $ExePath)) { throw "Packaged executable missing: $ExePath" }
if (!(Test-Path -LiteralPath $CliPath)) { throw "Packaged CLI missing: $CliPath" }
if (-not $SmokeScript) {
  $scriptDir=Split-Path -Parent $MyInvocation.MyCommand.Path
  if (-not $scriptDir) { $scriptDir=$PSScriptRoot }
  $SmokeScript=Join-Path $scriptDir 'windows-smoke.cjs'
}
if (!(Test-Path -LiteralPath $SmokeScript)) { throw "Smoke script missing: $SmokeScript" }
if (!(Test-Path -LiteralPath $NodeExe)) { throw "Node executable missing: $NodeExe" }
if ($BlockSize -notin 64,128) { throw 'BlockSize must be 64 or 128' }
if (Get-Process -Name 'Aion-Looper' -ErrorAction SilentlyContinue) { throw 'Another Aion-Looper instance is running; refusing to share its settings' }
if (Get-NetTCPConnection -LocalPort 9236 -State Listen -ErrorAction SilentlyContinue) { throw 'Release smoke port already in use' }

$settings=Join-Path $env:APPDATA 'Aion-Looper/Aion-Looper.settings'
$backup=$null
if (Test-Path -LiteralPath $settings) {
  $backup=Join-Path $env:TEMP ('aion-settings-'+[guid]::NewGuid().ToString('N'))
  Copy-Item -LiteralPath $settings -Destination $backup
  $text=Get-Content -LiteralPath $settings -Raw
  if ($text -notmatch 'audioDeviceBufferSize="\d+"') {
    throw "Settings file lacks audioDeviceBufferSize: $settings"
  }
  $text=[regex]::Replace($text,'audioDeviceBufferSize="\d+"',"audioDeviceBufferSize=`"$BlockSize`"")
  Set-Content -LiteralPath $settings -Value $text -NoNewline
} else {
  $dir=Split-Path -Parent $settings
  New-Item -ItemType Directory -Path $dir -Force | Out-Null
  $seed="<?xml version=`"1.0`" encoding=`"UTF-8`"?>`n<PROPERTIES>`n  <VALUE name=`"audioSetup`">`n    <DEVICESETUP audioDeviceBufferSize=`"$BlockSize`"/>`n  </VALUE>`n  <VALUE name=`"shouldMuteInput`" val=`"1`"/>`n</PROPERTIES>`n"
  Set-Content -LiteralPath $settings -Value $seed -NoNewline
}

$profile=Join-Path $env:TEMP ('webview-'+[guid]::NewGuid().ToString('N'))
$cli=Join-Path $env:TEMP ('cli-'+[guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $cli | Out-Null
$saved=@{}
foreach ($name in @('WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS','WEBVIEW2_USER_DATA_FOLDER','AION_CLI_DIR','AION_CLI_PYTHON','RELEASE_CLI','RELEASE_ARCHIVE','BLOCK_SIZE')) {
  $saved[$name]=[Environment]::GetEnvironmentVariable($name,'Process')
}
$app=$null
Add-Type @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class PackagedReleaseTestWindow {
 delegate bool EnumProc(IntPtr h, IntPtr p);
 [DllImport("user32.dll")] static extern bool EnumWindows(EnumProc cb, IntPtr p);
 [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint pid);
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder t, int n);
 [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr h, int cmd);
 public static bool ShowOwned(uint pid) {
  bool found=false;
  EnumWindows((h,p)=>{uint owner; GetWindowThreadProcessId(h,out owner);
   if(owner==pid){var t=new StringBuilder(256);GetWindowText(h,t,256);
    if(t.ToString().Contains("Aion")){ShowWindow(h,9);found=true;}}
   return true;},IntPtr.Zero);
  return found;
 }
}
'@
$failure=$null
$negotiated=$null
try {
  $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS='--remote-debugging-address=127.0.0.1 --remote-debugging-port=9236'
  $env:WEBVIEW2_USER_DATA_FOLDER=$profile
  $env:AION_CLI_DIR=$cli
  $env:AION_CLI_PYTHON=$CliPython
  $env:RELEASE_CLI=$CliPath
  $env:RELEASE_ARCHIVE=Join-Path $env:TEMP ('release-smoke-'+[guid]::NewGuid().ToString('N')+'.aionp')
  $env:BLOCK_SIZE="$BlockSize"
  $app=Start-Process -FilePath $ExePath -WindowStyle Hidden -PassThru
  # Hidden WebViews unload deliberately; show only this isolated test process.
  $shown=$false
  for($i=0;$i -lt 150;$i++){
    if([PackagedReleaseTestWindow]::ShowOwned($app.Id)){$shown=$true;break}
    if($app.HasExited){throw 'Packaged release app exited before its test window appeared'}
    Start-Sleep -Milliseconds 100
  }
  if(!$shown){throw 'Isolated packaged release test window not found'}
  & $NodeExe $SmokeScript
  if ($LASTEXITCODE -ne 0) { throw "Packaged smoke failed (exit $LASTEXITCODE)" }
} catch {
  $failure=$_
} finally {
  if ($app -and !$app.HasExited) { Stop-Process -Id $app.Id -Force -ErrorAction SilentlyContinue; Start-Sleep -Milliseconds 500 }
  if (Test-Path -LiteralPath $settings) {
    $match=[regex]::Match((Get-Content -LiteralPath $settings -Raw),'audioDeviceBufferSize="(\d+)"')
    $negotiated=$match.Groups[1].Value
    if ($negotiated) { Write-Output "negotiated audioDeviceBufferSize=$negotiated (requested $BlockSize)" }
    if (-not $negotiated -or [int]$negotiated -ne $BlockSize) {
      if (-not $failure) { $failure="Requested buffer size $BlockSize not negotiated (saved='$negotiated' at $settings)" }
    }
  }
  if ($backup) {
    Copy-Item -LiteralPath $backup -Destination $settings -Force
    Remove-Item -LiteralPath $backup -Force
  }
  foreach ($entry in $saved.GetEnumerator()) { [Environment]::SetEnvironmentVariable($entry.Key,$entry.Value,'Process') }
  if (Test-Path -LiteralPath $profile) { Remove-Item -LiteralPath $profile -Recurse -Force -ErrorAction SilentlyContinue }
  if (Test-Path -LiteralPath $cli) { Remove-Item -LiteralPath $cli -Recurse -Force -ErrorAction SilentlyContinue }
  if ($env:RELEASE_ARCHIVE -and (Test-Path -LiteralPath $env:RELEASE_ARCHIVE)) { Remove-Item -LiteralPath $env:RELEASE_ARCHIVE -Force -ErrorAction SilentlyContinue }
}
if ($failure) { throw $failure }
