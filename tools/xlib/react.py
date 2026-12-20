"""`./x react`: headless audio reactivity and frame sanity."""

from __future__ import annotations

import argparse
import json
import platform
import subprocess
from pathlib import Path
from typing import Any

from xlib import build, common, procutil


def find_react_binary(build_dir: Path, config: str | None) -> Path | None:
    return build.find_tool_binary(build_dir, config, "spectrae_react")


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
    bass_reaction: int = 100,
    presets_csv: str | None = None,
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
        report_path = common.write_json("react", payload)
        return (
            0,
            payload,
            [
                "react: skipped (headless EGL unavailable on Windows)",
                f"report: {common.rel_path(report_path)}",
            ],
        )

    build_dir, config = build.load_preset_info(preset)
    react_bin = find_react_binary(build_dir, config)
    if react_bin is None and ensure_build:
        build_rc, _bp, build_lines = build.run_build(preset, procutil.default_jobs())
        if build_rc != 0:
            payload = {
                "command": "react",
                "status": "fail",
                "preset": preset,
                "summary": "build failed",
            }
            report_path = common.write_json("react", payload)
            return (
                1,
                payload,
                ["react: fail (build failed)", f"report: {common.rel_path(report_path)}", *build_lines[2:5]],
            )
        react_bin = find_react_binary(build_dir, config)

    if react_bin is None:
        msg = f"spectrae_react not found under {build_dir}; run ./x build --preset {preset} first\n"
        log_path = common.write_log("react", msg)
        payload = {
            "command": "react",
            "status": "fail",
            "preset": preset,
            "summary": "missing spectrae_react binary",
            "log": common.rel_path(log_path),
        }
        report_path = common.write_json("react", payload)
        return (
            1,
            payload,
            [
                "react: fail (missing spectrae_react binary)",
                f"report: {common.rel_path(report_path)}",
                f"log: {common.rel_path(log_path)}",
            ],
        )

    react_out_dir = common.OUT_DIR / "react"
    prefix = procutil.throttle_prefix(include_ionice=False, system_name=sys_name)
    cmd = [*prefix, str(react_bin), "--out-dir", common.rel_path(react_out_dir)]
    if bass_reaction != 100:
        cmd += ["--bass-reaction", str(bass_reaction)]
    if presets_csv:
        cmd += ["--presets", presets_csv]
    env = procutil.headless_gl_env()

    proc = subprocess.run(
        cmd,
        cwd=common.REPO_ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    output = f"$ {' '.join(cmd)}\n{proc.stdout or ''}"
    log_path = common.write_log("react", output)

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
        "log": common.rel_path(log_path),
    }
    report_path = common.write_json("react", payload)

    lines = [
        f"react: {status} ({summary})",
        f"report: {common.rel_path(report_path)}",
        f"log: {common.rel_path(log_path)}",
    ]
    for p in presets[:4]:
        lines.append(_format_preset_line(p))
    for p in presets:
        if p.get("filmstrip") and len(lines) < 10:
            lines.append(f"  filmstrip: {p['filmstrip']}")
    if not ok and len(lines) < 10:
        lines.extend(common.tail_lines(output, limit=10 - len(lines)))
    return (0 if ok else 1), payload, lines


def cmd_react(args: argparse.Namespace) -> int:
    preset = args.preset or build.default_preset()
    rc, _payload, lines = run_react(
        preset, bass_reaction=args.bass_reaction, presets_csv=args.presets
    )
    common.emit_summary(lines)
    return rc
