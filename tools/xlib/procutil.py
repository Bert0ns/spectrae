"""Probing tools and throttling child processes."""

from __future__ import annotations

import os
import platform
import shutil
import subprocess
from pathlib import Path


def probe_cmd(cmd: list[str]) -> tuple[bool, str]:
    exe = shutil.which(cmd[0])
    if not exe:
        return False, ""
    try:
        proc = subprocess.run(
            cmd,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            timeout=5,
            check=False,
        )
        first_line = (proc.stdout or "").strip().splitlines()
        return proc.returncode == 0, (first_line[0] if first_line else exe)
    except (OSError, subprocess.SubprocessError):
        return False, ""


def default_jobs(
    cpu_count: int | None = None,
    env: dict[str, str] | None = None,
) -> int:
    environ = os.environ if env is None else env
    override = environ.get("SPECTRAE_JOBS", "").strip()
    if override:
        try:
            parsed = int(override)
            if parsed > 0:
                return parsed
        except ValueError:
            pass
    count = os.cpu_count() if cpu_count is None else cpu_count
    effective = count if (count is not None and count > 0) else 2
    return min(12, max(2, effective - 2))


def build_env(
    repo_root: Path,
    base_env: dict[str, str] | None = None,
) -> dict[str, str]:
    """Environment for CMake/NDK builds so ccache hits across git worktrees."""
    env = dict(os.environ if base_env is None else base_env)
    if "CCACHE_HASHDIR" not in env:
        env.setdefault("CCACHE_NOHASHDIR", "1")
    env.setdefault("CCACHE_BASEDIR", str(repo_root))
    # WSL appends the Windows PATH. CMake looks for headers and libraries next to every entry, and
    # through /mnt/ that takes most of a minute in a new build tree.
    if "microsoft" in platform.release().lower() and "PATH" in env:
        entries = env["PATH"].split(os.pathsep)
        env["PATH"] = os.pathsep.join(e for e in entries if not e.startswith("/mnt/"))
    return env


def throttle_prefix(include_ionice: bool = False, system_name: str | None = None) -> list[str]:
    sys_name = system_name if system_name is not None else platform.system()
    if sys_name != "Linux":
        return []
    prefix: list[str] = []
    if include_ionice and shutil.which("ionice"):
        prefix.extend(["ionice", "-c", "3"])
    if shutil.which("nice"):
        prefix.extend(["nice", "-n", "15"])
    return prefix


def headless_gl_env() -> dict[str, str]:
    """The environment for rendering on llvmpipe with no display."""
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    env["EGL_LOG_LEVEL"] = "fatal"
    # Tiny targets render faster without llvmpipe's rasterizer threads; pixels are identical.
    env.setdefault("LP_NUM_THREADS", "0")
    return env
