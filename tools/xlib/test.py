"""`./x test`: unit and contract tests via CTest."""

from __future__ import annotations

import argparse
import subprocess
import time
from typing import Any

from xlib import build, common, procutil


def _extract_ctest_summary(output: str, returncode: int) -> str:
    for line in output.splitlines():
        stripped = line.strip()
        if "tests passed," in stripped or "No tests were found" in stripped:
            return stripped
    return "passed" if returncode == 0 else f"failed (rc={returncode})"


def run_test(preset: str, test_filter: str | None = None) -> tuple[int, dict[str, Any], list[str]]:
    build_dir, config = build.load_preset_info(preset)
    if not build_dir.is_dir():
        msg = f"build directory not found: {build_dir}; run ./x build --preset {preset} first\n"
        log_path = common.write_log("test", msg)
        payload: dict[str, Any] = {
            "command": "test",
            "status": "fail",
            "preset": preset,
            "filter": test_filter,
            "build_dir": str(build_dir),
            "returncode": 1,
            "summary": "missing build directory",
            "duration_s": 0.0,
            "log": str(log_path.relative_to(common.REPO_ROOT)),
        }
        report_path = common.write_json("test", payload)
        lines = [
            f"test: fail (preset={preset}, missing build dir)",
            f"report: {report_path.relative_to(common.REPO_ROOT)}",
            f"log: {log_path.relative_to(common.REPO_ROOT)}",
        ]
        return 1, payload, lines

    prefix = procutil.throttle_prefix(include_ionice=False)
    ctest_cmd = [
        *prefix,
        "ctest",
        "--test-dir",
        str(build_dir),
        "--output-on-failure",
        "--no-tests=error",
        "--parallel",
        str(min(4, procutil.default_jobs())),
        # Names a hung test instead of waiting for CTest's default of 25 minutes.
        "--timeout",
        "300",
    ]
    if config:
        ctest_cmd.extend(["-C", config])
    if test_filter:
        ctest_cmd.extend(["-R", test_filter])

    start = time.monotonic()
    proc = subprocess.run(
        ctest_cmd,
        cwd=common.REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    duration_s = round(time.monotonic() - start, 2)
    output = f"$ {' '.join(ctest_cmd)}\n{proc.stdout or ''}"
    log_path = common.write_log("test", output)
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
        "log": str(log_path.relative_to(common.REPO_ROOT)),
    }
    report_path = common.write_json("test", payload)

    lines = [
        f"test: {status} (preset={preset}, {summary}, {duration_s:.2f}s)",
        f"report: {report_path.relative_to(common.REPO_ROOT)}",
        f"log: {log_path.relative_to(common.REPO_ROOT)}",
    ]
    if not ok:
        lines.extend(common.tail_lines(output, limit=4))
    return (0 if ok else 1), payload, lines


def cmd_test(args: argparse.Namespace) -> int:
    preset = args.preset or build.default_preset()
    rc, _payload, lines = run_test(preset, args.filter)
    common.emit_summary(lines)
    return rc
