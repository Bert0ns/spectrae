"""Checks on a built APK: native libraries, 16 KB page alignment, and the merged manifest."""

from __future__ import annotations

import platform
import re
import struct
import subprocess
import zipfile
from pathlib import Path
from typing import Any

ANDROID_PAGE_ALIGN = 16384
# The app has no foreground service and posts no notification (ADR-0003): Google Play asks for a
# declaration and a demo video for one. The first prefix also covers FOREGROUND_SERVICE_<TYPE>.
FORBIDDEN_PERMISSIONS = (
    "android.permission.FOREGROUND_SERVICE",
    "android.permission.POST_NOTIFICATIONS",
)


def elf_min_load_align(data: bytes) -> int | None:
    """Smallest p_align of the PT_LOAD segments of a little-endian ELF64 file, None if not one."""
    if len(data) < 64 or data[:4] != b"\x7fELF" or data[4] != 2 or data[5] != 1:
        return None
    phoff, = struct.unpack_from("<Q", data, 0x20)
    phentsize, phnum = struct.unpack_from("<HH", data, 0x36)
    aligns = []
    for i in range(phnum):
        offset = phoff + i * phentsize
        if offset + 56 > len(data):
            return None
        p_type, = struct.unpack_from("<I", data, offset)
        if p_type == 1:  # PT_LOAD
            aligns.append(struct.unpack_from("<Q", data, offset + 48)[0])
    return min(aligns) if aligns else None


ANDROID_ABI_LIB_DIR = "lib/arm64-v8a/"


def zip_data_offset(raw: Any, info: zipfile.ZipInfo) -> int:
    """Where an entry's data starts: its local header's name and extra lengths can differ from
    the central directory's, so read them from the local header itself."""
    raw.seek(info.header_offset)
    header = raw.read(30)
    if len(header) < 30 or header[:4] != b"PK\x03\x04":
        raise zipfile.BadZipFile(f"bad local header for {info.filename}")
    name_len, extra_len = struct.unpack_from("<HH", header, 26)
    return info.header_offset + 30 + name_len + extra_len


def apk_native_lib_report(apk: Path, required: int = ANDROID_PAGE_ALIGN) -> dict[str, list[str]]:
    """The arm64-v8a native libraries in the APK, the empty ones, and those not ready for 16 KB
    pages: a LOAD segment aligned below 16 KB, or stored uncompressed at a ZIP offset that is not
    a multiple of 16 KB. Raises zipfile.BadZipFile for a damaged APK."""
    libs: list[str] = []
    empty: list[str] = []
    misaligned: list[str] = []
    with zipfile.ZipFile(apk) as archive, apk.open("rb") as raw:
        for info in archive.infolist():
            name = info.filename
            if not (name.startswith("lib/") and name.endswith(".so")):
                continue
            if name.startswith(ANDROID_ABI_LIB_DIR):
                libs.append(name)
                if info.file_size == 0:
                    empty.append(name)
                    continue
            align = elf_min_load_align(archive.read(name))
            if align is None or align < required:
                misaligned.append(f"{name} (LOAD align {align:#x})" if align else name)
            elif info.compress_type == zipfile.ZIP_STORED:
                offset = zip_data_offset(raw, info)
                if offset % required:
                    misaligned.append(f"{name} (ZIP offset {offset:#x})")
    return {"native_libs": libs, "empty_libs": empty, "page_misaligned_libs": misaligned}


def find_zipalign(sdk: Path | None) -> Path | None:
    """zipalign from the newest SDK build-tools, which supports -P (35.0.0 and later)."""
    if sdk is None or not (sdk / "build-tools").is_dir():
        return None

    def version_key(path: Path) -> tuple[int, ...]:
        return tuple(int(part) if part.isdigit() else -1 for part in path.name.split("."))

    exe = "zipalign.exe" if platform.system() == "Windows" else "zipalign"
    for tools in sorted((sdk / "build-tools").iterdir(), key=version_key, reverse=True):
        if (tools / exe).is_file():
            return tools / exe
    return None


def check_manifest(apk: Path, aapt2: Path, payload: dict[str, Any]) -> str | None:
    """Reads the merged manifest out of the APK: records its permissions and returns why it
    declares a foreground service or a forbidden permission, or None."""
    dumps = []
    for args in (["permissions"], ["xmltree", "--file", "AndroidManifest.xml"]):
        try:
            proc = subprocess.run(
                [str(aapt2), "dump", *args, str(apk)],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                timeout=120,
                check=False,
            )
        except (OSError, subprocess.TimeoutExpired) as exc:
            return f"aapt2 failed to run: {exc}"
        if proc.returncode != 0:
            return f"aapt2 dump {args[0]} could not read the manifest"
        dumps.append(proc.stdout)
    listing, tree = dumps
    permissions = re.findall(r"^uses-permission[\w-]*: name='([^']+)'", listing, re.MULTILINE)
    payload["permissions"] = permissions
    # The app always asks to record audio, so none at all means the output was not understood.
    if not permissions:
        return "aapt2 listed no permissions"
    forbidden = [name for name in permissions if name.startswith(FORBIDDEN_PERMISSIONS)]
    if forbidden:
        return "forbidden permissions in the manifest: " + ", ".join(forbidden)
    if ":foregroundServiceType(" in tree:
        return "the manifest declares a foreground service"
    return None


def check_apk(apk: Path, zipalign: Path | None, payload: dict[str, Any]) -> str | None:
    """Fills the APK checks into the payload and returns the first failure, or None."""
    try:
        report = apk_native_lib_report(apk)
    except (zipfile.BadZipFile, OSError) as exc:
        return f"APK is not a readable ZIP: {exc}"
    payload.update(report)
    payload["zipalign"] = str(zipalign) if zipalign else None
    if not report["native_libs"]:
        return f"no {ANDROID_ABI_LIB_DIR}*.so in the APK"
    if report["empty_libs"]:
        return "empty native libraries: " + ", ".join(report["empty_libs"])
    if report["page_misaligned_libs"]:
        return "not 16 KB page aligned: " + ", ".join(report["page_misaligned_libs"])
    if zipalign is None:
        return None
    try:
        proc = subprocess.run(
            [str(zipalign), "-c", "-P", "16", "4", str(apk)],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=120,
            check=False,
        )
    except (OSError, subprocess.TimeoutExpired) as exc:
        return f"zipalign failed to run: {exc}"
    payload["zipalign_rc"] = proc.returncode
    if proc.returncode != 0:
        return "zipalign -c -P 16 rejected the APK"
    # aapt2 ships in the same build-tools directory.
    return check_manifest(apk, zipalign.with_name(zipalign.name.replace("zipalign", "aapt2")), payload)
