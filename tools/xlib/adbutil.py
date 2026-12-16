"""Talking to an Android device over adb."""

from __future__ import annotations

import platform
import re
import shutil
import subprocess
from pathlib import Path
from typing import Any

from xlib import common

PACKAGE = "io.github.bert0ns.spectrae"
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


class HwError(Exception):
    """A hardware run that cannot continue; the message is the summary's failure line."""


def find_adb() -> str | None:
    """adb.exe first: from WSL only the Windows server sees USB and paired wireless devices."""
    return shutil.which("adb.exe") or shutil.which("adb")


class Adb:
    def __init__(self, exe: str, serial: str | None = None) -> None:
        self.exe = exe
        self.serial = serial

    def run(self, *args: str, timeout: float = 30.0, check: bool = True) -> tuple[int, bytes]:
        cmd = [self.exe, *(["-s", self.serial] if self.serial else []), *args]
        try:
            proc = subprocess.run(
                cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=timeout, check=False
            )
        except subprocess.TimeoutExpired:
            raise HwError(f"adb {args[0]} did not answer within {timeout:.0f}s") from None
        except OSError as exc:
            raise HwError(f"cannot run {self.exe}: {exc}") from None
        if check and proc.returncode != 0:
            tail = common.tail_lines(decode(proc.stdout), limit=1)
            raise HwError(f"adb {' '.join(args[:3])} failed: {tail[0] if tail else proc.returncode}")
        return proc.returncode, proc.stdout or b""

    def text(self, *args: str, timeout: float = 30.0, check: bool = True) -> str:
        return decode(self.run(*args, timeout=timeout, check=check)[1])

    def host_path(self, path: Path) -> str:
        """adb.exe is a Windows program, so it needs the Windows spelling of a WSL path."""
        if not self.exe.lower().endswith(".exe") or platform.system() == "Windows":
            return str(path)
        try:
            proc = subprocess.run(
                ["wslpath", "-w", str(path)], stdout=subprocess.PIPE, text=True, check=True
            )
        except (OSError, subprocess.CalledProcessError) as exc:
            raise HwError(f"wslpath cannot convert {path}: {exc}") from None
        return proc.stdout.strip()


def decode(data: bytes | None) -> str:
    return (data or b"").decode("utf-8", errors="replace").replace("\r\n", "\n")


def parse_adb_devices(text: str) -> list[tuple[str, str]]:
    """(serial, state) rows of `adb devices`."""
    rows: list[tuple[str, str]] = []
    for line in text.splitlines():
        parts = line.split("\t") if "\t" in line else line.split()
        if len(parts) >= 2 and not line.startswith(("*", "List of devices")):
            rows.append((parts[0].strip(), parts[1].split()[0]))
    return rows


def select_device(rows: list[tuple[str, str]], serial: str | None) -> str:
    """The requested serial, else the only attached non-emulator."""
    connect = "enable Wireless debugging, then: adb.exe connect <ip:port>"
    if serial:
        state = dict(rows).get(serial)
        if state is None:
            raise HwError(f"device {serial} is not attached ({connect})")
    else:
        candidates = [(s, st) for s, st in rows if not s.startswith("emulator-")]
        if not candidates:
            raise HwError(f"no phone attached ({connect})")
        ready = [s for s, st in candidates if st == "device"]
        if len(ready) > 1:
            raise HwError(f"several devices attached, pass --serial: {', '.join(ready)}")
        serial, state = (ready[0], "device") if ready else candidates[0]
    if state != "device":
        raise HwError(f"device {serial} is {state}: unlock it and accept the debugging prompt")
    return serial


def extract_png(data: bytes) -> bytes | None:
    """screencap prints warnings ahead of the image on foldables with two displays."""
    start = data.find(PNG_SIGNATURE)
    return data[start:] if start >= 0 else None


def take_screenshot(adb: Adb) -> bytes | None:
    _rc, raw = adb.run("exec-out", "screencap", "-p", check=False)
    best = extract_png(raw)
    if b"Multiple displays" in raw[:512]:
        # The default may be the folded-away panel: a black image, which compresses to very little.
        listing = adb.text("shell", "dumpsys", "SurfaceFlinger", "--display-id", check=False)
        for display in re.findall(r"^Display (\d+)", listing, re.MULTILINE):
            _rc, raw = adb.run("exec-out", "screencap", "-d", display, "-p", check=False)
            png = extract_png(raw)
            if png is not None and (best is None or len(png) > len(best)):
                best = png
    return best


def find_fatal_lines(logcat: str, pids: set[str]) -> list[str]:
    """Crashes and startup failures of the app, from `logcat -v threadtime`."""
    ours = re.compile(rf"Process: {re.escape(PACKAGE)}\b|>>> {re.escape(PACKAGE)} <<<|ANR in {re.escape(PACKAGE)}\b")
    by_pid = re.compile(r"FATAL|Fatal signal|UnsatisfiedLinkError|spectrae: (init|frame) failed")
    pids = set(pids) | set(re.findall(rf"Start proc (\d+):{re.escape(PACKAGE)}/", logcat))
    fatal: list[str] = []
    for line in logcat.splitlines():
        fields = line.split()
        pid = fields[2] if len(fields) > 2 else ""
        if ours.search(line) or (pid in pids and by_pid.search(line)):
            fatal.append(line.strip())
    return fatal


def device_info(adb: Adb) -> dict[str, Any]:
    def prop(name: str) -> str:
        return adb.text("shell", "getprop", name).strip()

    api = prop("ro.build.version.sdk")
    return {
        "serial": adb.serial,
        "manufacturer": prop("ro.product.manufacturer"),
        "model": prop("ro.product.model"),
        "android": prop("ro.build.version.release"),
        "api_level": int(api) if api.isdigit() else None,
        "abi": prop("ro.product.cpu.abi"),
    }
