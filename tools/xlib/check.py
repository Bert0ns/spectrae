"""`./x check`: the local PR gate."""

from __future__ import annotations

import argparse
import subprocess
import sys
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

    violations = lint_deps.scan_dependencies(common.REPO_ROOT)
    results.append(
        {
            "step": "lint-deps",
            "status": "ok" if not violations else "fail",
            "detail": f"{len(violations)} violations",
        }
    )

    format_rc, format_payload, format_lines = format_check.run_format(fix=False)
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

    preset = build.default_preset()
    jobs = procutil.default_jobs()
    build_rc, build_payload, build_lines = build.run_build(preset, jobs)
    results.append(
        {
            "step": "build",
            "status": build_payload["status"],
            "detail": f"{preset} -j{jobs} ({build_payload['duration_s']:.2f}s)",
        }
    )

    test_lines: list[str] = []
    if build_rc == 0:
        test_rc, test_payload, test_lines = test.run_test(preset, None)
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
        react_rc, react_payload, react_lines = react.run_react(preset, ensure_build=False)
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
        gallery_rc, gallery_payload, gallery_lines = gallery.run_gallery(preset, ensure_build=False)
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
