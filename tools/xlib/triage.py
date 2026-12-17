"""`./x triage`: render the preset archive into a tiered manifest."""

from __future__ import annotations

import argparse
import json
import platform
import shutil
import subprocess
import time
import zipfile
from pathlib import Path
from typing import Any

from xlib import build, common, procutil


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
    flashes: bool = False,
    ensure_build: bool = True,
    system_name: str | None = None,
) -> tuple[int, dict[str, Any], list[str]]:
    sys_name = system_name if system_name is not None else platform.system()
    manifest_path = out_path if out_path is not None else common.OUT_DIR / "triage" / "manifest.json"
    timings_path = common.OUT_DIR / "triage" / "timings.json"

    def skipped(reason: str) -> tuple[int, dict[str, Any], list[str]]:
        payload: dict[str, Any] = {
            "command": "triage",
            "status": "skipped",
            "preset": preset,
            "summary": reason,
        }
        report_path = common.write_json("triage", payload)
        return 0, payload, [f"triage: skipped ({reason})", f"report: {common.rel_path(report_path)}"]

    def failed(reason: str, extra: list[str]) -> tuple[int, dict[str, Any], list[str]]:
        payload: dict[str, Any] = {
            "command": "triage",
            "status": "fail",
            "preset": preset,
            "summary": reason,
        }
        report_path = common.write_json("triage", payload)
        return 1, payload, [f"triage: fail ({reason})", f"report: {common.rel_path(report_path)}", *extra]

    if sys_name == "Windows":
        return skipped("headless EGL and libprojectM unavailable on Windows")

    build_dir, config = build.load_preset_info(preset)
    triage_bin = build.find_tool_binary(build_dir, config, "spectrae_triage", sys_name)
    if triage_bin is None and ensure_build:
        build_rc, _bp, build_lines = build.run_build(preset, procutil.default_jobs())
        if build_rc != 0:
            return failed("build failed", build_lines[2:5])
        triage_bin = build.find_tool_binary(build_dir, config, "spectrae_triage", sys_name)
    if triage_bin is None:
        return skipped("spectrae_triage not built (SPECTRAE_ENABLE_PROJECTM=OFF)")

    presets_zip = common.REPO_ROOT / "assets" / "presets.zip"
    textures_zip = common.REPO_ROOT / "assets" / "textures.zip"
    if not presets_zip.is_file():
        return failed(f"missing {common.rel_path(presets_zip)}", [])
    cache_dir = common.OUT_DIR / "triage" / "cache"
    presets_dir = extract_zip_cached(presets_zip, cache_dir / "presets")
    textures_dir = (
        extract_zip_cached(textures_zip, cache_dir / "textures") if textures_zip.is_file() else None
    )

    prefix = procutil.throttle_prefix(include_ionice=False, system_name=sys_name)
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
    if flashes:
        cmd.append("--flashes")
    env = procutil.headless_gl_env()

    # A failed run must not leave an earlier run's outputs behind to be read as its result.
    for stale in (manifest_path, timings_path):
        if stale.is_file():
            stale.unlink()

    start = time.monotonic()
    proc = subprocess.run(
        cmd,
        cwd=common.REPO_ROOT,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        check=False,
    )
    duration_s = round(time.monotonic() - start, 2)
    output = f"$ {' '.join(cmd)}\n{proc.stdout or ''}"
    log_path = common.write_log("triage", output)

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
        "flashes": flashes,
        "returncode": proc.returncode,
        "summary": summary,
        "counts": counts,
        "blocked_reasons": dict(reasons),
        "duration_s": duration_s,
        "manifest": common.rel_path(manifest_path),
        "timings": common.rel_path(timings_path),
        "log": common.rel_path(log_path),
    }
    report_path = common.write_json("triage", payload)

    lines = [
        f"triage: {status} ({summary}, {duration_s:.2f}s)",
        f"manifest: {common.rel_path(manifest_path)} (advisory timings: {common.rel_path(timings_path)})",
        f"report: {common.rel_path(report_path)}",
        f"log: {common.rel_path(log_path)}",
    ]
    for reason, count in reasons[:4]:
        lines.append(f"  blocked: {reason} x{count}")
    if not ok:
        lines.extend(common.tail_lines(output, limit=10 - len(lines)))
    return (0 if ok else 1), payload, lines


def cmd_triage(args: argparse.Namespace) -> int:
    preset = args.preset or build.default_preset()
    out_path = Path(args.out).resolve() if args.out else None
    rc, _payload, lines = run_triage(preset, args.limit, args.seed, out_path, args.flashes)
    common.emit_summary(lines)
    return rc
