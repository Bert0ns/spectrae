"""`./x doctor`: verify toolchains and print fix commands."""

from __future__ import annotations

import argparse
import platform
import shutil
from pathlib import Path
from typing import Any

from xlib import clang_format, common, procutil, setup


def probe_header(paths: list[str]) -> bool:
    return any(Path(p).exists() for p in paths)


def cmd_doctor(_args: argparse.Namespace) -> int:
    is_linux = platform.system() == "Linux"
    checks: list[dict[str, Any]] = []

    def add_check(
        name: str,
        required: bool,
        ok: bool,
        detail: str,
        fix: str,
    ) -> None:
        checks.append(
            {
                "name": name,
                "required": required,
                "ok": ok,
                "detail": detail,
                "fix": fix if not ok else "",
            }
        )

    for name, cmd, required, fix in [
        ("git", ["git", "--version"], True, "sudo apt install -y git"),
        ("python3", ["python3", "--version"], True, "sudo apt install -y python3"),
        ("cmake", ["cmake", "--version"], True, "sudo apt install -y cmake"),
        ("ninja", ["ninja", "--version"], True, "sudo apt install -y ninja-build"),
        ("g++", ["g++", "--version"], True, "sudo apt install -y g++"),
        ("clang-tidy", ["clang-tidy", "--version"], False, "sudo apt install -y clang-tidy"),
        ("ccache", ["ccache", "--version"], False, "sudo apt install -y ccache"),
        ("ffmpeg", ["ffmpeg", "-version"], False, "sudo apt install -y ffmpeg"),
    ]:
        ok, detail = procutil.probe_cmd(cmd)
        add_check(name, required, ok, detail, fix)

    if is_linux:
        egl_ok = probe_header(["/usr/include/EGL/egl.h", "/usr/include/GLES3/gl3.h"])
        add_check(
            "mesa-egl-gles-dev",
            True,
            egl_ok,
            "EGL/GLES3 headers found" if egl_ok else "missing EGL/GLES3 headers",
            "sudo apt install -y libegl1-mesa-dev libgles2-mesa-dev",
        )
        pulse_ok, pulse_ver = procutil.probe_cmd(["pkg-config", "--modversion", "libpulse-simple"])
        add_check(
            "libpulse-simple",
            False,
            pulse_ok,
            f"libpulse-simple {pulse_ver}" if pulse_ok else "missing libpulse-simple (pkg-config)",
            "sudo apt-get install -y pkg-config libpulse-dev",
        )

    adb_path = shutil.which("adb.exe") or shutil.which("adb")
    add_check(
        "adb",
        False,
        adb_path is not None,
        adb_path or "not found",
        "Install Android platform-tools (prefer Windows adb.exe from WSL)",
    )

    formatter = clang_format.installed()
    add_check(
        "clang-format", False, formatter is not None, formatter or "not installed", "./x setup"
    )

    hooks = {name: setup.hook_state(name) for name in setup.HOOKS}
    hooks_ok = all(state == "ok" for state in hooks.values())
    detail = ", ".join(f"{name}: {state}" for name, state in hooks.items())
    add_check("git-hooks", False, hooks_ok, detail, "./x setup")

    missing_req = [c for c in checks if c["required"] and not c["ok"]]
    missing_opt = [c for c in checks if not c["required"] and not c["ok"]]
    status = "ok" if not missing_req else "fail"

    report_path = common.write_json(
        "doctor",
        {
            "command": "doctor",
            "status": status,
            "platform": platform.platform(),
            "checks": checks,
        },
    )

    lines = [
        f"doctor: {status} (required missing: {len(missing_req)}, optional missing: {len(missing_opt)})",
        f"report: {report_path.relative_to(common.REPO_ROOT)}",
    ]
    for item in missing_req[:4]:
        lines.append(f"MISSING [req] {item['name']}: {item['fix']}")
    for item in missing_opt[: max(0, 7 - len(lines))]:
        lines.append(f"missing [opt] {item['name']}: {item['fix']}")
    common.emit_summary(lines)
    return 0 if not missing_req else 1
