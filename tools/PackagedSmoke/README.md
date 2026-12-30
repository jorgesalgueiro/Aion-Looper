# Packaged Standalone smoke tooling

Reusable, isolated smoke harnesses for extracted Windows and Linux preview
packages. These tools do not build packages and never reuse release evidence;
pass the freshly extracted package root and a new evidence directory.

## Windows (visible WebView2 + external CLI)

```powershell
powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass `
  -File tools/PackagedSmoke/TestWindowsSmoke.ps1 `
  -ExePath <extracted>/Standalone/Aion-Looper.exe `
  -CliPath <extracted>/tools/aion.py `
  -BlockSize 64 `
  -CliPython <python.exe> `
  -NodeExe <node.exe>
```

Run once for `-BlockSize 64` and once for `-BlockSize 128` in fresh isolated
settings/profiles. The wrapper backs up the user's `Aion-Looper.settings`,
requests the block size, restores the file afterwards, and fails unless the
negotiated `audioDeviceBufferSize` saved by the app equals the request.

`windows-smoke.cjs` covers the real WebView2 UI and shared CLI: 20 loop cards,
no product AudioContext, project name/save/inspect, Inputs & Plugins workspace,
MASTER REC control, fresh-default drone first-click Q/C order/links/panel plus
explicit-empty/custom orders, drone controls/audio, sampler load/pad/play/stop
and FX/Reverse, loop + tracker playback audio, REAPER project/media export,
LIVE cards/mixer controls and audio. It never types or pre-materializes the
drone chain order before the first click.

## Linux (WSLg/X11 real input + packaged CLI)

Run inside WSL/Ubuntu with the WSLg display (`DISPLAY` available), libX11,
libXtst, ImageMagick `import`, GTK3 and WebKitGTK 4.1:

```sh
python3 /mnt/d/Jorge/Documents/Codex/Aion-Looper/tools/PackagedSmoke/linux_smoke.py \
  --package-root /mnt/d/Jorge/Documents/Codex/Aion-Looper/build/release-<sha>-source/release/packaged-linux/<extracted-root> \
  --block-size 64 \
  --output-dir /mnt/d/Jorge/Documents/Codex/Aion-Looper/build/release-<sha>-source/release/evidence/linux-packaged-smoke-64
```

Run separately with `--block-size 128`. The script starts the actual packaged
binary with an isolated `HOME`/config/CLI mailbox, writes a request for the
64/128-sample ALSA device buffer, requires the WSLg/X11 window, and uses real
XTest pointer clicks to open the DRONE tab and toggle/restore the fresh-default
Q checkbox without typing chain order. It asserts the native order remains
`QCATFODBVKZG`, captures before/after screenshots, then checks actual packaged
audio for drone, sampler and loop/tracker, project state save/inspect and a
REAPER `.rpp` plus media WAV export through the shared CLI. It closes the app
gracefully and requires the saved negotiated `audioDeviceBufferSize` to equal
the request. Screenshots, app log, and JSON summary are written to
`--output-dir`; any missing display/library capability fails explicitly.

Explicitly outside both harnesses: physical audio/MIDI hardware, human
listening/musical-quality certification, OS save-dialog button interaction, and
third-party plugin/DAW workflows. The release producer must retain its own scan,
checksum and independent review gates.
