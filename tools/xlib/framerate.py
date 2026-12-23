"""`./x framerate`: compare how the bundled presets look at different frame rates."""

from __future__ import annotations

import argparse
import json
import math
import platform
import subprocess
import time
from pathlib import Path
from typing import Any

from xlib import build, common, procutil

PACK_DIR = common.REPO_ROOT / "hosts" / "android" / "app" / "src" / "main" / "assets" / "presets"
METRICS = ("brightness", "motion", "turnover", "detail")


def summarize(presets: list[dict[str, Any]], fps: int) -> dict[str, Any]:
    """What `fps` does to the presets, against the run at 60 fps."""
    differing = {p["id"]: p[f"{fps}_differs"] for p in presets if p[f"{fps}_differs"]}

    def mean_ratio(metric: str, part: str | None = None) -> float | None:
        """The geometric mean over the presets of value / value at 60 fps."""
        logs = []
        for p in presets:
            run = p[str(fps)] if part is None else p[str(fps)][part]
            if run[metric] > 0 and p["60"][metric] > 0:
                logs.append(math.log(run[metric] / p["60"][metric]))
        return round(math.exp(sum(logs) / len(logs)), 3) if logs else None

    ratios = {metric: mean_ratio(metric) for metric in (*METRICS, "cost_ms")}
    # Runs at 60 fps differ in this too, so only more than the worst of them counts.
    flashing = [
        p["id"] for p in presets if p[str(fps)]["flashes"] > max(3, p["noise"]["flashes"])
    ]
    return {
        "differing": differing,
        "ratios": ratios,
        # Frames between two steps, which show a mix of both.
        "mixed_ratios": {metric: mean_ratio(metric, "mixed") for metric in METRICS},
        "repeated": round(sum(p[str(fps)]["repeated"] for p in presets) / len(presets), 4),
        "flashing_more": flashing,
    }


def run_framerate(
    preset: str,
    rates: list[int],
    name_filter: str = "",
    seconds: int = 6,
    presets_dir: Path = PACK_DIR / "presets",
    system_name: str | None = None,
) -> tuple[int, dict[str, Any], list[str]]:
    sys_name = system_name if system_name is not None else platform.system()

    def finish(
        rc: int, status: str, summary: str, extra: dict[str, Any], lines: list[str]
    ) -> tuple[int, dict[str, Any], list[str]]:
        payload = {"command": "framerate", "status": status, "summary": summary, **extra}
        report = common.write_json("framerate", payload)
        return rc, payload, [
            f"framerate: {status} ({summary})",
            f"report: {common.rel_path(report)}",
            *lines,
        ]

    if sys_name == "Windows":
        return finish(0, "skipped", "headless EGL and libprojectM unavailable on Windows", {}, [])
    build_dir, config = build.load_preset_info(preset)
    binary = build.find_tool_binary(build_dir, config, "spectrae_framerate", sys_name)
    if binary is None:
        return finish(0, "skipped", "spectrae_framerate not built, run ./x build", {}, [])

    # One process per part of the pack, because each renders on a single thread.
    shards = procutil.default_jobs()
    out_dir = common.OUT_DIR / "framerate"
    out_dir.mkdir(parents=True, exist_ok=True)
    start = time.monotonic()
    procs = []
    for shard in range(shards):
        out_path = out_dir / f"{shard}.json"
        out_path.unlink(missing_ok=True)
        cmd = [
            *procutil.throttle_prefix(include_ionice=False, system_name=sys_name),
            str(binary),
            "--presets-dir",
            str(presets_dir),
            "--textures-dir",
            str(PACK_DIR / "textures"),
            "--out",
            str(out_path),
            "--rates",
            ",".join(map(str, rates)),
            "--seconds",
            str(seconds),
            "--shard",
            f"{shard}/{shards}",
            "--filter",
            name_filter,
        ]
        with (out_dir / f"{shard}.log").open("wb") as log:
            procs.append(
                subprocess.Popen(
                    cmd, env=procutil.headless_gl_env(), stdout=log, stderr=subprocess.STDOUT
                )
            )
    failed = sum(proc.wait() != 0 for proc in procs)
    duration = round(time.monotonic() - start, 1)
    if failed:
        logs = common.rel_path(out_dir)
        return finish(1, "fail", f"{failed} of {shards} processes failed, see {logs}", {}, [])
    presets = sorted(
        (p for i in range(shards) for p in json.loads((out_dir / f"{i}.json").read_text("utf-8"))),
        key=lambda p: str(p["id"]),
    )
    if not presets:
        return finish(1, "fail", "no preset matches", {}, [])

    summaries = {str(fps): summarize(presets, fps) for fps in rates}
    lines = []
    for fps, s in summaries.items():
        r = s["ratios"]
        lines.append(
            f"  {fps} fps: {len(s['differing'])} differ, motion x{r['motion']}, "
            f"brightness x{r['brightness']}, cost per frame x{r['cost_ms']}, "
            f"{len(s['flashing_more'])} flash more"
        )
    extra = {"duration_s": duration, "rates": summaries, "presets": presets}
    return finish(0, "ok", f"{len(presets)} presets against 60 fps, {duration}s", extra, lines[:8])


def cmd_framerate(args: argparse.Namespace) -> int:
    rc, _payload, lines = run_framerate(
        args.preset or build.default_preset(), args.rates, args.filter, args.seconds
    )
    common.emit_summary(lines)
    return rc
