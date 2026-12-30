#!/usr/bin/env python3
"""Reproducible packaged Linux Standalone interaction smoke under WSLg/X11.

Runs the actual extracted packaged binary with an isolated HOME/config/CLI
mailbox, requests a 64/128-sample ALSA device buffer (verified from the
negotiated setting saved on graceful exit), drives real X11 input against the
visible window, and checks native drone first-click state, audio, project
state save/inspect and REAPER project/media export through the shared CLI.

Requires Python 3 with ctypes libX11/libXtst/libXmu? no: libX11 and libXtst,
ImageMagick `import` (screenshots), WSLg or another usable DISPLAY, GTK3 and
WebKitGTK 4.1. Missing capabilities fail honestly; nothing is silently skipped.
"""
import argparse
import ctypes
import ctypes.util
import json
import math
import os
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import wave
import xml.etree.ElementTree as ET
from pathlib import Path

DEFAULT_DRONE_ORDER = "QCATFODBVKZG"


class SmokeFailure(Exception):
    pass


def log(message):
    print(message, flush=True)


def check(condition, message):
    if not condition:
        raise SmokeFailure(message)


class X11:
    def __init__(self):
        x11_name = ctypes.util.find_library("X11")
        xtst_name = ctypes.util.find_library("Xtst")
        check(x11_name, "Linux packaged smoke needs libX11")
        check(xtst_name, "Linux packaged smoke needs libXtst for real XTest input")
        self.x11 = ctypes.CDLL(x11_name)
        self.xtst = ctypes.CDLL(xtst_name)
        self.display_p = ctypes.c_void_p
        self.window = ctypes.c_ulong
        self.x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        self.x11.XOpenDisplay.restype = self.display_p
        self.x11.XDefaultRootWindow.argtypes = [self.display_p]
        self.x11.XDefaultRootWindow.restype = self.window
        self.x11.XQueryTree.argtypes = [
            self.display_p, self.window,
            ctypes.POINTER(self.window), ctypes.POINTER(self.window),
            ctypes.POINTER(ctypes.POINTER(self.window)), ctypes.POINTER(ctypes.c_uint)]
        self.x11.XQueryTree.restype = ctypes.c_int
        self.x11.XFetchName.argtypes = [self.display_p, self.window, ctypes.POINTER(ctypes.c_char_p)]
        self.x11.XFetchName.restype = ctypes.c_int
        self.x11.XFree.argtypes = [ctypes.c_void_p]
        self.x11.XFree.restype = ctypes.c_int
        self.x11.XGetGeometry.argtypes = [
            self.display_p, self.window, ctypes.POINTER(self.window),
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint),
            ctypes.POINTER(ctypes.c_uint), ctypes.POINTER(ctypes.c_uint)]
        self.x11.XGetGeometry.restype = ctypes.c_int
        self.x11.XTranslateCoordinates.argtypes = [
            self.display_p, self.window, self.window, ctypes.c_int, ctypes.c_int,
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int), ctypes.POINTER(self.window)]
        self.x11.XTranslateCoordinates.restype = ctypes.c_int
        self.x11.XSync.argtypes = [self.display_p, ctypes.c_int]
        self.x11.XSync.restype = ctypes.c_int
        self.x11.XFlush.argtypes = [self.display_p]
        self.x11.XFlush.restype = ctypes.c_int
        self.x11.XQueryPointer.argtypes = [
            self.display_p, self.window, ctypes.POINTER(self.window), ctypes.POINTER(self.window),
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_uint)]
        self.x11.XQueryPointer.restype = ctypes.c_int
        self.x11.XInternAtom.argtypes = [self.display_p, ctypes.c_char_p, ctypes.c_int]
        self.x11.XInternAtom.restype = ctypes.c_ulong
        self.x11.XSendEvent.argtypes = [self.display_p, self.window, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
        self.x11.XSendEvent.restype = ctypes.c_int
        self.x11.XCloseDisplay.argtypes = [self.display_p]
        self.x11.XCloseDisplay.restype = ctypes.c_int
        self.xtst.XTestFakeMotionEvent.argtypes = [self.display_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
        self.xtst.XTestFakeMotionEvent.restype = ctypes.c_int
        self.xtst.XTestFakeButtonEvent.argtypes = [self.display_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        self.xtst.XTestFakeButtonEvent.restype = ctypes.c_int
        self.display = self.x11.XOpenDisplay(None)
        check(self.display, "No usable X display (DISPLAY is unset or unreachable; WSLg/X11 required)")
        self.root = self.x11.XDefaultRootWindow(self.display)

    def close(self):
        if self.display:
            self.x11.XCloseDisplay(self.display)
            self.display = None

    def _name(self, window):
        name = ctypes.c_char_p()
        if not self.x11.XFetchName(self.display, window, ctypes.byref(name)) or not name.value:
            return ""
        try:
            return name.value.decode("utf-8", "replace")
        except Exception:
            return ""
        finally:
            self.x11.XFree(name)

    def _geometry(self, window):
        root = self.window()
        x = ctypes.c_int()
        y = ctypes.c_int()
        width = ctypes.c_uint()
        height = ctypes.c_uint()
        border = ctypes.c_uint()
        depth = ctypes.c_uint()
        if not self.x11.XGetGeometry(self.display, window, ctypes.byref(root), ctypes.byref(x), ctypes.byref(y),
                                     ctypes.byref(width), ctypes.byref(height), ctypes.byref(border), ctypes.byref(depth)):
            return None
        return width.value, height.value

    def named_windows(self):
        result = []
        def walk(window):
            name = self._name(window)
            if name:
                geometry = self._geometry(window)
                if geometry:
                    result.append((window, name, geometry[0], geometry[1]))
            root = self.window()
            parent = self.window()
            children = ctypes.POINTER(self.window)()
            count = ctypes.c_uint()
            if self.x11.XQueryTree(self.display, window, ctypes.byref(root), ctypes.byref(parent),
                                   ctypes.byref(children), ctypes.byref(count)):
                try:
                    for index in range(count.value):
                        walk(children[index])
                finally:
                    if children:
                        self.x11.XFree(children)
        walk(self.root)
        return result

    def find_client(self):
        matches = [(w, wd, ht) for w, name, wd, ht in self.named_windows() if "Aion-Looper" in name]
        # The WebKit/JUCE client content window is the 1200x800 inner window.
        clients = [(w, wd, ht) for w, wd, ht in matches if wd == 1200 and ht == 800]
        if not clients:
            raise SmokeFailure("Packaged Aion-Looper 1200x800 client window not found; windows=" + repr(matches))
        window = clients[0][0]
        dx = ctypes.c_int()
        dy = ctypes.c_int()
        child = self.window()
        self.x11.XTranslateCoordinates(self.display, window, self.root, 0, 0,
                                       ctypes.byref(dx), ctypes.byref(dy), ctypes.byref(child))
        return hex(window), dx.value, dy.value

    def pointer(self):
        root_return = self.window()
        child_return = self.window()
        root_x = ctypes.c_int()
        root_y = ctypes.c_int()
        win_x = ctypes.c_int()
        win_y = ctypes.c_int()
        mask = ctypes.c_uint()
        self.x11.XQueryPointer(self.display, self.root, ctypes.byref(root_return), ctypes.byref(child_return),
                               ctypes.byref(root_x), ctypes.byref(root_y), ctypes.byref(win_x),
                               ctypes.byref(win_y), ctypes.byref(mask))
        return root_x.value, root_y.value

    def _move(self, ax, ay, x, y):
        target_x = ax + int(x)
        target_y = ay + int(y)
        for _ in range(8):
            self.xtst.XTestFakeMotionEvent(self.display, -1, target_x, target_y, 0)
            self.x11.XSync(self.display, 0)
            time.sleep(0.06)
            actual_x, actual_y = self.pointer()
            if abs(actual_x - target_x) <= 1 and abs(actual_y - target_y) <= 1:
                return
        raise SmokeFailure(f"XTest pointer did not reach ({target_x},{target_y}); pointer={self.pointer()}")

    def click(self, ax, ay, x, y):
        self._move(ax, ay, x, y)
        self.xtst.XTestFakeButtonEvent(self.display, 1, 1, 0)
        self.x11.XSync(self.display, 0)
        time.sleep(0.12)
        self.xtst.XTestFakeButtonEvent(self.display, 1, 0, 0)
        self.x11.XSync(self.display, 0)
        time.sleep(0.35)

    def wheel(self, ax, ay, x, y, notches):
        self._move(ax, ay, x, y)
        button = 5 if notches > 0 else 4
        for _ in range(abs(notches)):
            self.xtst.XTestFakeButtonEvent(self.display, button, 1, 0)
            self.x11.XSync(self.display, 0)
            time.sleep(0.012)
            self.xtst.XTestFakeButtonEvent(self.display, button, 0, 0)
            self.x11.XSync(self.display, 0)
            time.sleep(0.012)

    def close_windows(self):
        wm_protocols = self.x11.XInternAtom(self.display, b"WM_PROTOCOLS", 0)
        wm_delete = self.x11.XInternAtom(self.display, b"WM_DELETE_WINDOW", 0)

        class ClientMessage(ctypes.Structure):
            _fields_ = [
                ("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("send_event", ctypes.c_int),
                ("display", ctypes.c_void_p), ("window", ctypes.c_ulong),
                ("message_type", ctypes.c_ulong), ("format", ctypes.c_int), ("data", ctypes.c_long * 5)]

        class Event(ctypes.Union):
            _fields_ = [("type", ctypes.c_int), ("xclient", ClientMessage), ("pad", ctypes.c_long * 24)]

        for window, name, width, height in self.named_windows():
            if "Aion-Looper" not in name or width < 100 or height < 100:
                continue
            event = Event()
            event.xclient.type = 33
            event.xclient.window = window
            event.xclient.message_type = wm_protocols
            event.xclient.format = 32
            event.xclient.data[0] = wm_delete
            event.xclient.data[1] = 0
            self.x11.XSendEvent(self.display, window, 0, 0, ctypes.byref(event))
        self.x11.XSync(self.display, 0)


class Runner:
    def __init__(self, package_root, block_size, output_dir):
        self.package = Path(package_root).resolve()
        self.block_size = block_size
        self.output_dir = Path(output_dir).resolve()
        self.tmp = Path(tempfile.mkdtemp(prefix="aion-linux-smoke-"))
        self.home = self.tmp / "home"
        self.cli_root = self.tmp / "cli"
        self.fixtures = self.tmp / "fixtures"
        for directory in (self.home / ".config", self.cli_root, self.fixtures, self.output_dir):
            directory.mkdir(parents=True, exist_ok=True)
        self.settings_path = self.home / ".config" / "Aion-Looper.settings"
        self.binary = self.package / "Standalone" / "Aion-Looper"
        self.cli_script = self.package / "tools" / "aion.py"
        self.process = None
        self.log_path = self.output_dir / f"linux-smoke-{block_size}-app.log"
        self.log_handle = None
        self.x11 = None
        self.window = None
        self.ax = 0
        self.ay = 0
        self.summary = {"platform": "linux-x64", "blockSize": block_size, "packageRoot": str(self.package),
                        "binary": str(self.binary), "checks": {}}

    def environment(self):
        env = dict(os.environ)
        env["HOME"] = str(self.home)
        env["XDG_CONFIG_HOME"] = str(self.home / ".config")
        env["XDG_DATA_HOME"] = str(self.tmp / "data")
        env["XDG_CACHE_HOME"] = str(self.tmp / "cache")
        env["AION_CLI_DIR"] = str(self.cli_root)
        return env

    def write_fixtures(self):
        def write_wav(path, freq_left, freq_right, rate=48000, frames=24000, amplitude=0.4):
            with wave.open(str(path), "wb") as wav:
                wav.setnchannels(2)
                wav.setsampwidth(2)
                wav.setframerate(rate)
                data = bytearray()
                for i in range(frames):
                    left = int(max(-1.0, min(1.0, math.sin(2 * math.pi * freq_left * i / rate) * amplitude)) * 32767)
                    right = int(max(-1.0, min(1.0, math.sin(2 * math.pi * freq_right * i / rate) * amplitude)) * 32767)
                    data.extend(struct.pack("<hh", left, right))
                wav.writeframes(data)
        self.sampler_wav = self.fixtures / "sampler.wav"
        self.loop_wav = self.fixtures / "loop.wav"
        write_wav(self.sampler_wav, 440, 660)
        write_wav(self.loop_wav, 330, 550)

    def write_settings(self):
        text = f'''<?xml version="1.0" encoding="UTF-8"?>
<PROPERTIES>
  <VALUE name="audioSetup">
    <DEVICESETUP deviceType="ALSA" audioOutputDeviceName="default" audioInputDeviceName="" audioDeviceRate="44100.0" audioDeviceBufferSize="{self.block_size}">
    </DEVICESETUP>
  </VALUE>
  <VALUE name="shouldMuteInput" val="1"/>
</PROPERTIES>
'''
        self.settings_path.write_text(text, encoding="utf-8")

    def cli(self, *args, timeout=30):
        command = [sys.executable, str(self.cli_script), "--root", str(self.cli_root), *map(str, args)]
        result = subprocess.run(command, capture_output=True, text=True, timeout=timeout, env=self.environment())
        if result.returncode != 0:
            raise SmokeFailure(f"CLI {' '.join(map(str, args))} exited {result.returncode}: {result.stderr[:800]} {result.stdout[:800]}")
        try:
            return json.loads(result.stdout)
        except Exception as error:
            raise SmokeFailure(f"CLI {' '.join(map(str, args))} returned non-JSON: {result.stdout[:800]} {error}")

    def cli_ok(self, *args, timeout=30):
        result = self.cli(*args, timeout=timeout)
        check(isinstance(result, dict) and result.get("ok"), f"CLI {' '.join(map(str, args))} rejected: {json.dumps(result)[:1200]}")
        return result

    def status(self):
        return self.cli_ok("status")

    def wait_for(self, what, read, match, timeout=12.0, interval=0.1):
        deadline = time.monotonic() + timeout
        last = None
        while time.monotonic() < deadline:
            try:
                last = read()
                if match(last):
                    return last
            except Exception as error:
                last = repr(error)
            time.sleep(interval)
        raise SmokeFailure(f"Timed out waiting for {what}; last={str(last)[:1000]}")

    def screenshot(self, name):
        path = self.output_dir / name
        result = subprocess.run(["import", "-window", self.window, str(path)],
                                capture_output=True, text=True, timeout=30)
        if result.returncode != 0 or not path.is_file() or path.stat().st_size < 1000:
            raise SmokeFailure(f"ImageMagick import screenshot failed for {name}: {result.stderr[:400]}")
        return path

    def start(self):
        check(self.binary.is_file() and os.access(self.binary, os.X_OK), f"Packaged Linux binary missing/not executable: {self.binary}")
        check(self.cli_script.is_file(), f"Packaged CLI missing: {self.cli_script}")
        existing = subprocess.run(["pgrep", "-x", "Aion-Looper"], capture_output=True, text=True)
        check(existing.returncode != 0 or not existing.stdout.strip(),
              "Another Aion-Looper process is running; refusing to share its audio device/settings")
        shutil.which("import") or (_ for _ in ()).throw(SmokeFailure("ImageMagick `import` is required for Linux UI snapshots"))
        self.write_settings()
        self.write_fixtures()
        self.x11 = X11()
        self.log_handle = open(self.log_path, "wb")
        self.process = subprocess.Popen([str(self.binary)], cwd=str(self.tmp), env=self.environment(),
                                        stdout=self.log_handle, stderr=subprocess.STDOUT, start_new_session=True)
        # Wait for the packaged app's own CLI mailbox and visible WebView window.
        def instances():
            result = self.cli("instances", timeout=8)
            return result if isinstance(result, list) else []
        self.wait_for("packaged CLI endpoint", instances, lambda value: len(value) == 1, timeout=30.0, interval=0.2)
        def window():
            self.window, self.ax, self.ay = self.x11.find_client()
            return self.window
        self.wait_for("visible Aion-Looper window", window, lambda value: bool(value), timeout=30.0, interval=0.2)
        state = self.wait_for("audioReady snapshot", self.status, lambda s: bool(s.get("audioReady")) and int(s.get("generation", 0)) > 0, timeout=30.0, interval=0.2)
        log(f"Linux packaged smoke: window={self.window} origin=({self.ax},{self.ay}) block={self.block_size} "
            f"sampleRate={state.get('sampleRate')} generation={state.get('generation')}")
        time.sleep(3.0)  # allow WebView first render/poll cycle after audioReady
        self.summary["sampleRate"] = state.get("sampleRate")
        self.summary["generation"] = state.get("generation")

    def measure_peak(self, what, timeout=8.0):
        deadline = time.monotonic() + timeout
        peak = 0.0
        while time.monotonic() < deadline:
            state = self.status()
            peak = max(peak, float(state.get("masterPeak") or 0.0))
            if peak > 1e-4:
                return peak
            time.sleep(0.05)
        raise SmokeFailure(f"{what} produced no nonzero master audio (peak {peak})")

    def run_checks(self):
        # UI: real X11 clicks against the packaged WebView. The WSLg window client
        # is 1200x800; after scrolling to the pinned main tabs, DRONE SYNTH is at
        # client (350,272). Then scroll to the first drone card's FX row and click
        # the Q checkbox at (43,757) without typing or materializing chain order.
        self.window, self.ax, self.ay = self.x11.find_client()
        self.x11.wheel(self.ax, self.ay, 30, 400, 20)
        time.sleep(0.25)
        self.x11.wheel(self.ax, self.ay, 30, 400, 20)
        time.sleep(0.25)
        self.x11.wheel(self.ax, self.ay, 30, 400, 20)
        time.sleep(0.25)
        self.x11.wheel(self.ax, self.ay, 30, 400, 20)
        time.sleep(0.5)
        self.window, self.ax, self.ay = self.x11.find_client()
        self.x11.click(self.ax, self.ay, 350, 272)
        time.sleep(0.9)
        self.window, self.ax, self.ay = self.x11.find_client()
        for _ in range(5):
            self.x11.wheel(self.ax, self.ay, 30, 400, 5)
            time.sleep(0.15)
        time.sleep(0.6)
        before = self.screenshot("linux-ui-drone-before.png")
        initial_drones = self.cli_ok("drone", "get")["drones"]
        check(len(initial_drones) == 10 and all(
            d["signalChain"] == DEFAULT_DRONE_ORDER and d["chain"]["order"] == DEFAULT_DRONE_ORDER
            and not d["chain"]["equalizer"]["enabled"] and int(d["fxMask"]) == 0 for d in initial_drones),
            "Fresh packaged drones did not all start with canonical neutral QCATFODBVKZG order")
        # Real pointer click on the visible drone card's Q checkbox; it must
        # preserve the canonical order and light EQ on whichever fresh drone is
        # in view (no typing, pre-setting or chain-order materialization).
        self.x11.click(self.ax, self.ay, 43, 757)
        enabled = self.wait_for(
            "fresh-default Q click state",
            lambda: [d for d in self.cli_ok("drone", "get")["drones"] if d["chain"]["equalizer"]["enabled"]],
            lambda rows: len(rows) == 1, timeout=8.0, interval=0.1)
        enabled_state = enabled[0]
        clicked_id = int(enabled_state["id"])
        check(enabled_state["signalChain"] == DEFAULT_DRONE_ORDER
              and enabled_state["chain"]["order"] == DEFAULT_DRONE_ORDER,
              f"First fresh-default UI click on drone {clicked_id} changed canonical chain order: "
              f"signalChain={enabled_state['signalChain']!r} order={enabled_state['chain']['order']!r}")
        time.sleep(0.5)
        after = self.screenshot("linux-ui-drone-first-click.png")
        check(before.read_bytes() != after.read_bytes(), "First fresh-default click did not repaint the visible WebView UI")
        # Restore via the same checkbox; canonical order must remain intact.
        self.x11.click(self.ax, self.ay, 43, 757)
        self.wait_for(
            "fresh-default Q restore state",
            lambda: [d for d in self.cli_ok("drone", "get")["drones"] if d["chain"]["equalizer"]["enabled"]],
            lambda rows: len(rows) == 0, timeout=8.0, interval=0.1)
        restored = self.cli_ok("drone", "get", str(clicked_id))["drone"]
        check(restored["signalChain"] == DEFAULT_DRONE_ORDER
              and restored["chain"]["order"] == DEFAULT_DRONE_ORDER and int(restored["fxMask"]) == 0,
              "Fresh-default UI restore lost canonical order or bypass")
        time.sleep(0.4)
        restored_shot = self.screenshot("linux-ui-drone-restored.png")
        self.summary["checks"]["firstClick"] = {
            "droneId": clicked_id, "order": restored["chain"]["order"], "restored": True,
            "screenshots": [before.name, after.name, restored_shot.name]}
        log(f"UI PASS: first fresh-default Q click/restore on drone {clicked_id} preserved {DEFAULT_DRONE_ORDER} and repainted WebView")

        # Audio: drone, sampler and loop/tracker each reach audible master PCM.
        self.cli_ok("request", json.dumps({"operation": "drone", "action": "play", "id": 0}))
        self.wait_for("drone playing", lambda: self.status()["drones"][0], lambda d: d.get("state") in ("playing", "armed"),
                      timeout=20.0, interval=0.05)
        self.wait_for("drone audible", lambda: self.status()["drones"][0], lambda d: d.get("state") == "playing",
                      timeout=20.0, interval=0.05)
        drone_peak = self.measure_peak("Drone", timeout=15.0)
        self.cli_ok("request", json.dumps({"operation": "drone", "action": "stop", "id": 0}))
        self.wait_for("drone stopped", lambda: self.status()["drones"][0], lambda d: d.get("state") == "stopped",
                      timeout=20.0, interval=0.05)
        log(f"AUDIO PASS drone peak={drone_peak:.6f}")
        self.wait_for("sampler load", lambda: self.cli_ok("sampler", "load", "0", self.sampler_wav)["ok"],
                      lambda ok: ok, timeout=8.0, interval=0.1)
        self.wait_for("sampler clip", lambda: self.status()["samplers"][0], lambda s: bool(s.get("hasClip")), timeout=8.0)
        self.cli_ok("sampler", "play", "0")
        self.wait_for("sampler playing", lambda: self.status()["samplers"][0], lambda s: bool(s.get("playing")), timeout=15.0, interval=0.05)
        sampler_peak = self.measure_peak("Sampler", timeout=15.0)
        self.cli_ok("sampler", "stop", "0")
        self.wait_for("sampler stopped", lambda: self.status()["samplers"][0], lambda s: not bool(s.get("playing")), timeout=15.0, interval=0.05)
        log(f"AUDIO PASS sampler peak={sampler_peak:.6f}")
        self.cli_ok("load", "1", self.loop_wav)
        self.wait_for("loop loaded", lambda: self.status()["tracks"][0], lambda t: int(t.get("length", 0)) > 0, timeout=8.0)
        self.cli_ok("tracker", "set", "0", "--rows", "1", "--data", '{"0_0":"ON"}')
        self.cli_ok("tracker", "mode", "pattern")
        self.cli_ok("tracker", "select", "0")
        self.cli_ok("tracker", "play", "--mode", "pattern", "--pattern", "0")
        self.wait_for("tracker playing", lambda: self.cli_ok("tracker", "status").get("tracker", {}),
                      lambda t: bool(t.get("playing")), timeout=15.0, interval=0.05)
        tracker_peak = self.measure_peak("Tracker", timeout=15.0)
        self.cli_ok("tracker", "stop")
        self.wait_for("tracker stopped", lambda: self.cli_ok("tracker", "status").get("tracker", {}),
                      lambda t: not bool(t.get("playing")), timeout=15.0, interval=0.05)
        log(f"AUDIO PASS tracker/loop peak={tracker_peak:.6f}")
        self.summary["checks"]["audio"] = {
            "dronePeak": drone_peak, "samplerPeak": sampler_peak, "trackerPeak": tracker_peak}
        # Ensure playback is stopped before project state/export checks.
        self.cli_ok("loop", "stop", "1")
        self.wait_for("loop stopped before export", lambda: self.status()["tracks"][0],
                      lambda t: t.get("state") == "stopped" and int(t.get("length", 0)) > 0, timeout=10.0)
        time.sleep(0.3)

        # State: shared project name/save/inspect through the packaged CLI.
        project_archive = self.fixtures / "linux-packaged-smoke.aionp"
        self.cli_ok("project", "name", "--name", "Linux packaged smoke")
        self.wait_for("project name", lambda: self.cli("project", "status").get("projectName"),
                      lambda name: name == "Linux packaged smoke", timeout=8.0)
        self.cli_ok("project", "save", "--path", str(project_archive))
        self.wait_for("project save settled", lambda: self.cli("project", "status"),
                      lambda s: not bool(s.get("projectSaveBusy")) and s.get("projectSaveState") == "saved", timeout=20.0)
        check(project_archive.is_file() and project_archive.stat().st_size > 0, "Project archive was not written")
        inspected = self.cli_ok("project", "inspect", "--path", str(project_archive))
        check(inspected.get("ok"), f"Project inspect rejected archive: {json.dumps(inspected)[:800]}")
        log(f"STATE PASS archive={project_archive} bytes={project_archive.stat().st_size}")
        self.summary["checks"]["state"] = {
            "archiveBytes": project_archive.stat().st_size,
            "inspectKeys": sorted(k for k in inspected.keys())[:20]}

        # Export: committed stopped loop through the packaged REAPER project exporter.
        reaper_path = self.fixtures / "linux-packaged-smoke.rpp"
        exported = self.cli_ok("reaper", "export", "1", "--output", str(reaper_path), timeout=60)
        check(exported.get("exported") is True and exported.get("project") and exported.get("media"),
              f"REAPER export did not report completion: {json.dumps(exported)[:1000]}")
        media = Path(str(exported["media"]))
        project = Path(str(exported["project"]))
        check(project.is_file() and project.stat().st_size > 0 and b"<REAPER_PROJECT" in project.read_bytes(),
              "Exported REAPER project file is missing/invalid")
        check(media.is_file() and media.stat().st_size > 44 and media.read_bytes()[:4] == b"RIFF",
              "Exported REAPER media WAV is missing/invalid")
        log(f"EXPORT PASS rpp={project.stat().st_size} media={media.stat().st_size}")
        self.summary["checks"]["export"] = {
            "projectBytes": project.stat().st_size, "mediaBytes": media.stat().st_size}

    def shutdown(self):
        failure = None
        try:
            if self.process and self.process.poll() is None:
                if self.x11:
                    self.x11.close_windows()
                deadline = time.monotonic() + 10.0
                while time.monotonic() < deadline and self.process.poll() is None:
                    time.sleep(0.1)
                if self.process.poll() is None:
                    try:
                        os.killpg(self.process.pid, signal.SIGTERM)
                    except ProcessLookupError:
                        pass
                    try:
                        self.process.wait(timeout=3.0)
                    except subprocess.TimeoutExpired:
                        try:
                            os.killpg(self.process.pid, signal.SIGKILL)
                        except ProcessLookupError:
                            pass
                        self.process.wait(timeout=3.0)
        except Exception as error:
            failure = error
        finally:
            if self.x11:
                self.x11.close()
                self.x11 = None
            if self.log_handle:
                self.log_handle.close()
                self.log_handle = None
        if failure:
            raise SmokeFailure(f"Linux packaged smoke cleanup failed: {failure}")

    def verify_negotiated_buffer(self):
        check(self.settings_path.is_file(), f"Linux settings file missing after graceful close: {self.settings_path}")
        try:
            root = ET.parse(self.settings_path).getroot()
        except Exception as error:
            raise SmokeFailure(f"Cannot parse saved Linux settings: {error}")
        negotiated = None
        for value in root.findall("VALUE"):
            if value.get("name") == "audioSetup":
                for child in value:
                    if child.tag.upper() == "DEVICESETUP":
                        negotiated = child.get("audioDeviceBufferSize")
        log(f"negotiated audioDeviceBufferSize={negotiated} (requested {self.block_size})")
        check(str(negotiated) == str(self.block_size),
              f"Requested Linux audio buffer {self.block_size} was not negotiated (saved={negotiated!r})")
        self.summary["negotiatedBufferSize"] = int(negotiated)
        self.summary["checks"]["negotiatedBufferSize"] = int(negotiated)

    def cleanup(self):
        if self.process and self.process.poll() is None:
            try:
                os.killpg(self.process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        shutil.rmtree(self.tmp, ignore_errors=True)

    def run(self):
        failure = None
        try:
            self.start()
            self.run_checks()
        except Exception as error:
            failure = error
        try:
            self.shutdown()
        except Exception as error:
            if not failure:
                failure = error
        try:
            if failure is None:
                self.verify_negotiated_buffer()
        except Exception as error:
            failure = error
        try:
            self.summary["status"] = "passed" if failure is None else "failed"
            if failure:
                self.summary["error"] = str(failure)
            (self.output_dir / f"linux-smoke-{self.block_size}-summary.json").write_text(
                json.dumps(self.summary, indent=2), encoding="utf-8")
            if self.log_path.is_file():
                (self.output_dir / f"linux-smoke-{self.block_size}-app-tail.log").write_text(
                    self.log_path.read_text(encoding="utf-8", errors="replace")[-8000:], encoding="utf-8")
        finally:
            self.cleanup()
        if failure:
            raise failure
        log(f"PASS packaged Linux smoke: {self.block_size} samples negotiated, WSLg/X11 UI first click/restore, "
            f"drone/sampler/tracker audio, project state save/inspect, REAPER export")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--package-root", required=True, help="Extracted packaged Linux root containing Standalone/Aion-Looper and tools/aion.py")
    parser.add_argument("--block-size", type=int, choices=(64, 128), required=True)
    parser.add_argument("--output-dir", default=".", help="Directory for screenshots, summary and app log evidence")
    args = parser.parse_args()
    runner = Runner(args.package_root, args.block_size, args.output_dir)
    try:
        runner.run()
    except SmokeFailure as error:
        print(f"FAIL packaged Linux smoke ({args.block_size}): {error}", file=sys.stderr, flush=True)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
