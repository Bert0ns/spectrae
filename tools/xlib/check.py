"""`./x check`: the local PR gate."""

from __future__ import annotations

import argparse
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from typing import Any

from xlib import build, common, format_check, gallery, lint_deps, procutil, react, test


def run_tool_unit_tests() -> tuple[bool, str]:
    test_dir = common.REPO_ROOT / "tests" / "tools"
    if not test_dir.is_dir():
        return True, "no python tool tests"
    proc = subprocess.run(
        [sys.executable, "-m", "unittest", "discover", "-s", str(test_dir), "-p", "test_*.py"],
        cwd=common.REPO_ROOT,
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

    def add(step: str, status: str, detail: str) -> None:
        results.append({"step": step, "status": status, "detail": detail})

    violations = lint_deps.scan_dependencies(common.REPO_ROOT)
    add("lint-deps", "ok" if not violations else "fail", f"{len(violations)} violations")

    preset = build.default_preset()
    jobs = procutil.default_jobs()
    test_rc = react_rc = gallery_rc = 1
    test_lines: list[str] = []
    react_lines: list[str] = []
    gallery_lines: list[str] = []
    # These need one core each, so they run beside the steps that use the others.
    with ThreadPoolExecutor() as pool:
        format_run = pool.submit(format_check.run_format, fix=False)
        tools_run = pool.submit(run_tool_unit_tests)
        build_rc, build_payload, build_lines = build.run_build(preset, jobs)
        format_rc, format_payload, format_lines = format_run.result()
        tools_ok, tools_detail = tools_run.result()

        add("format", format_payload["status"], format_payload["summary"])
        add("tool-tests", "ok" if tools_ok else "fail", tools_detail)
        build_detail = f"{preset} -j{jobs} ({build_payload['duration_s']:.2f}s)"
        add("build", build_payload["status"], build_detail)

        if build_rc == 0:
            react_run = pool.submit(react.run_react, preset, ensure_build=False)
            test_rc, test_payload, test_lines = test.run_test(preset, None)
            react_rc, react_payload, react_lines = react_run.result()
            # Only the lints: nothing here compares the pictures, and the rendering tests already
            # draw every scene.
            gallery_rc, gallery_payload, gallery_lines = gallery.run_gallery(
                preset, ensure_build=False, lint_only=True
            )
            add("test", test_payload["status"], test_payload["summary"])
            add("react", react_payload["status"], react_payload["summary"])
            add("gallery", gallery_payload["status"], gallery_payload["summary"])
        else:
            for step in ("test", "react", "gallery"):
                add(step, "skipped", "build failed")

    failed = [r for r in results if r["status"] == "fail"]
    status = "ok" if not failed else "fail"
    report_path = common.write_json(
        "check",
        {
            "command": "check",
            "status": status,
            "steps": results,
        },
    )

    lines = [
        f"check: {status} ({len(failed)} failed)",
        f"report: {report_path.relative_to(common.REPO_ROOT)}",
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
    common.emit_summary(lines)
    return 0 if not failed else 1
