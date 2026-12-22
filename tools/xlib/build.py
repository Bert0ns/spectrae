"""`./x build`, plus the CMake preset helpers other commands share."""

from __future__ import annotations

import argparse
import json
import platform
import subprocess
import time
from pathlib import Path
from typing import Any

from xlib import common, lock, procutil, release


def default_preset(system_name: str | None = None) -> str:
    sys_name = system_name if system_name is not None else platform.system()
    return "windows-msvc" if sys_name == "Windows" else "linux-debug"


def load_preset_info(preset: str) -> tuple[Path, str | None]:
    build_dir = common.REPO_ROOT / "build" / preset
    config: str | None = None
    presets_path = common.REPO_ROOT / "CMakePresets.json"
    if not presets_path.is_file():
        return build_dir, config
    try:
        data = json.loads(presets_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return build_dir, config

    for item in data.get("configurePresets", []):
        if item.get("name") == preset and item.get("binaryDir"):
            raw = str(item["binaryDir"]).replace("${sourceDir}", str(common.REPO_ROOT))
            build_dir = Path(raw)
            break
    for item in data.get("buildPresets", []):
        if item.get("name") == preset:
            config = item.get("configuration") or config
            break
    return build_dir, config


def find_tool_binary(
    build_dir: Path,
    config: str | None,
    name: str,
    system_name: str | None = None,
) -> Path | None:
    sys_name = system_name if system_name is not None else platform.system()
    names = [f"{name}.exe", name] if sys_name == "Windows" else [name]
    candidates: list[Path] = []
    for exe_name in names:
        if config:
            candidates.append(build_dir / "tools" / config / exe_name)
        candidates.append(build_dir / "tools" / exe_name)
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    return None


def _needs_configure(build_dir: Path, reconfigure: bool) -> bool:
    if reconfigure:
        return True
    build_ninja = build_dir / "build.ninja"
    if not build_ninja.is_file():
        return True
    presets_path = common.REPO_ROOT / "CMakePresets.json"
    if presets_path.is_file():
        try:
            if presets_path.stat().st_mtime > build_ninja.stat().st_mtime:
                return True
        except OSError:
            return True
    return False


def configured_release_version(build_dir: Path) -> str:
    """SPECTRAE_RELEASE_VERSION of a configured build tree, empty for a source build."""
    cache = build_dir / "CMakeCache.txt"
    if cache.is_file():
        for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("SPECTRAE_RELEASE_VERSION:"):
                return line.split("=", 1)[-1]
    return ""


def run_build(
    preset: str,
    jobs: int,
    reconfigure: bool = False,
    release_version: str = "",
) -> tuple[int, dict[str, Any], list[str]]:
    if jobs < 1:
        jobs = 1
    build_dir, config = load_preset_info(preset)
    prefix = procutil.throttle_prefix(include_ionice=True)
    # Always given, so a later build without a tag does not keep the version of this one.
    version_arg = f"-DSPECTRAE_RELEASE_VERSION={release_version}"
    configure_cmd = [*prefix, "cmake", "--preset", preset, version_arg]
    build_cmd = [*prefix, "cmake", "--build", "--preset", preset]
    if config:
        build_cmd.extend(["--config", config])
    build_cmd.extend(["--parallel", str(jobs)])

    env = procutil.build_env(common.REPO_ROOT)
    needs_configure = _needs_configure(build_dir, reconfigure) or (
        configured_release_version(build_dir) != release_version
    )

    start = time.monotonic()
    log_sections: list[str] = []
    configure_rc = 0
    build_rc: int | None = None

    with lock.acquire_build_lock():
        if needs_configure:
            proc_cfg = subprocess.run(
                configure_cmd,
                cwd=common.REPO_ROOT,
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                check=False,
            )
            configure_rc = proc_cfg.returncode
            log_sections.append(f"$ {' '.join(configure_cmd)}\n{proc_cfg.stdout or ''}")

        if configure_rc == 0:
            proc_bld = subprocess.run(
                build_cmd,
                cwd=common.REPO_ROOT,
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                check=False,
            )
            build_rc = proc_bld.returncode
            log_sections.append(f"$ {' '.join(build_cmd)}\n{proc_bld.stdout or ''}")

    duration_s = round(time.monotonic() - start, 2)
    full_log = "\n".join(log_sections)
    log_path = common.write_log("build", full_log)
    ok = configure_rc == 0 and build_rc == 0
    status = "ok" if ok else "fail"
    payload: dict[str, Any] = {
        "command": "build",
        "status": status,
        "preset": preset,
        "jobs": jobs,
        "config": config,
        "configured": needs_configure,
        "build_dir": str(build_dir),
        "configure_rc": configure_rc,
        "build_rc": build_rc,
        "duration_s": duration_s,
        "log": str(log_path.relative_to(common.REPO_ROOT)),
    }
    report_path = common.write_json("build", payload)

    lines = [
        f"build: {status} (preset={preset}, jobs={jobs}, {duration_s:.2f}s)",
        f"report: {report_path.relative_to(common.REPO_ROOT)}",
        f"log: {log_path.relative_to(common.REPO_ROOT)}",
    ]
    if not ok:
        lines.extend(common.tail_lines(full_log, limit=4))
    return (0 if ok else 1), payload, lines


def cmd_build(args: argparse.Namespace) -> int:
    preset = args.preset or default_preset()
    jobs = args.jobs if args.jobs is not None else procutil.default_jobs()
    reconfigure = bool(getattr(args, "reconfigure", False))
    release_version = ""
    if args.tag:
        try:
            release_version = release.parse_tag(args.tag).name
        except ValueError as exc:
            common.emit_summary([f"build: fail ({exc})"])
            return 1
    rc, _payload, lines = run_build(
        preset, jobs, reconfigure=reconfigure, release_version=release_version
    )
    common.emit_summary(lines)
    return rc
