"""`./x gallery`: headless UI gallery and layout lints."""

from __future__ import annotations

import argparse
import json
import platform
import subprocess
from pathlib import Path
from typing import Any

from xlib import build, common, procutil


def run_gallery(
    preset: str,
    ensure_build: bool = True,
    out_dir: Path | None = None,
    system_name: str | None = None,
    lint_only: bool = False,
) -> tuple[int, dict[str, Any], list[str]]:
    sys_name = system_name if system_name is not None else platform.system()
    build_dir, config = build.load_preset_info(preset)
    gallery_bin = build.find_tool_binary(build_dir, config, "spectrae_gallery", sys_name)
    if gallery_bin is None and ensure_build:
        build_rc, _bp, build_lines = build.run_build(preset, procutil.default_jobs())
        if build_rc != 0:
            payload = {
                "command": "gallery",
                "status": "fail",
                "preset": preset,
                "summary": "build failed",
            }
            report_path = common.write_json("gallery", payload)
            return (
                1,
                payload,
                ["gallery: fail (build failed)", f"report: {common.rel_path(report_path)}", *build_lines[2:5]],
            )
        gallery_bin = build.find_tool_binary(build_dir, config, "spectrae_gallery", sys_name)

    if gallery_bin is None:
        msg = f"spectrae_gallery not found under {build_dir}; run ./x build --preset {preset} first\n"
        log_path = common.write_log("gallery", msg)
        payload = {
            "command": "gallery",
            "status": "fail",
            "preset": preset,
            "summary": "missing spectrae_gallery binary",
            "log": common.rel_path(log_path),
        }
        report_path = common.write_json("gallery", payload)
        return (
            1,
            payload,
            [
                "gallery: fail (missing spectrae_gallery binary)",
                f"report: {common.rel_path(report_path)}",
                f"log: {common.rel_path(log_path)}",
            ],
        )

    # Apart from the pictures, so a manifest never describes those of an earlier run.
    default_out_dir = common.OUT_DIR / ("gallery_lint" if lint_only else "gallery")
    gallery_out_dir = out_dir if out_dir is not None else default_out_dir
    manifest_path = gallery_out_dir / "manifest.json"
    if manifest_path.is_file():
        manifest_path.unlink()
    prefix = procutil.throttle_prefix(include_ionice=False, system_name=sys_name)
    cmd = [
        *prefix,
        str(gallery_bin),
        "--out-dir",
        common.rel_path(gallery_out_dir),
        "--jobs",
        str(procutil.default_jobs()),
        *(["--lint-only"] if lint_only else []),
    ]
    proc = subprocess.run(
        cmd,
        cwd=common.REPO_ROOT,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    output = f"$ {' '.join(cmd)}\n{proc.stdout or ''}"
    log_path = common.write_log("gallery", output)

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
        manifest.get("contact_sheet", common.rel_path(gallery_out_dir / "contact_sheet.png"))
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
        "manifest": common.rel_path(manifest_path),
        "log": common.rel_path(log_path),
    }
    report_path = common.write_json("gallery", payload)

    lines = [
        f"gallery: {status} ({summary})",
        f"contact_sheet: {contact_sheet or 'none, ./x gallery draws the pictures'}",
        f"manifest: {common.rel_path(manifest_path)}",
        f"report: {common.rel_path(report_path)}",
        f"log: {common.rel_path(log_path)}",
    ]
    if not ok and len(lines) < 10:
        lines.extend(common.tail_lines(output, limit=10 - len(lines)))
    return (0 if ok else 1), payload, lines


def cmd_gallery(args: argparse.Namespace) -> int:
    preset = args.preset or build.default_preset()
    out_dir = Path(args.out_dir) if args.out_dir else None
    rc, _payload, lines = run_gallery(preset, out_dir=out_dir)
    common.emit_summary(lines)
    return rc
