"""`./x format`: verify or apply clang-format."""

from __future__ import annotations

import argparse
import os
import platform
import re
import subprocess
import time
from pathlib import Path
from typing import Any

from xlib import clang_format, common

FORMAT_ROOTS = ("core", "ports", "app", "adapters", "ui", "shell", "hosts", "tools", "tests")
FORMAT_EXTENSIONS = {".hpp", ".h", ".cpp", ".cc", ".c"}
FORMAT_DIAG_RE = re.compile(r"^(.+?):\d+:\d+:\s*(?:error|warning):")


def discover_format_files(root: Path | None = None) -> list[Path]:
    scan_root = root if root is not None else common.REPO_ROOT
    discovered: list[Path] = []
    for top in FORMAT_ROOTS:
        top_dir = scan_root / top
        if not top_dir.is_dir():
            continue
        for dirpath, dirnames, filenames in os.walk(top_dir):
            dirnames[:] = sorted(d for d in dirnames if d not in common.EXCLUDED_DIRS)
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
    scan_root = root if root is not None else common.REPO_ROOT
    mode = "fix" if fix else "check"
    clang_format_bin = clang_format.find()

    if clang_format_bin is None:
        if skip_missing_on_windows and sys_name == "Windows" and not fix:
            payload: dict[str, Any] = {
                "command": "format",
                "status": "skipped",
                "mode": mode,
                "file_count": 0,
                "offending_count": 0,
                "offending_files": [],
                "summary": "cannot get clang-format on Windows",
                "reason": "cannot get clang-format on Windows",
            }
            report_path = common.write_json("format", payload)
            return (
                0,
                payload,
                [
                    "format: skipped (cannot get clang-format on Windows)",
                    f"report: {common.rel_path(report_path)}",
                ],
            )
        hint = f"connect to the internet: the first run downloads clang-format {clang_format.VERSION}"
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
        report_path = common.write_json("format", payload)
        return (
            1,
            payload,
            [
                "format: fail (clang-format not found)",
                f"hint: {hint}",
                f"report: {common.rel_path(report_path)}",
            ],
        )

    files = discover_format_files(scan_root)
    rel_files = [f.relative_to(scan_root).as_posix() for f in files]
    if not rel_files:
        summary = "0 files formatted" if fix else "0 files clean"
        log_path = common.write_log("format", "No C/C++ files found to format.\n")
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
            "log": common.rel_path(log_path),
        }
        report_path = common.write_json("format", payload)
        return (
            0,
            payload,
            [f"format: ok ({summary})", f"report: {common.rel_path(report_path)}"],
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
    log_path = common.write_log("format", full_log)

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
        "log": common.rel_path(log_path),
    }
    report_path = common.write_json("format", payload)

    lines = [
        f"format: {status} ({summary})",
        f"report: {common.rel_path(report_path)}",
        f"log: {common.rel_path(log_path)}",
    ]
    if not ok:
        if offending_files:
            for path in offending_files[:6]:
                lines.append(f"  {path}")
            if len(offending_files) > 6 and len(lines) < 10:
                lines.append(f"  ... and {len(offending_files) - 6} more (see {common.rel_path(report_path)})")
        else:
            lines.extend(common.tail_lines(full_log, limit=10 - len(lines)))
    return (0 if ok else 1), payload, lines


def staged_files() -> list[str]:
    proc = subprocess.run(
        ["git", "diff", "--cached", "--name-only", "--diff-filter=ACMRT", "-z"],
        cwd=common.REPO_ROOT,
        stdout=subprocess.PIPE,
        encoding="utf-8",
        check=True,
    )
    return [
        name
        for name in proc.stdout.split("\0")
        if name.split("/", 1)[0] in FORMAT_ROOTS
        and Path(name).suffix.lower() in FORMAT_EXTENSIONS
        and not common.EXCLUDED_DIRS.intersection(Path(name).parts)
    ]


def run_staged() -> tuple[int, dict[str, Any], list[str]]:
    """Checks what will be committed, which can differ from the files on disk."""

    def finish(status: str, summary: str, offending: list[str]) -> tuple[int, dict[str, Any], list[str]]:
        payload = {
            "command": "format",
            "status": status,
            "mode": "staged",
            "offending_files": offending,
            "summary": summary,
        }
        report = common.write_json("format-staged", payload)
        lines = [f"format: {status} ({summary})"]
        if offending:
            lines.append("run ./x format --fix, then git add them again")
            lines += common.cut_list([f"  {name}" for name in offending], 8, report)
        return (1 if status == "fail" else 0), payload, lines

    files = staged_files()
    if not files:
        return finish("ok", "no staged C/C++ files", [])
    clang_format_bin = clang_format.find()
    if clang_format_bin is None:  # CI still checks. Being offline must not stop a commit.
        return finish("skipped", f"cannot download clang-format {clang_format.VERSION}", [])
    offending: list[str] = []
    for name in files:
        content = subprocess.run(
            ["git", "show", f":{name}"], cwd=common.REPO_ROOT, stdout=subprocess.PIPE, check=True
        ).stdout
        proc = subprocess.run(
            [clang_format_bin, "--dry-run", "--Werror", "--style=file", f"--assume-filename={name}"],
            cwd=common.REPO_ROOT,
            input=content,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            check=False,
        )
        if proc.returncode != 0:
            offending.append(name)
    if offending:
        return finish("fail", f"{len(offending)}/{len(files)} staged files unformatted", offending)
    return finish("ok", f"{len(files)} staged files clean", [])


def cmd_format(args: argparse.Namespace) -> int:
    rc, _payload, lines = (
        run_staged() if args.staged else run_format(fix=args.fix, skip_missing_on_windows=False)
    )
    common.emit_summary(lines)
    return rc
