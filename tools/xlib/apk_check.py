"""Checks on a built APK: native libraries and 16 KB page alignment."""

from __future__ import annotations

import platform
import struct
import subprocess
import zipfile
from pathlib import Path
from typing import Any

ANDROID_PAGE_ALIGN = 16384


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
    return None
