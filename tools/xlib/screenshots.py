"""`./x screenshots`: render the pictures of the README, website, Play listing, and UI spec."""

from __future__ import annotations

import argparse
import shutil
import subprocess

from xlib import build, common, procutil


def cmd_screenshots(args: argparse.Namespace) -> int:
    preset = args.preset or build.default_preset()
    rc, _payload, lines = build.run_build(preset, procutil.default_jobs())
    if rc != 0:
        common.emit_summary(lines)
        return rc
    build_dir, _config = build.load_preset_info(preset)
    binary = build_dir / "hosts" / "desktop" / "spectrae_screenshots"
    if not binary.is_file():
        common.emit_summary(["screenshots: fail (needs headless EGL and libprojectM)"])
        return 1

    # llvmpipe runs on one thread here, so several processes share the pictures.
    count = procutil.default_jobs()
    procs = [
        subprocess.Popen(
            [
                *procutil.throttle_prefix(include_ionice=False),
                str(binary),
                str(common.REPO_ROOT),
                args.filter,
                str(index),
                str(count),
            ],
            env=procutil.headless_gl_env(),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        for index in range(count)
    ]
    output = "".join(proc.communicate()[0] for proc in procs)
    log = common.write_log("screenshots", output)
    failed = any(proc.returncode != 0 for proc in procs)
    written = [line for line in output.splitlines() if line.startswith("docs/")]
    for name in written:
        if name.startswith("docs/images/"):  # The website serves its own copies.
            shutil.copy(common.REPO_ROOT / name, common.REPO_ROOT / "site" / "images")
    ok = bool(written) and not failed
    summary = f"{len(written)} pictures" if written else "no picture matches"
    common.emit_summary(
        [
            f"screenshots: {'ok' if ok else 'fail'} ({summary}); look at each before committing it",
            f"log: {common.rel_path(log)}",
        ]
    )
    return 0 if ok else 1
