# Package only the already-built Windows Standalone. No build, installer or SDKs.
param([switch]$Alpha)
$ErrorActionPreference = 'Stop'
$repo = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $repo 'build/windows/AionLooper_artefacts/Release/Standalone/Aion-Looper.exe'
if (!(Test-Path -LiteralPath $exe)) { throw 'Build AionLooper_Standalone Release first.' }
$revision = (& git -C $repo rev-parse --short=12 HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw 'Cannot identify the source revision.' }
$version = (Get-Item -LiteralPath $exe).VersionInfo.ProductVersion
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Unexpected Standalone product version.' }
$dist = Join-Path $repo 'dist'
$stage = Join-Path $repo ('build/standalone-preview-' + [guid]::NewGuid().ToString('N'))
$app = New-Item -ItemType Directory -Path (Join-Path $stage 'Standalone') -Force
$notices = New-Item -ItemType Directory -Path (Join-Path $stage 'licenses') -Force
$docs = New-Item -ItemType Directory -Path (Join-Path $stage 'docs') -Force
$cli = New-Item -ItemType Directory -Path (Join-Path $stage 'tools') -Force
$source = New-Item -ItemType Directory -Path (Join-Path $stage 'source') -Force
Copy-Item -LiteralPath $exe -Destination $app.FullName
Copy-Item -LiteralPath (Join-Path $repo 'tools/aion.py') -Destination $cli.FullName
Copy-Item -LiteralPath (Join-Path $repo 'LICENSE') -Destination $stage
Copy-Item -LiteralPath (Join-Path $repo 'CREDITS.md') -Destination $stage
foreach ($name in @('BUILDING.md','PARITY.md','VALIDATION.md','LICENSING.md','CLI.md','EQ_MIGRATION.md','COMPRESSOR_MIGRATION.md','ARP_DELAY_MIGRATION.md','DRIVE.md','DELAY.md','MIGRATION_CURRENT.md','DEVELOPMENT_WORKFLOW.md','LOOP_TRACK_BUTTONS.md','REFERENCE_AUDIT.md')) {
    Copy-Item -LiteralPath (Join-Path $repo "docs/$name") -Destination $docs.FullName
}
# Use the same pinned dependency notices as CMake, including bundled ASIO headers.
$licenses = @{
    'third_party/audiofft/COPYING.txt' = 'AudioFFT-MIT.txt'
    'third_party/notices/AudioFFT-Ooura.txt' = 'AudioFFT-Ooura.txt'
    'third_party/notices/Signalsmith-Hilbert-0BSD.txt' = 'Signalsmith-Hilbert-0BSD.txt'
    'third_party/notices/WebAudio-Compressor-BSD.txt' = 'WebAudio-Compressor-BSD.txt'
    'third_party/notices/Chromium-BSD.txt' = 'Chromium-BSD.txt'
    'third_party/notices/WebAudio-Resampling-BSD.txt' = 'WebAudio-Resampling-BSD.txt'
    'third_party/notices/AMD-Compressor-Log10-BSD.txt' = 'AMD-Compressor-Log10-BSD.txt'
    'resources/ui/LICENSE' = 'Ascii-Looper-GPL-2.0.txt'
    '.deps/JUCE/LICENSE.md' = 'JUCE-LICENSE.md'
    '.deps/clap-juce-extensions/LICENSE.md' = 'CLAP-extension-LICENSE.txt'
    '.deps/clap-juce-extensions/clap-libs/clap/LICENSE' = 'CLAP-SDK-LICENSE.txt'
    '.deps/clap-juce-extensions/clap-libs/clap-helpers/LICENSE' = 'CLAP-helpers-LICENSE.txt'
    '.deps/JUCE/modules/juce_audio_processors_headless/format_types/VST3_SDK/LICENSE.txt' = 'VST3-SDK-LICENSE.txt'
    '.deps/JUCE/modules/juce_audio_devices/native/asio/LICENSE.txt' = 'ASIO-headers-LICENSE.txt'
    '.deps/nuget/Microsoft.Web.WebView2.1.0.3485.44/LICENSE.txt' = 'WebView2-LICENSE.txt'
    '.deps/nuget/Microsoft.Web.WebView2.1.0.3485.44/NOTICE.txt' = 'WebView2-NOTICE.txt'
}
foreach ($entry in $licenses.GetEnumerator()) {
    Copy-Item -LiteralPath (Join-Path $repo $entry.Key) -Destination (Join-Path $notices.FullName $entry.Value)
}
$changes = (& git -C $repo diff --name-only HEAD) -join ', '
if ($changes) { throw 'Commit tracked changes before packaging a reproducible source snapshot.' }
$sourceArchive = Join-Path $source.FullName "Aion-Looper-$revision-source.zip"
& git -C $repo archive --format=zip "--output=$sourceArchive" HEAD
if ($LASTEXITCODE -ne 0) { throw 'Cannot archive the committed source snapshot.' }
$hash = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash
$channel = if ($Alpha) { 'alpha' } else { 'test preview' }
@"
Aion-Looper $version - Windows x64 Standalone $channel
Source commit: $revision
Tracked local overrides: $changes
Executable SHA256: $hash

Extract the entire ZIP, then open Standalone/Aion-Looper.exe.
The Microsoft Evergreen WebView2 Runtime must be installed on the test PC.
The Microsoft Visual C++ 2015-2022 x64 Redistributable is also required.
Start with MASTER at zero for MIDI/control checks. Existing app settings apply.
Defaults: MIDI notes 46 OD, 47 SUB, 48 SUS. Every positive mode NoteOn toggles;
NoteOff is not required for these three mode keys. Loop keys retain hold behavior.
See docs/VALIDATION.md and docs/PARITY.md for tested scope and remaining migration.
The current native preview includes loop controls and connected EQ, compressor,
Arp, distortion/overdrive/fuzz and Delay effects. Delay includes GUI/CLI controls,
Feedback and exact 1-10 repeats, presets, settings persistence and coordinated
restore. Focused repeat selectors follow accepted native/CLI changes.
Unported effects, including B / convolution reverb, remain unavailable.
See docs/PARITY.md for the exact development feature scope and validation limits.
Effect slider CC Learn follows the selected loop tab; Shift-right-click clears,
Escape cancels. The MIDI setup offers any-channel or channel-specific Learn for
overlapping controls from multiple inputs; physical controller-pair validation
remains pending. Full application parity and release acceptance remain pending.
With the app running, use Python 3.8+: python tools/aion.py instances
Then: python tools/aion.py status (see docs/CLI.md for effect and loop commands).
Python is required only for the optional CLI, not to run the app.
The source/ ZIP contains this exact committed project snapshot; pinned dependency
source locations and build commands are in CMakeLists.txt and docs/BUILDING.md.
This is a development test preview, not a release-ready distribution. See
docs/LICENSING.md for outstanding original-asset permissions and release checks.
Other platforms, drivers and plugin hosts require their separate validation.
"@ | Set-Content -LiteralPath (Join-Path $stage 'TEST-BUILD.txt') -Encoding utf8
New-Item -ItemType Directory -Path $dist -Force | Out-Null
$suffix = if ($Alpha) { '-alpha' } else { '' }
$archive = Join-Path $dist "Aion-Looper-$version-$revision-win64-Standalone$suffix.zip"
Compress-Archive -Path (Join-Path $stage '*') -DestinationPath $archive -Force
Get-FileHash -LiteralPath $archive -Algorithm SHA256 | Format-List
Write-Output $archive
