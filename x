#!/usr/bin/env python3
"""Spectrae single CLI entrypoint.

Every command prints at most 10 summary lines to stdout and writes detailed
structured results to out/<command>.json.
"""

from __future__ import annotations

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parent
OUT_DIR = REPO_ROOT / "out"

# Allowed internal module dependencies (enforced by `./x lint-deps`).
ALLOWED_DEPS: dict[str, set[str]] = {
    "core": set(),
    "ports": {"core"},
    "app": {"core", "ports"},
    "adapters": {"core", "ports"},
    "ui": {"core", "ports", "app"},
    "tools": {"core", "ports", "app", "adapters"},
    "hosts": {"core", "ports", "app", "adapters", "ui"},
}

TRACKED_MODULES = set(ALLOWED_DEPS.keys())
CPP_EXTENSIONS = {".h", ".hh", ".hpp", ".hxx", ".c", ".cc", ".cpp", ".cxx", ".mm"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[">]')
PROJECTM_RE = re.compile(r"(^|/|\\)projectM(-4)?(/|\\|$)|^projectm\.h$", re.IGNORECASE)
TARGET_LINK_RE = re.compile(r"target_link_libraries\s*\(([^)]*)\)", re.DOTALL | re.IGNORECASE)
CMAKE_TARGET_TOKEN_RE = re.compile(r"\bspectrae_([a-z0-9_]+)\b")


def write_json(name: str, payload: dict[str, Any]) -> Path:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / f"{name}.json"
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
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
        ("vcpkg", ["vcpkg", "version"], False, "git clone https://github.com/microsoft/vcpkg ~/vcpkg && ~/vcpkg/bootstrap-vcpkg.sh"),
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
        pulse_ok = probe_header(["/usr/include/pulse/simple.h"])
        add_check(
            "libpulse-dev",
            False,
            pulse_ok,
            "pulse/simple.h found" if pulse_ok else "missing pulse/simple.h",
            "sudo apt install -y libpulse-dev",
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


def scan_dependencies(root: Path) -> list[dict[str, Any]]:
    violations: list[dict[str, Any]] = []

    for mod in sorted(TRACKED_MODULES):
        mod_dir = root / mod
        if not mod_dir.is_dir():
            continue

        for file_path in sorted(mod_dir.rglob("*")):
            if not file_path.is_file():
                continue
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
                                "file": str(rel),
                                "line": lineno,
                                "rule": "projectm-isolation",
                                "message": f"projectM header '{inc}' is forbidden outside adapters/engine_projectm",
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
                                    "file": str(rel),
                                    "line": lineno,
                                    "rule": "no-cross-adapter",
                                    "message": f"adapter '{src_adapter}' cannot include '{inc}'",
                                }
                            )
                        continue

                    if dst_mod not in ALLOWED_DEPS[src_mod]:
                        violations.append(
                            {
                                "file": str(rel),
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
                                "file": str(rel),
                                "line": text[: block.start()].count("\n") + 1,
                                "rule": "projectm-isolation",
                                "message": "linking projectM is forbidden outside adapters/engine_projectm",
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
                                    "file": str(rel),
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

    tools_ok, tools_detail = run_tool_unit_tests()
    results.append(
        {
            "step": "tool-tests",
            "status": "ok" if tools_ok else "fail",
            "detail": tools_detail,
        }
    )

    has_cmake = (REPO_ROOT / "CMakePresets.json").exists()
    for step in ("build", "test", "gallery", "react"):
        results.append(
            {
                "step": step,
                "status": "pending" if not has_cmake else "skipped",
                "detail": "awaiting M1 CMakePresets.json scaffold" if not has_cmake else "run directly",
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


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="./x", description="Spectrae build and verification CLI")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("doctor", help="Verify pinned toolchains and print fix hints")

    p_lint = sub.add_parser("lint-deps", help="Verify module dependency boundaries")
    p_lint.add_argument("--root", help="Optional root directory to scan (used by tests)")

    sub.add_parser("check", help="Run the local PR verification gate")
    sub.add_parser("build", help="Build C++ targets via CMakePresets.json (M1)")
    sub.add_parser("test", help="Run C++ unit and contract tests (M1)")
    sub.add_parser("gallery", help="Render headless UI gallery and layout lints (M1)")
    sub.add_parser("react", help="Run headless audio-reactivity checks (M1)")
    sub.add_parser("android", help="Build Android/Fire TV APK (M4)")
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
    if args.command == "check":
        return cmd_check(args)

    milestones = {
        "build": "M1",
        "test": "M1",
        "gallery": "M1",
        "react": "M1",
        "android": "M4",
        "hw": "M4",
        "dev": "M4",
    }
    return cmd_stub(args.command, milestones[args.command])


if __name__ == "__main__":
    raise SystemExit(main())
