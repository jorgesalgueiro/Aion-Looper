param([int[]] $Blocks = @(64,128), [string] $PythonPath = '')
$ErrorActionPreference='Stop'
$repo=Split-Path -Parent $PSScriptRoot
$hostPath=Join-Path $repo 'build/windows/Release/aion_mouse_host.exe'
if(!(Test-Path -LiteralPath $hostPath)){throw 'Build aion_mouse_host first.'}
if((Get-NetTCPConnection -LocalPort 9235 -State Listen -ErrorAction SilentlyContinue) -or (Get-Process -Name aion_mouse_host -ErrorAction SilentlyContinue)){throw 'Previous mouse host/CDP port is in use.'}
# The external-CLI convergence case spawns the real tools/aion.py. Prefer the
# configured interpreter; the Windows Store 'python' alias is not usable.
$python=$PythonPath
if(!$python){
    $cache=Join-Path $repo 'build/windows/CMakeCache.txt'
    if(Test-Path -LiteralPath $cache){
        $line=Select-String -Path $cache -Pattern '^Python3_EXECUTABLE:[^=]*=(.+)$' | Select-Object -First 1
        if($line){$python=$line.Matches[0].Groups[1].Value}
    }
}
if($python){$python=(Resolve-Path -LiteralPath $python).Path}
else{throw 'Pass -PythonPath for the external full preset CLI convergence test.'}
$savedArguments=$env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS
$savedProfile=$env:WEBVIEW2_USER_DATA_FOLDER
$savedTestRun=$env:AION_MOUSE_TEST_RUN
$savedPython=$env:AION_CLI_PYTHON
$runStamp=[datetime]::UtcNow.ToString('yyyyMMddTHHmmssfffZ')
$runRoot=Join-Path $repo "build/agent-automation/runs/full-preset-ui-$runStamp-$([guid]::NewGuid().ToString('N').Substring(0,8))"
New-Item -ItemType Directory -Path $runRoot -Force | Out-Null
Write-Output "Full preset UI diagnostics: $runRoot"

function Test-PortListening {
    param([int]$LocalPort)
    return [bool](Get-NetTCPConnection -LocalPort $LocalPort -State Listen -ErrorAction SilentlyContinue)
}

function Get-DescendantProcessIds {
    param([int]$RootId)
    $children=@{}
    try{
        Get-CimInstance Win32_Process -ErrorAction Stop | ForEach-Object {
            $parentId=[int]$_.ParentProcessId
            if(!$children.ContainsKey($parentId)){$children[$parentId]=@()}
            $children[$parentId]+=[int]$_.ProcessId
        }
    }catch{return @()}
    $result=New-Object 'System.Collections.Generic.List[int]'
    $queue=New-Object 'System.Collections.Generic.Queue[int]'
    $queue.Enqueue($RootId)
    while($queue.Count -gt 0){
        $current=$queue.Dequeue()
        if($children.ContainsKey($current)){
            foreach($child in $children[$current]){
                if(!$result.Contains($child)){$result.Add($child);$queue.Enqueue($child)}
            }
        }
    }
    return $result.ToArray()
}

# The CDP endpoint belongs to the whole owned host tree, not just the main
# window: a surviving WebView2 helper can keep port 9235 bound and make the next
# attempt look ready while it is still talking to the previous session.
function Wait-CdpPortRelease {
    param([int]$LocalPort,[int[]]$OwnedIds,[int]$TimeoutSeconds=10)
    $deadline=(Get-Date).AddSeconds($TimeoutSeconds)
    while(Test-PortListening -LocalPort $LocalPort){
        if((Get-Date) -ge $deadline){
            $owners=@(Get-NetTCPConnection -LocalPort $LocalPort -State Listen -ErrorAction SilentlyContinue | Select-Object -ExpandProperty OwningProcess -Unique)
            $ownedOwners=@($owners | Where-Object { $OwnedIds -contains [int]$_ })
            if($ownedOwners.Count -gt 0){
                foreach($ownerId in $ownedOwners){Stop-Process -Id ([int]$ownerId) -Force -ErrorAction SilentlyContinue}
                $deadline=(Get-Date).AddSeconds($TimeoutSeconds)
                continue
            }
            return "CDP port $LocalPort was not released after owned full preset host cleanup; remaining owners: $($owners -join ',')."
        }
        Start-Sleep -Milliseconds 100
    }
    return $null
}

# Stop the owned host, then retain its real exit code, redirected streams and
# any WebView2/Crashpad/WER dump. Start-Process -PassThru loses ExitCode when
# streams are redirected, so the host is started through the Process API.
function Stop-OwnedHost {
    param($Process,[int]$Block,[int]$Attempt,[string]$ProfileDir,[datetime]$StartedAt,[string]$StdoutPath,[string]$StderrPath,$StdoutTask,$StderrTask)
    if(!$Process){return $null}
    $hung=$null
    $ownedIds=@($Process.Id)+@(Get-DescendantProcessIds -RootId $Process.Id)
    if(!$Process.HasExited){
        $Process.CloseMainWindow() | Out-Null
        if(!$Process.WaitForExit(10000)){
            $hung="Owned full preset test host did not close: PID $($Process.Id)."
            & "$env:SystemRoot\System32\taskkill.exe" /PID $Process.Id /T /F | Out-Null
            if(!$Process.WaitForExit(5000)){$Process.Kill();$Process.WaitForExit(5000) | Out-Null}
        }
    }
    $Process.WaitForExit()
    $exitCode=$Process.ExitCode
    $exitHex='0x'+('{0:X8}' -f ($exitCode -band 0xFFFFFFFF))
    Set-Content -LiteralPath $StdoutPath -Value $StdoutTask.Result -Encoding UTF8 -NoNewline
    Set-Content -LiteralPath $StderrPath -Value $StderrTask.Result -Encoding UTF8 -NoNewline
    $dumps=@()
    foreach($source in @($ProfileDir,(Join-Path $env:LOCALAPPDATA 'CrashDumps'))){
        if(!$source -or !(Test-Path -LiteralPath $source)){continue}
        try{
            $candidates=Get-ChildItem -LiteralPath $source -Recurse -File -ErrorAction Stop | Where-Object {$_.Extension -in @('.dmp','.wer') -and $_.LastWriteTime -ge $StartedAt.AddMinutes(-1)}
        }catch{$candidates=@();$dumps+="scan failed: $source : $($_.Exception.Message)"}
        foreach($dump in $candidates){
            $dest=Join-Path $runRoot ("dump-attempt$Attempt-"+$dump.Name)
            try{
                Copy-Item -LiteralPath $dump.FullName -Destination $dest -Force -ErrorAction Stop
                $dumps+="$($dump.FullName) -> $dest"
            }catch{$dumps+="copy failed: $($dump.FullName) : $($_.Exception.Message)"}
        }
    }
    $portFailure=Wait-CdpPortRelease -LocalPort 9235 -OwnedIds $ownedIds
    $status=@(
        "block: $Block",
        "attempt: $Attempt",
        "host: $hostPath",
        "pid: $($Process.Id)",
        "hasExited: $($Process.HasExited)",
        "exitCode: $exitCode ($exitHex)",
        "stdout: $StdoutPath",
        "stderr: $StderrPath",
        "webviewProfile: $ProfileDir",
        "cdpPort: $(if($portFailure){$portFailure}else{'released'})",
        "crashDumps: $(if($dumps.Count){$dumps -join '; '}else{'none found'})",
        "hung: $(if($hung){$hung}else{'no'})"
    ) -join "`n"
    Set-Content -LiteralPath (Join-Path $runRoot "aion_mouse_host-$Block-attempt$Attempt.status.txt") -Value $status -Encoding UTF8
    if(!$hung -and $portFailure){$hung=$portFailure}
    return $hung
}

try{
    $env:AION_CLI_PYTHON=$python
    foreach($block in $Blocks){
        if($block -notin @(64,128)){throw 'Use 64/128 samples.'}
        $preview=$null;$profileDir=$null;$hostOutTask=$null;$hostErrTask=$null
        $hostStdout=$null;$hostStderr=$null;$startedAt=Get-Date
        $ready=$false
        # A WebView2 session whose DevTools endpoint never answers cannot be
        # recovered by waiting: retry the startup probe with a fresh profile.
        for($attempt=1;$attempt -le 3 -and !$ready;$attempt++){
            $tag="aion_mouse_host-$block-attempt$attempt"
            $hostStdout=Join-Path $runRoot "$tag.stdout.log"
            $hostStderr=Join-Path $runRoot "$tag.stderr.log"
            $startedAt=Get-Date
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS='--remote-debugging-address=127.0.0.1 --remote-debugging-port=9235 --disable-background-timer-throttling --disable-renderer-backgrounding'
            $env:AION_MOUSE_TEST_RUN=[guid]::NewGuid().ToString('N')
            $profileDir=Join-Path $repo "build/preset-mouse-profile-$block-$($env:AION_MOUSE_TEST_RUN)"
            $env:WEBVIEW2_USER_DATA_FOLDER=$profileDir
            $psi=New-Object System.Diagnostics.ProcessStartInfo
            $psi.FileName=$hostPath
            $psi.Arguments="$block"
            $psi.UseShellExecute=$false
            $psi.RedirectStandardOutput=$true
            $psi.RedirectStandardError=$true
            $psi.CreateNoWindow=$true
            $psi.WindowStyle=[System.Diagnostics.ProcessWindowStyle]::Hidden
            $preview=New-Object System.Diagnostics.Process
            $preview.StartInfo=$psi
            if(!$preview.Start()){throw 'Could not start aion_mouse_host.'}
            $hostOutTask=$preview.StandardOutput.ReadToEndAsync()
            $hostErrTask=$preview.StandardError.ReadToEndAsync()
            $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
            $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
            for($poll=0;$poll -lt 300 -and !$ready -and !$preview.HasExited;$poll++){
                try{
                    $targets=(Invoke-WebRequest -UseBasicParsing -TimeoutSec 2 'http://127.0.0.1:9235/json').Content | ConvertFrom-Json
                    $ready=!!($targets | Where-Object {$_.url -like '*juce.backend*'})
                }catch{}
                if(!$ready){Start-Sleep -Milliseconds 100}
            }
            if(!$ready){
                $hung=Stop-OwnedHost -Process $preview -Block $block -Attempt $attempt -ProfileDir $profileDir -StartedAt $startedAt -StdoutPath $hostStdout -StderrPath $hostStderr -StdoutTask $hostOutTask -StderrTask $hostErrTask
                $preview=$null
                if($hung){throw $hung}
                Write-Output "CDP endpoint not ready for block $block attempt $attempt; diagnostics in $runRoot."
            }
        }
        if(!$ready){throw "CDP endpoint did not become ready for block $block."}
        $activeAttempt=$attempt-1
        try{
            & node (Join-Path $repo 'tests/FullPresetUi.cjs') $block
            if($LASTEXITCODE -ne 0){throw "full preset UI failed at $block samples."}
        }finally{
            Remove-Item (Join-Path $repo "build/windows/Release/wav-export-$block/pause-audio") -Force -ErrorAction SilentlyContinue
            $hung=Stop-OwnedHost -Process $preview -Block $block -Attempt $activeAttempt -ProfileDir $profileDir -StartedAt $startedAt -StdoutPath $hostStdout -StderrPath $hostStderr -StdoutTask $hostOutTask -StderrTask $hostErrTask
            if($hung){throw $hung}
        }
    }
}finally{
    $env:WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS=$savedArguments
    $env:WEBVIEW2_USER_DATA_FOLDER=$savedProfile
    $env:AION_MOUSE_TEST_RUN=$savedTestRun
    $env:AION_CLI_PYTHON=$savedPython
}
