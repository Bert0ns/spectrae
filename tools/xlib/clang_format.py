"""The pinned clang-format. Versions format differently, so CI and every machine use this one."""

from __future__ import annotations

import hashlib
import http.client
import io
import os
import platform
import shutil
import tempfile
import urllib.request
import zipfile
from pathlib import Path

VERSION = "21.1.6"
_PYPI = "https://files.pythonhosted.org/packages"
# (system, machine) -> wheel URL and SHA-256. The wheel only wraps the LLVM binary.
WHEELS = {
    ("Linux", "x86_64"): (
        f"{_PYPI}/01/75/e7d82087df0922054f08351ce5e3528d0b0ce64dcc140c00ec1df016a0c6/"
        "clang_format-21.1.6-py2.py3-none-manylinux_2_27_x86_64.manylinux_2_28_x86_64.whl",
        "8a9d82d1d67ffdc491a0a1ce04d7740b6e7ccb1d9b6d2ab90b009040614030e9",
    ),
    ("Linux", "aarch64"): (
        f"{_PYPI}/51/59/0fc0ae742a5156ae9af1fb80359557ebb8e52096a2bfcb46e889728c15b7/"
        "clang_format-21.1.6-py2.py3-none-manylinux_2_26_aarch64.manylinux_2_28_aarch64.whl",
        "20102f69df02282280d5c7dac682987cb82fee9ff89c034c653154019b17a5ef",
    ),
    ("Windows", "AMD64"): (
        f"{_PYPI}/3e/44/274e4b20ffab7707cdca5ddbf109c70789e8eb0bd49233318b9adb1da0c3/"
        "clang_format-21.1.6-py2.py3-none-win_amd64.whl",
        "072e0d611dfc7431d744dc90389aaaa626c26507581e692df60f2000695a92f6",
    ),
}


def cache_dir() -> Path:
    """The dependency cache that CMakeLists.txt uses."""
    if override := os.environ.get("SPECTRAE_DEPS_CACHE"):
        return Path(override)
    if local := os.environ.get("LOCALAPPDATA"):
        return Path(local) / "spectrae-deps"
    return Path.home() / ".cache" / "spectrae-deps"


def cached_path() -> Path:
    name = "clang-format.exe" if platform.system() == "Windows" else "clang-format"
    return cache_dir() / f"clang-format-{VERSION}" / name


def installed() -> str | None:
    if (platform.system(), platform.machine()) not in WHEELS:
        return shutil.which("clang-format")  # No pinned wheel for this platform.
    return str(cached_path()) if cached_path().is_file() else None


def find() -> str | None:
    """The pinned binary, downloaded on first use, or None if that fails."""
    wheel = WHEELS.get((platform.system(), platform.machine()))
    if wheel is None:
        return installed()
    target = cached_path()
    if not target.is_file():
        try:
            _download(*wheel, target)
        except (OSError, ValueError, KeyError, http.client.HTTPException, zipfile.BadZipFile):
            return None
    return str(target)


def _download(url: str, sha256: str, target: Path) -> None:
    with urllib.request.urlopen(url, timeout=30) as response:
        data = response.read()
    if hashlib.sha256(data).hexdigest() != sha256:
        raise ValueError(f"checksum mismatch: {url}")
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        binary = archive.read(f"clang_format/data/bin/{target.name}")
    target.parent.mkdir(parents=True, exist_ok=True)
    # Another worktree may download it at the same time, so only a complete file gets the name.
    fd, tmp = tempfile.mkstemp(dir=target.parent)
    try:
        with os.fdopen(fd, "wb") as out:
            out.write(binary)
        os.chmod(tmp, 0o755)
        os.replace(tmp, target)
    except OSError:
        Path(tmp).unlink(missing_ok=True)
        if not target.is_file():  # On Windows it cannot replace a copy that is running.
            raise
