#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-only
"""Package an explicitly built Standalone from a clean committed checkout.

The embedded corresponding-source archive is the exact tracked tree of HEAD
minus the owner-approved non-build omissions (internal prompt documents and
agent handoff history). Every other tracked file, including its blob identity
and executable bit, is retained and verified before the archive is written.
"""
import argparse
import fnmatch
import hashlib
import io
import json
import subprocess
import tarfile
import time
import zipfile
from pathlib import Path

# Owner-approved source-export policy (build/agent-automation/native-drone-preview/
# source-export-policy.approved.json). These are documentation/handoff files only;
# build inputs, resources, dependency pins, licences and notices stay included.
SOURCE_OMISSION_PATTERNS = ("docs/DEEPSEEK_*", "deepchat.txt", "deepchatlog.txt")
BUILD_INPUT_PATHS = ("CMakeLists.txt", "CMakePresets.json", "cmake", "tools",
                     "resources", ".github")
# This tool names the omitted files in its own policy. That policy text is not a
# build dependency, so it must not make the next commit unpackageable, which
# would trap every repackage one commit behind HEAD. Other tools stay scanned.
PACKAGING_TOOL = "tools/PackagePreview.py"
FILE_MODES = {"100644": 0o644, "100755": 0o755}


def source_omitted(name):
    return any(fnmatch.fnmatchcase(name, pattern) for pattern in SOURCE_OMISSION_PATTERNS)


def git_blob_id(data):
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def tracked_files(root):
    """Return {repository-relative path: (mode, blob sha1)} for HEAD."""
    raw = subprocess.check_output(["git", "-C", str(root), "ls-tree", "-r", "-z",
                                   "--full-tree", "HEAD"])
    entries = {}
    for record in raw.split(b"\0"):
        if not record:
            continue
        metadata, name = record.split(b"\t", 1)
        mode, kind, digest = metadata.split(b" ")
        if kind != b"blob":
            raise SystemExit("Release source has a non-file tree entry: "
                             + name.decode("utf-8", "replace"))
        mode = mode.decode("ascii")
        if mode not in FILE_MODES:
            raise SystemExit("Release source has an unsupported file mode: "
                             f"{mode} {name.decode('utf-8', 'replace')}")
        entries[name.decode("utf-8")] = (FILE_MODES[mode], digest.decode("ascii"))
    return entries


def check_omissions(root, omitted):
    """Refuse any omission outside the approved policy or referenced by a build input."""
    for name in omitted:
        approved = (name in ("deepchat.txt", "deepchatlog.txt")
                    or (name.startswith("docs/DEEPSEEK_") and name.endswith((".txt", ".md"))))
        if not approved:
            raise SystemExit("Refusing to omit unexpected source: " + name)
        result = subprocess.run(
            ["git", "-C", str(root), "grep", "-q", "-F", "--", name, "HEAD", "--",
             *BUILD_INPUT_PATHS, ":(exclude)" + PACKAGING_TOOL], capture_output=True)
        if result.returncode == 0:
            raise SystemExit("Refusing to omit a file referenced by build inputs: " + name)
        if result.returncode != 1:
            raise SystemExit("Cannot check build references for " + name)


def read_blobs(root, digests):
    """Read exact HEAD blob bytes (no checkout/eol conversion) and verify each sha1."""
    process = subprocess.Popen(["git", "-C", str(root), "cat-file", "--batch"],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    request = b"".join(digest.encode("ascii") + b"\n" for digest in digests)
    output, _ = process.communicate(request)
    if process.returncode:
        raise SystemExit("git cat-file failed while reading the release source")
    blobs = {}
    position = 0
    for digest in digests:
        end = output.find(b"\n", position)
        if end < 0:
            raise SystemExit("git cat-file returned a truncated header")
        header = output[position:end].split(b" ")
        if len(header) != 3 or header[1] != b"blob":
            raise SystemExit("git cat-file did not return a blob for " + digest)
        size = int(header[2])
        start = end + 1
        data = output[start:start + size]
        if len(data) != size:
            raise SystemExit("git cat-file returned truncated content for " + digest)
        if git_blob_id(data) != digest:
            raise SystemExit("git cat-file content differs from its blob id: " + digest)
        blobs[digest] = data
        position = start + size + 1
    return blobs


def build_source_archive(root):
    """Return (archive bytes, omitted paths) for HEAD minus the approved omissions."""
    root = Path(root).resolve()
    expected = tracked_files(root)
    omitted = sorted(name for name in expected if source_omitted(name))
    check_omissions(root, omitted)
    blobs = read_blobs(root, sorted({digest for _, digest in expected.values()}))
    entries = {name: blobs[digest] for name, (_, digest) in expected.items()}
    commit_time = int(subprocess.check_output(
        ["git", "-C", str(root), "show", "-s", "--format=%ct", "HEAD"]))
    date_time = time.gmtime(max(commit_time, 315532800))[:6]
    output = io.BytesIO()
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as archive:
        for name in sorted(expected):
            if source_omitted(name):
                continue
            info = zipfile.ZipInfo(name, date_time=date_time)
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = expected[name][0] << 16
            archive.writestr(info, entries[name])
    return output.getvalue(), omitted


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
    source_archive, omitted = build_source_archive(root)
    files = {f"Standalone/{args.binary.name}": args.binary.read_bytes(),
             "LICENSE": (root / "LICENSE").read_bytes(),
             "CREDITS.md": (root / "CREDITS.md").read_bytes(),
             "README.md": (root / "README.md").read_bytes(),
             f"source/Aion-Looper-{commit[:12]}-source.zip": source_archive,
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
        "version": version, "channel": "preview",
        "sourceOmissions": omitted,
        "files": {path: hashlib.sha256(data).hexdigest()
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
