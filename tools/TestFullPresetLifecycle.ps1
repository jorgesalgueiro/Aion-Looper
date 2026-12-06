# SPDX-License-Identifier: AGPL-3.0-only
param([int[]] $Blocks = @(64,128), [string] $PythonPath = '')
$ErrorActionPreference='Stop'
$saved=$env:AION_FULL_PRESET_LIFECYCLE
try {
    $env:AION_FULL_PRESET_LIFECYCLE='1'
    & (Join-Path $PSScriptRoot 'TestFullPresetInsertion.ps1') -Blocks $Blocks -PythonPath $PythonPath
} finally { $env:AION_FULL_PRESET_LIFECYCLE=$saved }
