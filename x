#!/usr/bin/env python3
"""Spectrae single CLI entrypoint.

Every command prints at most 10 summary lines to stdout and writes detailed
structured results to out/<command>.json.
"""

from __future__ import annotations

import argparse
from contextlib import contextmanager
import hashlib
import json
import os
import platform
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import time
import urllib.request
import zipfile
from pathlib import Path
from typing import Any, Iterator

try:
    import fcntl
except ImportError:  # Windows does not ship fcntl.
    fcntl = None  # type: ignore[assignment]

REPO_ROOT = Path(__file__).resolve().parent
OUT_DIR = REPO_ROOT / "out"

# Allowed internal module dependencies (enforced by `./x lint-deps`).
ALLOWED_DEPS: dict[str, set[str]] = {
    "core": set(),
    "ports": {"core"},
    "app": {"core", "ports"},
    "adapters": {"core", "ports"},
    "ui": {"core", "ports", "app"},
    "tools": {"core", "ports", "app", "adapters", "ui"},
    "hosts": {"core", "ports", "app", "adapters", "ui"},
}

TRACKED_MODULES = set(ALLOWED_DEPS.keys())
FORMAT_ROOTS = ("core", "ports", "app", "adapters", "ui", "hosts", "tools", "tests")
FORMAT_EXTENSIONS = {".hpp", ".h", ".cpp", ".cc", ".c"}
FORMAT_EXCLUDED_DIRS = {"third_party", "build", "out", ".cxx", ".gradle", ".kotlin"}
CPP_EXTENSIONS = {".h", ".hh", ".hpp", ".hxx", ".c", ".cc", ".cpp", ".cxx", ".mm"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[">]')
PROJECTM_RE = re.compile(r"(^|/|\\)projectM(-4)?(/|\\|$)|^projectm\.h$", re.IGNORECASE)
PULSE_RE = re.compile(r"(^|/|\\)pulse(/|\\)", re.IGNORECASE)
WASAPI_RE = re.compile(
    r"(^|/|\\)(miniaudio\.h|audioclient\.h|mmdeviceapi\.h)$|(^|/|\\)miniaudio(/|\\)",
    re.IGNORECASE,
)
WASAPI_PUBLIC_HEADER_RE = re.compile(
    r"(^|/|\\)(miniaudio\.h|windows\.h|audioclient\.h|mmdeviceapi\.h)$|(^|/|\\)miniaudio(/|\\)",
    re.IGNORECASE,
)
TARGET_LINK_RE = re.compile(r"target_link_libraries\s*\(([^)]*)\)", re.DOTALL | re.IGNORECASE)
CMAKE_TARGET_TOKEN_RE = re.compile(r"\bspectrae_([a-z0-9_]+)\b")
FORMAT_DIAG_RE = re.compile(r"^(.+?):\d+:\d+:\s*(?:error|warning):")


def _rel_path(path: Path) -> str:
    try:
        return str(path.relative_to(REPO_ROOT))
    except ValueError:
        return str(path)


def write_json(name: str, payload: dict[str, Any]) -> Path:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / f"{name}.json"
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return path


def write_log(name: str, content: str) -> Path:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / f"{name}.log"
    path.write_text(content, encoding="utf-8")
    return path


def emit_summary(lines: list[str]) -> None:
    for line in lines[:10]:
        print(line)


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
        ("clang-format", ["clang-format", "--version"], False, "sudo apt install -y clang-format"),
        ("clang-tidy", ["clang-tidy", "--version"], False, "sudo apt install -y clang-tidy"),
        ("ccache", ["ccache", "--version"], False, "sudo apt install -y ccache"),
        ("ffmpeg", ["ffmpeg", "-version"], False, "sudo apt install -y ffmpeg"),
    ]:
        ok, detail = probe_cmd(cmd)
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
        pulse_ok, pulse_ver = probe_cmd(["pkg-config", "--modversion", "libpulse-simple"])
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

    missing_req = [c for c in checks if c["required"] and not c["ok"]]
    missing_opt = [c for c in checks if not c["required"] and not c["ok"]]
    status = "ok" if not missing_req else "fail"

    report_path = write_json(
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
        f"report: {report_path.relative_to(REPO_ROOT)}",
    ]
    for item in missing_req[:4]:
        lines.append(f"MISSING [req] {item['name']}: {item['fix']}")
    for item in missing_opt[: max(0, 7 - len(lines))]:
        lines.append(f"missing [opt] {item['name']}: {item['fix']}")
    emit_summary(lines)
    return 0 if not missing_req else 1


def classify_module(rel_path: Path) -> tuple[str | None, str | None]:
    parts = rel_path.parts
    if not parts:
        return None, None
    top = parts[0]
    if top not in TRACKED_MODULES:
        return None, None
    sub = parts[1] if top == "adapters" and len(parts) > 1 else None
    return top, sub


def walk_module_files(top: Path) -> list[Path]:
    """Files under `top`, sorted, skipping build outputs and Gradle/NDK caches."""
    files: list[Path] = []
    for dirpath, dirnames, filenames in os.walk(top):
        dirnames[:] = [d for d in dirnames if d not in FORMAT_EXCLUDED_DIRS]
        files += [Path(dirpath) / name for name in filenames]
    return sorted(files)


def scan_dependencies(root: Path) -> list[dict[str, Any]]:
    violations: list[dict[str, Any]] = []

    for mod in sorted(TRACKED_MODULES):
        mod_dir = root / mod
        if not mod_dir.is_dir():
            continue

        for file_path in walk_module_files(mod_dir):
            rel = file_path.relative_to(root)
            src_mod, src_adapter = classify_module(rel)
            if src_mod is None:
                continue

            if file_path.suffix.lower() in CPP_EXTENSIONS:
                try:
                    lines = file_path.read_text(encoding="utf-8", errors="replace").splitlines()
                except OSError:
                    continue
                for lineno, line in enumerate(lines, start=1):
                    match = INCLUDE_RE.match(line)
                    if not match:
                        continue
                    inc = match.group(1).replace("\\", "/")

                    # Strict libprojectM isolation outside adapters/engine_projectm.
                    if PROJECTM_RE.search(inc) and not (
                        src_mod == "adapters" and src_adapter == "engine_projectm"
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "projectm-isolation",
                                "message": f"projectM header '{inc}' is forbidden outside adapters/engine_projectm",
                            }
                        )
                        continue

                    # Strict libpulse isolation outside adapters/audio_pulse.
                    if PULSE_RE.search(inc) and not (
                        src_mod == "adapters" and src_adapter == "audio_pulse"
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "pulse-isolation",
                                "message": f"PulseAudio header '{inc}' is forbidden outside adapters/audio_pulse",
                            }
                        )
                        continue

                    # Strict miniaudio / WASAPI isolation outside adapters/audio_wasapi and
                    # in public headers under adapters/audio_wasapi/include/.
                    in_wasapi_adapter = src_mod == "adapters" and src_adapter == "audio_wasapi"
                    in_wasapi_public_include = (
                        in_wasapi_adapter and len(rel.parts) > 2 and rel.parts[2] == "include"
                    )
                    if in_wasapi_public_include and WASAPI_PUBLIC_HEADER_RE.search(inc):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "wasapi-isolation",
                                "message": f"WASAPI/miniaudio header '{inc}' is forbidden in public headers under adapters/audio_wasapi/include",
                            }
                        )
                        continue
                    if not in_wasapi_adapter and WASAPI_RE.search(inc):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "wasapi-isolation",
                                "message": f"WASAPI/miniaudio header '{inc}' is forbidden outside adapters/audio_wasapi",
                            }
                        )
                        continue

                    inc_parts = Path(inc).parts
                    if not inc_parts:
                        continue
                    dst_mod = inc_parts[0]
                    if dst_mod not in TRACKED_MODULES:
                        continue

                    if dst_mod == src_mod:
                        if (
                            src_mod == "adapters"
                            and len(inc_parts) > 1
                            and src_adapter is not None
                            and inc_parts[1] != src_adapter
                        ):
                            violations.append(
                                {
                                    "file": rel.as_posix(),
                                    "line": lineno,
                                    "rule": "no-cross-adapter",
                                    "message": f"adapter '{src_adapter}' cannot include '{inc}'",
                                }
                            )
                        continue

                    if dst_mod not in ALLOWED_DEPS[src_mod]:
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "module-boundary",
                                "message": f"module '{src_mod}' cannot include '{inc}' (allowed: {sorted(ALLOWED_DEPS[src_mod])})",
                            }
                        )

            elif file_path.name == "CMakeLists.txt":
                text = file_path.read_text(encoding="utf-8", errors="replace")
                for block in TARGET_LINK_RE.finditer(text):
                    body = block.group(1)
                    if re.search(r"\bprojectM\b", body, re.IGNORECASE) and not (
                        src_mod == "adapters" and src_adapter == "engine_projectm"
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": text[: block.start()].count("\n") + 1,
                                "rule": "projectm-isolation",
                                "message": "linking projectM is forbidden outside adapters/engine_projectm",
                            }
                        )
                    if re.search(
                        r"\b(pulse(-simple)?|SPECTRAE_PULSE_SIMPLE)\b", body, re.IGNORECASE
                    ) and not (src_mod == "adapters" and src_adapter == "audio_pulse"):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": text[: block.start()].count("\n") + 1,
                                "rule": "pulse-isolation",
                                "message": "linking libpulse is forbidden outside adapters/audio_pulse",
                            }
                        )
                    if re.search(r"\bminiaudio\b", body, re.IGNORECASE) and not (
                        src_mod == "adapters" and src_adapter == "audio_wasapi"
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": text[: block.start()].count("\n") + 1,
                                "rule": "wasapi-isolation",
                                "message": "linking miniaudio is forbidden outside adapters/audio_wasapi",
                            }
                        )
                    tokens = CMAKE_TARGET_TOKEN_RE.findall(body)
                    for idx, tok in enumerate(tokens):
                        # First token in target_link_libraries is the target itself.
                        if idx == 0:
                            continue
                        dst_mod = tok.split("_", 1)[0]
                        if dst_mod == "adapter":
                            dst_mod = "adapters"
                        if dst_mod not in TRACKED_MODULES or dst_mod == src_mod:
                            continue
                        if dst_mod not in ALLOWED_DEPS[src_mod]:
                            violations.append(
                                {
                                    "file": rel.as_posix(),
                                    "line": text[: block.start()].count("\n") + 1,
                                    "rule": "cmake-boundary",
                                    "message": f"module '{src_mod}' cannot link 'spectrae_{tok}'",
                                }
                            )

    return violations


def cmd_lint_deps(args: argparse.Namespace) -> int:
    root = Path(args.root).resolve() if args.root else REPO_ROOT
    violations = scan_dependencies(root)
    status = "ok" if not violations else "fail"
    report_path = write_json(
        "lint-deps",
        {
            "command": "lint-deps",
            "status": status,
            "root": str(root),
            "violation_count": len(violations),
            "violations": violations,
        },
    )
    lines = [
        f"lint-deps: {status} ({len(violations)} violations)",
        f"report: {report_path.relative_to(REPO_ROOT)}",
    ]
    for v in violations[:7]:
        lines.append(f"{v['file']}:{v['line']} [{v['rule']}] {v['message']}")
    emit_summary(lines)
    return 0 if not violations else 1


def discover_format_files(root: Path | None = None) -> list[Path]:
    scan_root = root if root is not None else REPO_ROOT
    discovered: list[Path] = []
    for top in FORMAT_ROOTS:
        top_dir = scan_root / top
        if not top_dir.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(top_dir):
            dirnames[:] = sorted(d for d in dirnames if d not in FORMAT_EXCLUDED_DIRS)
            current = Path(dirpath)
            for name in sorted(filenames):
                file_path = current / name
                if file_path.suffix.lower() in FORMAT_EXTENSIONS:
                    discovered.append(file_path)
    discovered.sort(key=lambda p: p.relative_to(scan_root).as_posix())
    return discovered


def _batch_paths(rel_paths: list[str], max_chars: int = 8000, max_files: int = 100) -> list[list[str]]:
    batches: list[list[str]] = []
    current: list[str] = []
    current_chars = 0
    for path in rel_paths:
        cost = len(path) + 3
        if current and (len(current) >= max_files or current_chars + cost > max_chars):
            batches.append(current)
            current = []
            current_chars = 0
        current.append(path)
        current_chars += cost
    if current:
        batches.append(current)
    return batches


def _normalize_format_diag_path(raw_path: str, scan_root: Path) -> str:
    norm = raw_path.strip().replace("\\", "/")
    for base in (scan_root, scan_root.resolve()):
        prefix = base.as_posix().rstrip("/") + "/"
        if norm.startswith(prefix):
            return norm[len(prefix) :]
    return norm


def run_format(
    fix: bool = False,
    *,
    root: Path | None = None,
    system_name: str | None = None,
    skip_missing_on_windows: bool = True,
) -> tuple[int, dict[str, Any], list[str]]:
    sys_name = system_name if system_name is not None else platform.system()
    scan_root = root if root is not None else REPO_ROOT
    mode = "fix" if fix else "check"
    clang_format_bin = shutil.which("clang-format")

    if clang_format_bin is None:
        if skip_missing_on_windows and sys_name == "Windows" and not fix:
            payload: dict[str, Any] = {
                "command": "format",
                "status": "skipped",
                "mode": mode,
                "file_count": 0,
                "offending_count": 0,
                "offending_files": [],
                "summary": "clang-format not found on Windows",
                "reason": "clang-format not found on Windows",
            }
            report_path = write_json("format", payload)
            return (
                0,
                payload,
                [
                    "format: skipped (clang-format not found on Windows)",
                    f"report: {_rel_path(report_path)}",
                ],
            )
        hint = (
            "Install LLVM/clang-format and add it to PATH"
            if sys_name == "Windows"
            else "sudo apt install -y clang-format"
        )
        payload = {
            "command": "format",
            "status": "fail",
            "mode": mode,
            "file_count": 0,
            "offending_count": 0,
            "offending_files": [],
            "summary": "clang-format not found",
            "install_hint": hint,
        }
        report_path = write_json("format", payload)
        return (
            1,
            payload,
            [
                "format: fail (clang-format not found)",
                f"hint: {hint}",
                f"report: {_rel_path(report_path)}",
            ],
        )

    files = discover_format_files(scan_root)
    rel_files = [f.relative_to(scan_root).as_posix() for f in files]
    if not rel_files:
        summary = "0 files formatted" if fix else "0 files clean"
        log_path = write_log("format", "No C/C++ files found to format.\n")
        payload = {
            "command": "format",
            "status": "ok",
            "mode": mode,
            "style": "file",
            "file_count": 0,
            "offending_count": 0,
            "offending_files": [],
            "summary": summary,
            "duration_s": 0.0,
            "log": _rel_path(log_path),
        }
        report_path = write_json("format", payload)
        return (
            0,
            payload,
            [f"format: ok ({summary})", f"report: {_rel_path(report_path)}"],
        )

    base_flags = ["-i", "--style=file"] if fix else ["--dry-run", "--Werror", "--style=file"]
    batches = _batch_paths(rel_files)
    start = time.monotonic()
    log_sections: list[str] = []
    offending_files: list[str] = []
    offending_seen: set[str] = set()
    any_failed = False
    last_rc = 0

    for batch in batches:
        cmd = [clang_format_bin, *base_flags, *batch]
        proc = subprocess.run(
            cmd,
            cwd=scan_root,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            check=False,
        )
        out = proc.stdout or ""
        log_sections.append(f"$ {' '.join(cmd)}\n{out}")
        if proc.returncode != 0:
            any_failed = True
            last_rc = proc.returncode
            if not fix:
                for line in out.splitlines():
                    match = FORMAT_DIAG_RE.match(line)
                    if not match:
                        continue
                    rel_offender = _normalize_format_diag_path(match.group(1), scan_root)
                    if rel_offender not in offending_seen:
                        offending_seen.add(rel_offender)
                        offending_files.append(rel_offender)

    duration_s = round(time.monotonic() - start, 2)
    full_log = "\n".join(log_sections)
    log_path = write_log("format", full_log)

    ok = not any_failed and not offending_files
    status = "ok" if ok else "fail"
    if ok:
        summary = f"{len(rel_files)} files formatted" if fix else f"{len(rel_files)} files clean"
    elif offending_files:
        summary = f"{len(offending_files)}/{len(rel_files)} files unformatted"
    else:
        summary = f"failed (rc={last_rc})"

    payload = {
        "command": "format",
        "status": status,
        "mode": mode,
        "style": "file",
        "file_count": len(rel_files),
        "offending_count": len(offending_files),
        "offending_files": offending_files,
        "summary": summary,
        "duration_s": duration_s,
        "log": _rel_path(log_path),
    }
    report_path = write_json("format", payload)

    lines = [
        f"format: {status} ({summary})",
        f"report: {_rel_path(report_path)}",
        f"log: {_rel_path(log_path)}",
    ]
    if not ok:
        if offending_files:
            for path in offending_files[:6]:
                lines.append(f"  {path}")
            if len(offending_files) > 6 and len(lines) < 10:
                lines.append(f"  ... and {len(offending_files) - 6} more (see {_rel_path(report_path)})")
        else:
            lines.extend(_tail_lines(full_log, limit=10 - len(lines)))
    return (0 if ok else 1), payload, lines


def run_tool_unit_tests() -> tuple[bool, str]:
    test_dir = REPO_ROOT / "tests" / "tools"
    if not test_dir.is_dir():
        return True, "no python tool tests"
    proc = subprocess.run(
        [sys.executable, "-m", "unittest", "discover", "-s", str(test_dir), "-p", "test_*.py"],
        cwd=REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    summary_line = [l for l in proc.stdout.strip().splitlines() if l.strip()]
    tail = summary_line[-1] if summary_line else "done"
    return proc.returncode == 0, tail


def default_preset(system_name: str | None = None) -> str:
    sys_name = system_name if system_name is not None else platform.system()
    return "windows-msvc" if sys_name == "Windows" else "linux-debug"


def default_jobs(cpu_count: int | None = None) -> int:
    count = os.cpu_count() if cpu_count is None else cpu_count
    effective = count if (count is not None and count > 0) else 2
    return min(3, max(2, effective // 2))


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


@contextmanager
def acquire_build_lock(lock_path: Path | None = None) -> Iterator[None]:
    path = lock_path or (Path.home() / ".cache" / "spectrae-build.lock")
    path.parent.mkdir(parents=True, exist_ok=True)
    if fcntl is None:
        yield
        return
    with path.open("a+", encoding="utf-8") as fh:
        fcntl.flock(fh.fileno(), fcntl.LOCK_EX)
        try:
            yield
        finally:
            fcntl.flock(fh.fileno(), fcntl.LOCK_UN)


def load_preset_info(preset: str) -> tuple[Path, str | None]:
    build_dir = REPO_ROOT / "build" / preset
    config: str | None = None
    presets_path = REPO_ROOT / "CMakePresets.json"
    if not presets_path.is_file():
        return build_dir, config
    try:
        data = json.loads(presets_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return build_dir, config

    for item in data.get("configurePresets", []):
        if item.get("name") == preset and item.get("binaryDir"):
            raw = str(item["binaryDir"]).replace("${sourceDir}", str(REPO_ROOT))
            build_dir = Path(raw)
            break
    for item in data.get("buildPresets", []):
        if item.get("name") == preset:
            config = item.get("configuration") or config
            break
    return build_dir, config


def _tail_lines(text: str, limit: int = 4) -> list[str]:
    non_empty = [line.rstrip() for line in text.splitlines() if line.strip()]
    return non_empty[-limit:]


def run_build(preset: str, jobs: int) -> tuple[int, dict[str, Any], list[str]]:
    if jobs < 1:
        jobs = 1
    build_dir, config = load_preset_info(preset)
    prefix = throttle_prefix(include_ionice=True)
    configure_cmd = [*prefix, "cmake", "--preset", preset]
    build_cmd = [*prefix, "cmake", "--build", "--preset", preset]
    if config:
        build_cmd.extend(["--config", config])
    build_cmd.extend(["--parallel", str(jobs)])

    start = time.monotonic()
    log_sections: list[str] = []
    configure_rc = 1
    build_rc: int | None = None

    with acquire_build_lock():
        proc_cfg = subprocess.run(
            configure_cmd,
            cwd=REPO_ROOT,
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
                cwd=REPO_ROOT,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                check=False,
            )
            build_rc = proc_bld.returncode
            log_sections.append(f"$ {' '.join(build_cmd)}\n{proc_bld.stdout or ''}")

    duration_s = round(time.monotonic() - start, 2)
    full_log = "\n".join(log_sections)
    log_path = write_log("build", full_log)
    ok = configure_rc == 0 and build_rc == 0
    status = "ok" if ok else "fail"
    payload: dict[str, Any] = {
        "command": "build",
        "status": status,
        "preset": preset,
        "jobs": jobs,
        "config": config,
        "build_dir": str(build_dir),
        "configure_rc": configure_rc,
        "build_rc": build_rc,
        "duration_s": duration_s,
        "log": str(log_path.relative_to(REPO_ROOT)),
    }
    report_path = write_json("build", payload)

    lines = [
        f"build: {status} (preset={preset}, jobs={jobs}, {duration_s:.2f}s)",
        f"report: {report_path.relative_to(REPO_ROOT)}",
        f"log: {log_path.relative_to(REPO_ROOT)}",
    ]
    if not ok:
        lines.extend(_tail_lines(full_log, limit=4))
    return (0 if ok else 1), payload, lines


def _extract_ctest_summary(output: str, returncode: int) -> str:
    for line in output.splitlines():
        stripped = line.strip()
        if "tests passed," in stripped or "No tests were found" in stripped:
            return stripped
    return "passed" if returncode == 0 else f"failed (rc={returncode})"


def run_test(preset: str, test_filter: str | None = None) -> tuple[int, dict[str, Any], list[str]]:
    build_dir, config = load_preset_info(preset)
    if not build_dir.is_dir():
        msg = f"build directory not found: {build_dir}; run ./x build --preset {preset} first\n"
        log_path = write_log("test", msg)
        payload: dict[str, Any] = {
            "command": "test",
            "status": "fail",
            "preset": preset,
            "filter": test_filter,
            "build_dir": str(build_dir),
            "returncode": 1,
            "summary": "missing build directory",
            "duration_s": 0.0,
            "log": str(log_path.relative_to(REPO_ROOT)),
        }
        report_path = write_json("test", payload)
        lines = [
            f"test: fail (preset={preset}, missing build dir)",
            f"report: {report_path.relative_to(REPO_ROOT)}",
            f"log: {log_path.relative_to(REPO_ROOT)}",
        ]
        return 1, payload, lines

    prefix = throttle_prefix(include_ionice=False)
    ctest_cmd = [
        *prefix,
        "ctest",
        "--test-dir",
        str(build_dir),
        "--output-on-failure",
        "--no-tests=error",
        "--parallel",
        "2",
    ]
    if config:
        ctest_cmd.extend(["-C", config])
    if test_filter:
        ctest_cmd.extend(["-R", test_filter])

    start = time.monotonic()
    proc = subprocess.run(
        ctest_cmd,
        cwd=REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    duration_s = round(time.monotonic() - start, 2)
    output = f"$ {' '.join(ctest_cmd)}\n{proc.stdout or ''}"
    log_path = write_log("test", output)
    ok = proc.returncode == 0
    status = "ok" if ok else "fail"
    summary = _extract_ctest_summary(proc.stdout or "", proc.returncode)
    payload = {
        "command": "test",
        "status": status,
        "preset": preset,
        "filter": test_filter,
        "config": config,
        "build_dir": str(build_dir),
        "returncode": proc.returncode,
        "summary": summary,
        "duration_s": duration_s,
        "log": str(log_path.relative_to(REPO_ROOT)),
    }
    report_path = write_json("test", payload)

    lines = [
        f"test: {status} (preset={preset}, {summary}, {duration_s:.2f}s)",
        f"report: {report_path.relative_to(REPO_ROOT)}",
        f"log: {log_path.relative_to(REPO_ROOT)}",
    ]
    if not ok:
        lines.extend(_tail_lines(output, limit=4))
    return (0 if ok else 1), payload, lines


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


def find_react_binary(build_dir: Path, config: str | None) -> Path | None:
    return find_tool_binary(build_dir, config, "spectrae_react")


def _format_preset_line(preset: dict[str, Any]) -> str:
    ratios = {f["name"]: f.get("motion_ratio", 0.0) for f in preset.get("fixtures", [])}
    parts = [
        f"{label}={ratios[name]:.1f}x"
        for name, label in (
            ("click_120bpm", "click"),
            ("bass_drop", "bass"),
            ("pink_noise", "pink"),
            ("freq_sweep", "sweep"),
        )
        if name in ratios
    ]
    lag = preset.get("best_beat_lag", "?")
    return f"  {preset.get('id', '?')}: {preset.get('status', '?')} ({', '.join(parts)}, lag={lag})"


def run_react(
    preset: str,
    ensure_build: bool = True,
    system_name: str | None = None,
) -> tuple[int, dict[str, Any], list[str]]:
    sys_name = system_name if system_name is not None else platform.system()
    if sys_name == "Windows":
        payload: dict[str, Any] = {
            "command": "react",
            "status": "skipped",
            "preset": preset,
            "summary": "headless EGL unavailable on Windows",
            "reason": "headless EGL unavailable on Windows",
        }
        report_path = write_json("react", payload)
        return (
            0,
            payload,
            [
                "react: skipped (headless EGL unavailable on Windows)",
                f"report: {_rel_path(report_path)}",
            ],
        )

    build_dir, config = load_preset_info(preset)
    react_bin = find_react_binary(build_dir, config)
    if react_bin is None and ensure_build:
        build_rc, _bp, build_lines = run_build(preset, default_jobs())
        if build_rc != 0:
            payload = {
                "command": "react",
                "status": "fail",
                "preset": preset,
                "summary": "build failed",
            }
            report_path = write_json("react", payload)
            return (
                1,
                payload,
                ["react: fail (build failed)", f"report: {_rel_path(report_path)}", *build_lines[2:5]],
            )
        react_bin = find_react_binary(build_dir, config)

    if react_bin is None:
        msg = f"spectrae_react not found under {build_dir}; run ./x build --preset {preset} first\n"
        log_path = write_log("react", msg)
        payload = {
            "command": "react",
            "status": "fail",
            "preset": preset,
            "summary": "missing spectrae_react binary",
            "log": _rel_path(log_path),
        }
        report_path = write_json("react", payload)
        return (
            1,
            payload,
            [
                "react: fail (missing spectrae_react binary)",
                f"report: {_rel_path(report_path)}",
                f"log: {_rel_path(log_path)}",
            ],
        )

    react_out_dir = OUT_DIR / "react"
    prefix = throttle_prefix(include_ionice=False, system_name=sys_name)
    cmd = [*prefix, str(react_bin), "--out-dir", _rel_path(react_out_dir)]
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    env["EGL_LOG_LEVEL"] = "fatal"
    # Tiny targets render faster without llvmpipe's rasterizer threads; pixels are identical.
    env.setdefault("LP_NUM_THREADS", "0")

    proc = subprocess.run(
        cmd,
        cwd=REPO_ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    output = f"$ {' '.join(cmd)}\n{proc.stdout or ''}"
    log_path = write_log("react", output)

    metrics: dict[str, Any] = {}
    metrics_path = react_out_dir / "react_metrics.json"
    if metrics_path.is_file():
        try:
            metrics = json.loads(metrics_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            metrics = {}

    ok = proc.returncode == 0 and metrics.get("status") == "ok"
    status = "ok" if ok else "fail"
    presets = metrics.get("presets", [])
    max_lag = max((int(p.get("best_beat_lag", 0)) for p in presets), default=0)
    summary = (
        f"{len(presets)} presets, max_lag={max_lag}"
        if presets
        else ("passed" if ok else f"failed (rc={proc.returncode})")
    )

    payload = {
        "command": "react",
        "status": status,
        "preset": preset,
        "returncode": proc.returncode,
        "summary": summary,
        "renderer": metrics.get("renderer", ""),
        "config": metrics.get("config", {}),
        "presets": presets,
        "log": _rel_path(log_path),
    }
    report_path = write_json("react", payload)

    lines = [
        f"react: {status} ({summary})",
        f"report: {_rel_path(report_path)}",
        f"log: {_rel_path(log_path)}",
    ]
    for p in presets[:4]:
        lines.append(_format_preset_line(p))
    for p in presets:
        if p.get("filmstrip") and len(lines) < 10:
            lines.append(f"  filmstrip: {p['filmstrip']}")
    if not ok and len(lines) < 10:
        lines.extend(_tail_lines(output, limit=10 - len(lines)))
    return (0 if ok else 1), payload, lines


def extract_zip_cached(zip_path: Path, dest: Path) -> Path:
    """Extracts zip_path into dest once; reuses dest while the archive's size and mtime match."""
    stat = zip_path.stat()
    stamp = f"{zip_path.name} {stat.st_size} {stat.st_mtime_ns}\n"
    stamp_path = dest / ".spectrae-extract-stamp"
    if stamp_path.is_file() and stamp_path.read_text(encoding="utf-8") == stamp:
        return dest
    if dest.exists():
        shutil.rmtree(dest)
    dest.mkdir(parents=True)
    with zipfile.ZipFile(zip_path) as archive:
        archive.extractall(dest)
    stamp_path.write_text(stamp, encoding="utf-8")
    return dest


def _blocked_reason_counts(presets: list[dict[str, Any]]) -> list[tuple[str, int]]:
    counts: dict[str, int] = {}
    for p in presets:
        if p.get("tier") == "blocked":
            key = str(p.get("reason", "")).split(":", 1)[0] or "unknown"
            counts[key] = counts.get(key, 0) + 1
    return sorted(counts.items(), key=lambda kv: (-kv[1], kv[0]))


def run_triage(
    preset: str,
    limit: int = 0,
    seed: int = 1,
    out_path: Path | None = None,
    ensure_build: bool = True,
    system_name: str | None = None,
) -> tuple[int, dict[str, Any], list[str]]:
    sys_name = system_name if system_name is not None else platform.system()
    manifest_path = out_path if out_path is not None else OUT_DIR / "triage" / "manifest.json"
    timings_path = OUT_DIR / "triage" / "timings.json"

    def skipped(reason: str) -> tuple[int, dict[str, Any], list[str]]:
        payload: dict[str, Any] = {
            "command": "triage",
            "status": "skipped",
            "preset": preset,
            "summary": reason,
        }
        report_path = write_json("triage", payload)
        return 0, payload, [f"triage: skipped ({reason})", f"report: {_rel_path(report_path)}"]

    def failed(reason: str, extra: list[str]) -> tuple[int, dict[str, Any], list[str]]:
        payload: dict[str, Any] = {
            "command": "triage",
            "status": "fail",
            "preset": preset,
            "summary": reason,
        }
        report_path = write_json("triage", payload)
        return 1, payload, [f"triage: fail ({reason})", f"report: {_rel_path(report_path)}", *extra]

    if sys_name == "Windows":
        return skipped("headless EGL and libprojectM unavailable on Windows")

    build_dir, config = load_preset_info(preset)
    triage_bin = find_tool_binary(build_dir, config, "spectrae_triage", sys_name)
    if triage_bin is None and ensure_build:
        build_rc, _bp, build_lines = run_build(preset, default_jobs())
        if build_rc != 0:
            return failed("build failed", build_lines[2:5])
        triage_bin = find_tool_binary(build_dir, config, "spectrae_triage", sys_name)
    if triage_bin is None:
        return skipped("spectrae_triage not built (SPECTRAE_ENABLE_PROJECTM=OFF)")

    presets_zip = REPO_ROOT / "assets" / "presets.zip"
    textures_zip = REPO_ROOT / "assets" / "textures.zip"
    if not presets_zip.is_file():
        return failed(f"missing {_rel_path(presets_zip)}", [])
    cache_dir = OUT_DIR / "triage" / "cache"
    presets_dir = extract_zip_cached(presets_zip, cache_dir / "presets")
    textures_dir = (
        extract_zip_cached(textures_zip, cache_dir / "textures") if textures_zip.is_file() else None
    )

    prefix = throttle_prefix(include_ionice=False, system_name=sys_name)
    cmd = [
        *prefix,
        str(triage_bin),
        "--presets-dir",
        str(presets_dir),
        "--out",
        str(manifest_path),
        "--timings-out",
        str(timings_path),
        "--limit",
        str(limit),
        "--seed",
        str(seed),
    ]
    if textures_dir is not None:
        cmd.extend(["--textures-dir", str(textures_dir)])
    env = os.environ.copy()
    env.pop("DISPLAY", None)
    env.pop("WAYLAND_DISPLAY", None)
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    env["EGL_LOG_LEVEL"] = "fatal"
    # Tiny targets render faster without llvmpipe's rasterizer threads; pixels are identical.
    env.setdefault("LP_NUM_THREADS", "0")

    # A failed run must not leave an earlier run's outputs behind to be read as its result.
    for stale in (manifest_path, timings_path):
        if stale.is_file():
            stale.unlink()

    start = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=REPO_ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    duration_s = round(time.monotonic() - start, 2)
    output = f"$ {' '.join(cmd)}\n{proc.stdout or ''}"
    log_path = write_log("triage", output)

    manifest: dict[str, Any] = {}
    if manifest_path.is_file():
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            manifest = {}

    ok = proc.returncode == 0 and manifest.get("version") == 1
    status = "ok" if ok else "fail"
    counts = manifest.get("counts", {})
    presets = manifest.get("presets", [])
    reasons = _blocked_reason_counts(presets)
    summary = (
        f"{len(presets)} presets: tv-safe={counts.get('tv_safe', 0)}, "
        f"desktop-only={counts.get('desktop_only', 0)}, blocked={counts.get('blocked', 0)}"
        if ok
        else f"failed (rc={proc.returncode})"
    )
    payload = {
        "command": "triage",
        "status": status,
        "preset": preset,
        "limit": limit,
        "seed": seed,
        "returncode": proc.returncode,
        "summary": summary,
        "counts": counts,
        "blocked_reasons": dict(reasons),
        "duration_s": duration_s,
        "manifest": _rel_path(manifest_path),
        "timings": _rel_path(timings_path),
        "log": _rel_path(log_path),
    }
    report_path = write_json("triage", payload)

    lines = [
        f"triage: {status} ({summary}, {duration_s:.2f}s)",
        f"manifest: {_rel_path(manifest_path)} (advisory timings: {_rel_path(timings_path)})",
        f"report: {_rel_path(report_path)}",
        f"log: {_rel_path(log_path)}",
    ]
    for reason, count in reasons[:4]:
        lines.append(f"  blocked: {reason} x{count}")
    if not ok:
        lines.extend(_tail_lines(output, limit=10 - len(lines)))
    return (0 if ok else 1), payload, lines


def run_gallery(
    preset: str,
    ensure_build: bool = True,
    out_dir: Path | None = None,
    system_name: str | None = None,
) -> tuple[int, dict[str, Any], list[str]]:
    sys_name = system_name if system_name is not None else platform.system()
    build_dir, config = load_preset_info(preset)
    gallery_bin = find_tool_binary(build_dir, config, "spectrae_gallery", sys_name)
    if gallery_bin is None and ensure_build:
        build_rc, _bp, build_lines = run_build(preset, default_jobs())
        if build_rc != 0:
            payload = {
                "command": "gallery",
                "status": "fail",
                "preset": preset,
                "summary": "build failed",
            }
            report_path = write_json("gallery", payload)
            return (
                1,
                payload,
                ["gallery: fail (build failed)", f"report: {_rel_path(report_path)}", *build_lines[2:5]],
            )
        gallery_bin = find_tool_binary(build_dir, config, "spectrae_gallery", sys_name)

    if gallery_bin is None:
        msg = f"spectrae_gallery not found under {build_dir}; run ./x build --preset {preset} first\n"
        log_path = write_log("gallery", msg)
        payload = {
            "command": "gallery",
            "status": "fail",
            "preset": preset,
            "summary": "missing spectrae_gallery binary",
            "log": _rel_path(log_path),
        }
        report_path = write_json("gallery", payload)
        return (
            1,
            payload,
            [
                "gallery: fail (missing spectrae_gallery binary)",
                f"report: {_rel_path(report_path)}",
                f"log: {_rel_path(log_path)}",
            ],
        )

    gallery_out_dir = out_dir if out_dir is not None else (OUT_DIR / "gallery")
    manifest_path = gallery_out_dir / "manifest.json"
    if manifest_path.is_file():
        manifest_path.unlink()
    prefix = throttle_prefix(include_ionice=False, system_name=sys_name)
    cmd = [*prefix, str(gallery_bin), "--out-dir", _rel_path(gallery_out_dir)]
    proc = subprocess.run(
        cmd,
        cwd=REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    output = f"$ {' '.join(cmd)}\n{proc.stdout or ''}"
    log_path = write_log("gallery", output)

    manifest: dict[str, Any] = {}
    if manifest_path.is_file():
        try:
            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            manifest = {}

    ok = proc.returncode == 0 and manifest.get("status") == "ok"
    status = "ok" if ok else "fail"
    entry_count = int(manifest.get("entry_count", 0))
    violation_count = int(manifest.get("total_lint_violations", 0))
    contact_sheet = str(
        manifest.get("contact_sheet", _rel_path(gallery_out_dir / "contact_sheet.png"))
    )
    summary = (
        f"{entry_count} entries, {violation_count} violations"
        if manifest
        else ("passed" if ok else f"failed (rc={proc.returncode})")
    )

    payload = {
        "command": "gallery",
        "status": status,
        "preset": preset,
        "returncode": proc.returncode,
        "summary": summary,
        "entry_count": entry_count,
        "violation_count": violation_count,
        "contact_sheet": contact_sheet,
        "manifest": _rel_path(manifest_path),
        "log": _rel_path(log_path),
    }
    report_path = write_json("gallery", payload)

    lines = [
        f"gallery: {status} ({summary})",
        f"contact_sheet: {contact_sheet}",
        f"manifest: {_rel_path(manifest_path)}",
        f"report: {_rel_path(report_path)}",
        f"log: {_rel_path(log_path)}",
    ]
    if not ok and len(lines) < 10:
        lines.extend(_tail_lines(output, limit=10 - len(lines)))
    return (0 if ok else 1), payload, lines


ANDROID_DIR = REPO_ROOT / "hosts" / "android"
ANDROID_APK = ANDROID_DIR / "app" / "build" / "outputs" / "apk" / "debug" / "app-debug.apk"
ANDROID_NDK_VERSION = "27.1.12297006"
ANDROID_MIN_CMAKE = (3, 25)
# Must match the SDL3 pin in CMakeLists.txt: Gradle compiles SDL's Java sources from this tree.
SDL3_VERSION = "3.2.30"
SDL3_URL = f"https://github.com/libsdl-org/SDL/archive/refs/tags/release-{SDL3_VERSION}.tar.gz"
SDL3_SHA256 = "8bfb8f70a72f216dff66cde64b9d7b863d5e8aa46be7f2fd400d7f1f9baafe76"


def deps_cache_dir(env: dict[str, str] | None = None, system_name: str | None = None) -> Path:
    environ = os.environ if env is None else env
    sys_name = system_name if system_name is not None else platform.system()
    if environ.get("SPECTRAE_DEPS_CACHE"):
        return Path(environ["SPECTRAE_DEPS_CACHE"])
    if sys_name == "Windows" and environ.get("LOCALAPPDATA"):
        return Path(environ["LOCALAPPDATA"]) / "spectrae-deps"
    return Path(environ.get("HOME") or Path.home()) / ".cache" / "spectrae-deps"


def find_android_sdk(env: dict[str, str] | None = None, home: Path | None = None) -> Path | None:
    environ = os.environ if env is None else env
    home_dir = home if home is not None else Path.home()
    candidates = [environ.get("ANDROID_HOME"), environ.get("ANDROID_SDK_ROOT")]
    candidates += [str(home_dir / "Android" / "Sdk"), str(home_dir / "Library" / "Android" / "sdk")]
    for raw in candidates:
        if raw and (Path(raw) / "platforms").is_dir():
            return Path(raw)
    return None


def find_android_ndk(sdk: Path | None, env: dict[str, str] | None = None) -> Path | None:
    """The pinned NDK: from ANDROID_NDK_HOME / ANDROID_NDK_ROOT, else <sdk>/ndk/<version>."""
    environ = os.environ if env is None else env
    for key in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT"):
        raw = environ.get(key)
        if raw and Path(raw).name == ANDROID_NDK_VERSION and Path(raw).is_dir():
            return Path(raw)
    if sdk is not None and (sdk / "ndk" / ANDROID_NDK_VERSION).is_dir():
        return sdk / "ndk" / ANDROID_NDK_VERSION
    return None


def parse_cmake_version(text: str) -> tuple[int, ...] | None:
    match = re.search(r"cmake version (\d+)\.(\d+)(?:\.(\d+))?", text)
    if not match:
        return None
    return tuple(int(part) for part in match.groups(default="0"))


def find_cmake_dir(sdk: Path | None) -> tuple[Path | None, str]:
    """A CMake >= 3.25 install prefix for AGP's cmake.dir: the SDK's newest, else the one on PATH."""
    candidates: list[Path] = []
    if sdk is not None and (sdk / "cmake").is_dir():
        candidates += sorted((sdk / "cmake").iterdir(), reverse=True)
    exe = shutil.which("cmake")
    if exe:
        candidates.append(Path(exe).resolve().parent.parent)
    for prefix in candidates:
        binary = prefix / "bin" / ("cmake.exe" if platform.system() == "Windows" else "cmake")
        if not binary.is_file():
            continue
        ok, first_line = probe_cmd([str(binary), "--version"])
        version = parse_cmake_version(first_line) if ok else None
        if version is not None and version[:2] >= ANDROID_MIN_CMAKE:
            return prefix, ".".join(str(v) for v in version)
    return None, ""


def ensure_local_properties(path: Path, sdk: Path, cmake_dir: Path) -> None:
    """Adds sdk.dir and cmake.dir to Gradle's local.properties, keeping any value already there."""
    lines = path.read_text(encoding="utf-8").splitlines() if path.is_file() else []
    keys = {line.split("=", 1)[0].strip() for line in lines if "=" in line and not line.startswith("#")}
    wanted = {"sdk.dir": sdk, "cmake.dir": cmake_dir}
    added = [f"{key}={value.as_posix()}" for key, value in wanted.items() if key not in keys]
    if added or not path.is_file():
        path.write_text("\n".join([*lines, *added]) + "\n", encoding="utf-8")


def ensure_sdl3_source(cache: Path) -> Path:
    """The SDL3 source tree shared with CMake's FetchContent, downloaded when missing."""
    target = cache / f"sdl3-{SDL3_VERSION}-src"
    if (target / "android-project").is_dir() and (target / "CMakeLists.txt").is_file():
        return target
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        archive = Path(tmp) / "sdl3.tar.gz"
        with urllib.request.urlopen(SDL3_URL, timeout=120) as response:
            archive.write_bytes(response.read())
        digest = hashlib.sha256(archive.read_bytes()).hexdigest()
        if digest != SDL3_SHA256:
            raise RuntimeError(f"SDL3 archive checksum mismatch: {digest}")
        extract_dir = Path(tmp) / "src"
        with tarfile.open(archive) as tar:
            tar.extractall(extract_dir, filter="data")
        roots = [p for p in extract_dir.iterdir() if p.is_dir()]
        if len(roots) != 1:
            raise RuntimeError("unexpected SDL3 archive layout")
        if target.exists():
            shutil.rmtree(target)
        roots[0].rename(target)
    return target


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


def gradle_command(jobs: int, cache: Path, system_name: str | None = None) -> list[str]:
    sys_name = system_name if system_name is not None else platform.system()
    wrapper = ANDROID_DIR / ("gradlew.bat" if sys_name == "Windows" else "gradlew")
    return [
        str(wrapper),
        "--no-daemon",
        f"--max-workers={jobs}",
        "--console=plain",
        f"-Pspectrae.depsCache={cache.as_posix()}",
        f"-Pspectrae.jobs={jobs}",
        "assembleDebug",
    ]


def run_android(jobs: int) -> tuple[int, dict[str, Any], list[str]]:
    jobs = max(1, jobs)
    sdk = find_android_sdk()
    ndk = find_android_ndk(sdk)
    cmake_dir, cmake_version = find_cmake_dir(sdk)
    cache = deps_cache_dir()
    payload: dict[str, Any] = {
        "command": "android",
        "status": "fail",
        "abi": "arm64-v8a",
        "variant": "debug",
        "jobs": jobs,
        "sdk": str(sdk) if sdk else None,
        "ndk": str(ndk) if ndk else None,
        "cmake_dir": str(cmake_dir) if cmake_dir else None,
        "cmake_version": cmake_version or None,
        "deps_cache": str(cache),
        "apk": None,
        "apk_bytes": None,
        "gradle_rc": None,
        "duration_s": 0.0,
        "error": None,
    }

    missing: list[str] = []
    if sdk is None:
        missing.append("Android SDK not found: set ANDROID_HOME (default ~/Android/Sdk)")
    if ndk is None:
        missing.append(
            f"NDK {ANDROID_NDK_VERSION} not found: sdkmanager 'ndk;{ANDROID_NDK_VERSION}'"
        )
    if cmake_dir is None:
        missing.append("CMake >= 3.25 not found: sudo apt install -y cmake (or sdkmanager)")
    if shutil.which("java") is None and not os.environ.get("JAVA_HOME"):
        missing.append("JDK 17 not found: sudo apt install -y openjdk-17-jdk-headless")
    if missing:
        payload["error"] = "; ".join(missing)
        report_path = write_json("android", payload)
        return 1, payload, [
            "android: fail (missing toolchain)",
            f"report: {_rel_path(report_path)}",
            *missing[:8],
        ]

    assert sdk is not None and cmake_dir is not None
    env = os.environ.copy()
    env["ANDROID_HOME"] = str(sdk)
    env["CMAKE_BUILD_PARALLEL_LEVEL"] = str(jobs)
    cmd = [*throttle_prefix(include_ionice=True), *gradle_command(jobs, cache)]
    start = time.monotonic()
    log = ""
    with acquire_build_lock():
        try:
            ensure_sdl3_source(cache)
            ensure_local_properties(ANDROID_DIR / "local.properties", sdk, cmake_dir)
            if ANDROID_APK.exists():
                ANDROID_APK.unlink()
            proc = subprocess.run(
                cmd,
                cwd=ANDROID_DIR,
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                check=False,
            )
            payload["gradle_rc"] = proc.returncode
            log = f"$ {' '.join(cmd)}\n{proc.stdout or ''}"
        except (OSError, RuntimeError, tarfile.TarError) as exc:
            payload["error"] = str(exc)
            log = f"error: {exc}\n"

    payload["duration_s"] = round(time.monotonic() - start, 2)
    log_path = write_log("android", log)
    payload["log"] = _rel_path(log_path)
    ok = payload["gradle_rc"] == 0 and ANDROID_APK.is_file()
    if ok:
        apk_error = check_apk(ANDROID_APK, find_zipalign(sdk), payload)
        if apk_error:
            ok = False
            payload["error"] = apk_error
    if ok:
        payload["apk"] = _rel_path(ANDROID_APK)
        payload["apk_bytes"] = ANDROID_APK.stat().st_size
        payload["status"] = "ok"
    elif payload["gradle_rc"] == 0 and not payload["error"]:
        payload["error"] = "gradle succeeded but produced no APK"
    report_path = write_json("android", payload)

    if ok:
        size_mb = payload["apk_bytes"] / (1024 * 1024)
        lines = [
            f"android: ok (arm64-v8a debug APK, {size_mb:.1f} MiB, jobs={jobs}, "
            f"{payload['duration_s']:.2f}s)",
            f"apk: {payload['apk']}",
        ]
    else:
        lines = [f"android: fail ({payload['error'] or 'gradle rc=' + str(payload['gradle_rc'])})"]
    lines += [f"report: {_rel_path(report_path)}", f"log: {_rel_path(log_path)}"]
    if not ok:
        failure_lines = [
            line
            for line in log.splitlines()
            if re.search(r"error|FAILED|What went wrong|undefined", line, re.IGNORECASE)
        ]
        lines += (failure_lines or _tail_lines(log, limit=6))[: 10 - len(lines)]
    return (0 if ok else 1), payload, lines


def default_android_jobs(cpu_count: int | None = None) -> int:
    """Gradle workers and native jobs: 2, since Gradle and the Kotlin daemon also need CPU."""
    return min(2, default_jobs(cpu_count))


def cmd_android(args: argparse.Namespace) -> int:
    jobs = args.jobs if args.jobs is not None else default_android_jobs()
    rc, _payload, lines = run_android(jobs)
    emit_summary(lines)
    return rc


def cmd_build(args: argparse.Namespace) -> int:
    preset = args.preset or default_preset()
    jobs = args.jobs if args.jobs is not None else default_jobs()
    rc, _payload, lines = run_build(preset, jobs)
    emit_summary(lines)
    return rc


def cmd_test(args: argparse.Namespace) -> int:
    preset = args.preset or default_preset()
    rc, _payload, lines = run_test(preset, args.filter)
    emit_summary(lines)
    return rc


def cmd_gallery(args: argparse.Namespace) -> int:
    preset = args.preset or default_preset()
    out_dir = Path(args.out_dir) if args.out_dir else None
    rc, _payload, lines = run_gallery(preset, out_dir=out_dir)
    emit_summary(lines)
    return rc


def cmd_react(args: argparse.Namespace) -> int:
    preset = args.preset or default_preset()
    rc, _payload, lines = run_react(preset)
    emit_summary(lines)
    return rc


def cmd_triage(args: argparse.Namespace) -> int:
    preset = args.preset or default_preset()
    out_path = Path(args.out).resolve() if args.out else None
    rc, _payload, lines = run_triage(preset, args.limit, args.seed, out_path)
    emit_summary(lines)
    return rc


def cmd_format(args: argparse.Namespace) -> int:
    rc, _payload, lines = run_format(fix=args.fix, skip_missing_on_windows=False)
    emit_summary(lines)
    return rc


def cmd_check(_args: argparse.Namespace) -> int:
    results: list[dict[str, Any]] = []

    violations = scan_dependencies(REPO_ROOT)
    results.append(
        {
            "step": "lint-deps",
            "status": "ok" if not violations else "fail",
            "detail": f"{len(violations)} violations",
        }
    )

    format_rc, format_payload, format_lines = run_format(fix=False)
    results.append(
        {
            "step": "format",
            "status": format_payload["status"],
            "detail": format_payload["summary"],
        }
    )

    tools_ok, tools_detail = run_tool_unit_tests()
    results.append(
        {
            "step": "tool-tests",
            "status": "ok" if tools_ok else "fail",
            "detail": tools_detail,
        }
    )

    preset = default_preset()
    jobs = default_jobs()
    build_rc, build_payload, build_lines = run_build(preset, jobs)
    results.append(
        {
            "step": "build",
            "status": build_payload["status"],
            "detail": f"{preset} -j{jobs} ({build_payload['duration_s']:.2f}s)",
        }
    )

    test_lines: list[str] = []
    if build_rc == 0:
        test_rc, test_payload, test_lines = run_test(preset, None)
        results.append(
            {
                "step": "test",
                "status": test_payload["status"],
                "detail": test_payload["summary"],
            }
        )
    else:
        test_rc = 1
        results.append(
            {
                "step": "test",
                "status": "skipped",
                "detail": "build failed",
            }
        )

    react_lines: list[str] = []
    if build_rc == 0:
        react_rc, react_payload, react_lines = run_react(preset, ensure_build=False)
        results.append(
            {
                "step": "react",
                "status": react_payload["status"],
                "detail": react_payload["summary"],
            }
        )
    else:
        react_rc = 1
        results.append(
            {
                "step": "react",
                "status": "skipped",
                "detail": "build failed",
            }
        )

    gallery_lines: list[str] = []
    if build_rc == 0:
        gallery_rc, gallery_payload, gallery_lines = run_gallery(preset, ensure_build=False)
        results.append(
            {
                "step": "gallery",
                "status": gallery_payload["status"],
                "detail": gallery_payload["summary"],
            }
        )
    else:
        gallery_rc = 1
        results.append(
            {
                "step": "gallery",
                "status": "skipped",
                "detail": "build failed",
            }
        )

    failed = [r for r in results if r["status"] == "fail"]
    status = "ok" if not failed else "fail"
    report_path = write_json(
        "check",
        {
            "command": "check",
            "status": status,
            "steps": results,
        },
    )

    lines = [
        f"check: {status} ({len(failed)} failed)",
        f"report: {report_path.relative_to(REPO_ROOT)}",
    ]
    for r in results[:7]:
        lines.append(f"  {r['step']}: {r['status']} ({r['detail']})")
    gallery_fail_tail: list[str] = []
    if gallery_rc != 0:
        gallery_fail_tail = [
            line for line in gallery_lines if line.lstrip().startswith("FAIL [")
        ]
        if not gallery_fail_tail:
            gallery_fail_tail = [
                line for line in gallery_lines[5:] if not line.lstrip().startswith("$ ")
            ] or gallery_lines[3:]

    format_fail_tail: list[str] = []
    if format_rc != 0:
        format_fail_tail = [
            line for line in format_lines[2:] if not line.startswith("log: ")
        ] or format_lines[1:]

    tail_source = (
        build_lines[3:]
        if build_rc != 0
        else (
            test_lines[3:]
            if test_rc != 0
            else (
                react_lines[3:]
                if react_rc != 0
                else (gallery_fail_tail if gallery_rc != 0 else format_fail_tail)
            )
        )
    )
    if tail_source and len(lines) < 10:
        lines.extend(tail_source[: 10 - len(lines)])
    emit_summary(lines)
    return 0 if not failed else 1


def cmd_stub(name: str, milestone: str) -> int:
    report_path = write_json(
        name,
        {
            "command": name,
            "status": "not_implemented",
            "milestone": milestone,
        },
    )
    emit_summary(
        [
            f"{name}: not implemented yet (scheduled for {milestone})",
            f"report: {report_path.relative_to(REPO_ROOT)}",
        ]
    )
    return 2


def _non_negative_int(text: str) -> int:
    try:
        value = int(text)
    except ValueError:
        raise argparse.ArgumentTypeError(f"expected an integer, got {text!r}") from None
    if value < 0:
        raise argparse.ArgumentTypeError(f"must be >= 0, got {value}")
    return value


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="./x", description="Spectrae build and verification CLI")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("doctor", help="Verify pinned toolchains and print fix hints")

    p_lint = sub.add_parser("lint-deps", help="Verify module dependency boundaries")
    p_lint.add_argument("--root", help="Optional root directory to scan (used by tests)")

    p_format = sub.add_parser("format", help="Verify or apply clang-format formatting")
    p_format.add_argument(
        "--fix", action="store_true", help="Format C/C++ files in-place using .clang-format"
    )

    sub.add_parser("check", help="Run the local PR verification gate")

    p_build = sub.add_parser("build", help="Build C++ targets via CMakePresets.json")
    p_build.add_argument("--preset", help="CMake configure/build preset name")
    p_build.add_argument("--jobs", type=int, help="Parallel compile jobs (default: throttled)")

    p_test = sub.add_parser("test", help="Run C++ unit and contract tests via CTest")
    p_test.add_argument("--preset", help="CMake preset name")
    p_test.add_argument("--filter", help="CTest regex filter (-R)")

    p_gallery = sub.add_parser("gallery", help="Render headless UI gallery and layout lints")
    p_gallery.add_argument("--preset", help="CMake preset name")
    p_gallery.add_argument("--out-dir", help="Optional output directory (default: out/gallery)")
    p_react = sub.add_parser("react", help="Run headless audio-reactivity checks")
    p_react.add_argument("--preset", help="CMake preset name")
    p_triage = sub.add_parser("triage", help="Render assets/presets.zip and write a tiered manifest")
    p_triage.add_argument("--preset", help="CMake preset name")
    p_triage.add_argument(
        "--limit", type=_non_negative_int, default=0, help="Presets to sample (0 = all)"
    )
    p_triage.add_argument(
        "--seed", type=_non_negative_int, default=1, help="Sampling seed used with --limit"
    )
    p_triage.add_argument("--out", help="Manifest path (default: out/triage/manifest.json)")
    p_android = sub.add_parser("android", help="Build the arm64-v8a debug APK (hosts/android)")
    p_android.add_argument("--jobs", type=int, help="Native compile jobs and Gradle workers")
    sub.add_parser("hw", help="Run batched wireless ADB hardware selftests (M4)")
    sub.add_parser("dev", help="Developer device convenience helpers (M4)")
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command == "doctor":
        return cmd_doctor(args)
    if args.command == "lint-deps":
        return cmd_lint_deps(args)
    if args.command == "format":
        return cmd_format(args)
    if args.command == "check":
        return cmd_check(args)
    if args.command == "build":
        return cmd_build(args)
    if args.command == "test":
        return cmd_test(args)
    if args.command == "gallery":
        return cmd_gallery(args)
    if args.command == "react":
        return cmd_react(args)
    if args.command == "triage":
        return cmd_triage(args)
    if args.command == "android":
        return cmd_android(args)

    milestones = {
        "hw": "M4",
        "dev": "M4",
    }
    return cmd_stub(args.command, milestones[args.command])


if __name__ == "__main__":
    raise SystemExit(main())
