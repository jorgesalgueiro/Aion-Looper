#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Package an explicitly built Standalone from a clean committed checkout."""
import argparse
import hashlib
import io
import json
from pathlib import Path
import subprocess
import tarfile
import zipfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--binary", type=Path, required=True)
    parser.add_argument("--platform", choices=("win64", "linux-x64"), required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    root = args.source.resolve()

    def git(*command):
        return subprocess.check_output(["git", "-C", str(root), *command])

    if git("status", "--porcelain", "--untracked-files=no").strip():
        raise SystemExit("Release source must have no tracked modifications")
    commit = git("rev-parse", "HEAD").decode().strip()
    version = "0.4.3"
    name = f"Aion-Looper-{version}-{commit[:12]}-{args.platform}-Standalone-preview"
    files = {f"Standalone/{args.binary.name}": args.binary.read_bytes(),
             "LICENSE": (root / "LICENSE").read_bytes(),
             "CREDITS.md": (root / "CREDITS.md").read_bytes(),
             "README.md": (root / "README.md").read_bytes(),
             f"source/Aion-Looper-{commit[:12]}-source.zip": git("archive", "--format=zip", "HEAD"),
             "tools/aion.py": (root / "tools/aion.py").read_bytes()}
    files["examples/stereo-lowpass.afx"] = (root / "resources/native/stereo-lowpass.afx").read_bytes()
    for doc in ("BUILDING", "PARITY", "VALIDATION", "LICENSING", "CLI", "AFX_IMPORT",
                "DEVELOPMENT_WORKFLOW", "MIGRATION_CURRENT", "REFERENCE_AUDIT",
                "FULL_PRESETS", "COMPRESSOR_MIGRATION"):
        files[f"docs/{doc}.md"] = (root / f"docs/{doc}.md").read_bytes()
    notices = {
        "resources/ui/LICENSE": "Ascii-Looper-GPL-2.0.txt",
        "third_party/audiofft/COPYING.txt": "AudioFFT-MIT.txt",
        ".deps/JUCE/LICENSE.md": "JUCE-LICENSE.md",
    }
    for notice in ("AudioFFT-Ooura", "Signalsmith-Hilbert-0BSD", "WebAudio-Compressor-BSD",
                   "Chromium-BSD", "WebAudio-Resampling-BSD", "AMD-Compressor-Log10-BSD"):
        notices[f"third_party/notices/{notice}.txt"] = f"{notice}.txt"
    if args.platform == "win64":
        notices[".deps/JUCE/modules/juce_audio_devices/native/asio/LICENSE.txt"] = "ASIO-headers-LICENSE.txt"
        for notice in ("LICENSE", "NOTICE"):
            notices[f".deps/nuget/Microsoft.Web.WebView2.1.0.3485.44/{notice}.txt"] = f"WebView2-{notice}.txt"
    for source, destination in notices.items():
        files[f"licenses/{destination}"] = (root / source).read_bytes()
    files["PREVIEW.txt"] = (f"Aion-Looper {version} Standalone development preview\nSource: {commit}\n\n"
        "Extract the entire archive and open the Standalone application.\n"
        "Windows requires Evergreen WebView2 and the VC++ 2015-2022 x64 runtime.\n"
        "Linux requires the system libraries listed by ldd, including GTK3, WebKitGTK 4.1 and ALSA.\n"
        "Start with MASTER at zero. Python 3.8+ is needed only for tools/aion.py.\n"
        "AFX stereo gain/pan and low-pass support file import, generated controls and native scheduling\n"
        "through the shared GUI/CLI request path. Arbitrary legacy worklets are not supported.\n"
        "Includes factory full-preset controls, Style: Dub validation and smooth bank STOP tails.\n"
        "The low-pass example in examples/ uses the compiled native backend; legacy worklets stay unsupported.\n"
        "The three Machine presets remain unavailable; Harmony remains deferred.\n"
        "Musical quality takes priority over exact Ascii-Looper PCM fidelity.\n"
        "Includes the WebView reply/DOM responsiveness and snapshot allocation fixes.\n"
        "Hardware, listening and full application parity remain separate acceptance work.\n"
        "This is a prerelease, not a production-readiness or asset-rights clearance claim.\n"
        "See docs/LICENSING.md, docs/VALIDATION.md and the published release notes.\n"
        "Corresponding project source is included under source/; pinned dependency source\n"
        "locations and build commands are in that source and docs/BUILDING.md.\n").encode()
    files["MANIFEST.json"] = json.dumps({"commit": commit, "platform": args.platform,
        "version": version, "channel": "preview", "files": {path: hashlib.sha256(data).hexdigest()
        for path, data in sorted(files.items())}}, indent=2).encode()
    args.output.mkdir(parents=True, exist_ok=True)
    extension = ".zip" if args.platform == "win64" else ".tar.gz"
    destination = args.output / (name + extension)
    if destination.exists():
        raise SystemExit(f"Refusing to overwrite {destination}")
    if args.platform == "win64":
        with zipfile.ZipFile(destination, "w", zipfile.ZIP_DEFLATED) as archive:
            for path, data in sorted(files.items()):
                archive.writestr(f"{name}/{path}", data)
    else:
        with tarfile.open(destination, "w:gz") as archive:
            for path, data in sorted(files.items()):
                info = tarfile.TarInfo(f"{name}/{path}")
                info.size = len(data)
                info.mode = 0o755 if path.startswith("Standalone/") else 0o644
                archive.addfile(info, io.BytesIO(data))
    digest = hashlib.sha256(destination.read_bytes()).hexdigest()
    Path(str(destination) + ".sha256").write_text(f"{digest}  {destination.name}\n", encoding="utf-8")
    print(destination)
    print(digest)


if __name__ == "__main__":
    main()
