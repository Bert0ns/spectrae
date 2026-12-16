"""`./x release`: version planning, packaging, and checksums for tagged releases."""

from __future__ import annotations

import argparse
import hashlib
import os
import re
from dataclasses import dataclass
from pathlib import Path

from xlib import common

TAG_RE = re.compile(r"v(\d+)\.(\d+)\.(\d+)(?:-(alpha|beta|rc)(?:\.?(\d+))?)?")
# Android versionCode digits after the patch: alpha < beta < rc < stable of the same version.
STAGE_CODES = {"alpha": (0, 29), "beta": (30, 29), "rc": (60, 38)}
STABLE_CODE = 99
DRY_RUN_TAG = "v0.0.0-rc"
CHECKSUMS = "SHA256SUMS.txt"


@dataclass(frozen=True)
class Version:
    tag: str
    name: str
    prerelease: bool
    code: int


def parse_tag(tag: str) -> Version:
    """vMAJOR.MINOR.PATCH with an optional -alpha, -beta, or -rc[.N] suffix."""
    match = TAG_RE.fullmatch(tag)
    if not match:
        raise ValueError(f"tag {tag!r} is not vX.Y.Z or vX.Y.Z-(alpha|beta|rc)[.N]")
    major, minor, patch = (int(match.group(i)) for i in (1, 2, 3))
    stage, number = match.group(4), int(match.group(5) or 0)
    if major > 2000 or minor > 99 or patch > 99:
        raise ValueError(f"tag {tag!r} is out of range (major <= 2000, minor and patch <= 99)")
    stage_code = STABLE_CODE
    if stage:
        base, limit = STAGE_CODES[stage]
        if number > limit:
            raise ValueError(f"tag {tag!r}: {stage} number must be <= {limit}")
        stage_code = base + number
    code = major * 1_000_000 + minor * 10_000 + patch * 100 + stage_code
    if code < 1:
        raise ValueError(f"tag {tag!r} gives Android versionCode 0, which Android rejects")
    return Version(tag, tag[1:], stage is not None, code)


def plan(event: str, tag: str, dry_run: bool) -> dict[str, str]:
    """The workflow outputs. Only a tag push, or a dispatch with dry_run off, publishes."""
    publish = event == "push" or (event == "workflow_dispatch" and not dry_run)
    if not publish:
        tag = tag or DRY_RUN_TAG
    version = parse_tag(tag)
    return {
        "tag": version.tag,
        "version": version.name,
        "prerelease": str(version.prerelease).lower(),
        "publish": str(publish).lower(),
        # A manual publish builds the tag itself, not the branch it was dispatched from.
        "ref": f"refs/tags/{tag}" if publish and event == "workflow_dispatch" else "",
    }


def linux_archive_name(version: str) -> str:
    return f"spectrae-{version}-linux-x86_64.tar.gz"


def windows_archive_name(version: str) -> str:
    return f"spectrae-{version}-windows-x64.zip"


def apk_name(version: str, signed: bool) -> str:
    return f"spectrae-{version}-android-arm64-v8a{'' if signed else '-unsigned'}.apk"


def source_archive_name(version: str) -> str:
    return f"spectrae-{version}-libprojectm-source.tar.gz"


def write_checksums(dist: Path, version: str, require_signed: bool) -> list[str]:
    """Writes SHA256SUMS.txt over exactly the expected artifacts and returns their names."""
    apk = apk_name(version, signed=True)
    if not require_signed and not (dist / apk).is_file():
        apk = apk_name(version, signed=False)
    expected = sorted(
        [
            linux_archive_name(version),
            windows_archive_name(version),
            apk,
            source_archive_name(version),
        ]
    )
    present = sorted(p.name for p in dist.iterdir() if p.is_file() and p.name != CHECKSUMS)
    if present != expected:
        missing = sorted(set(expected) - set(present))
        extra = sorted(set(present) - set(expected))
        raise ValueError(f"release artifacts differ: missing {missing}, unexpected {extra}")
    lines = []
    for name in expected:
        data = (dist / name).read_bytes()
        if not data:
            raise ValueError(f"empty artifact: {name}")
        lines.append(f"{hashlib.sha256(data).hexdigest()}  {name}\n")
    (dist / CHECKSUMS).write_text("".join(lines), encoding="utf-8", newline="\n")
    return expected


def release_notes(version: str) -> str:
    """Install notes put above GitHub's generated changelog."""
    return f"""## Downloads

| Platform | File |
|---|---|
| Linux x86_64 (glibc 2.39 or newer, PulseAudio or PipeWire) | `{linux_archive_name(version)}` |
| Windows 10 or newer, x64, OpenGL 3.3 | `{windows_archive_name(version)}` |
| Android 9+ phones, arm64 | `{apk_name(version, signed=True)}` |
| libprojectM source (LGPL-2.1) | `{source_archive_name(version)}` |

Fire TV is not verified yet, and the APK is arm64 only, so it does not install on 32-bit Fire OS.

Verify downloads with `sha256sum -c {CHECKSUMS} --ignore-missing`.
"""


def _write_outputs(outputs: dict[str, str]) -> None:
    path = os.environ.get("GITHUB_OUTPUT")
    if path:
        with open(path, "a", encoding="utf-8") as handle:
            handle.writelines(f"{key}={value}\n" for key, value in outputs.items())


def cmd_release(args: argparse.Namespace) -> int:
    payload: dict[str, object] = {"command": "release", "action": args.action, "status": "fail"}
    try:
        if args.action == "plan":
            outputs = plan(args.event, args.tag, args.dry_run != "false")
            _write_outputs(outputs)
            payload.update(outputs, status="ok")
            lines = [f"release plan: ok ({outputs['tag']}, publish={outputs['publish']})"]
        elif args.action == "checksums":
            version = parse_tag(args.tag).name
            dist = Path(args.dir)
            names = write_checksums(dist, version, args.require_signing)
            notes = common.OUT_DIR / "release_notes.md"
            common.OUT_DIR.mkdir(parents=True, exist_ok=True)
            notes.write_text(release_notes(version), encoding="utf-8")
            payload.update(status="ok", artifacts=names, notes=common.rel_path(notes))
            lines = [f"release checksums: ok ({len(names)} artifacts)", *names]
        else:
            from xlib import release_package

            result = release_package.package(args.platform, parse_tag(args.tag), args)
            payload.update(result, status="ok")
            lines = [f"release package: ok ({args.platform})", *result["artifacts"]]
    except (ValueError, RuntimeError, OSError) as exc:
        payload["error"] = str(exc)
        lines = [f"release {args.action}: fail ({exc})"]
    report = common.write_json("release", payload)
    common.emit_summary([*lines[:9], f"report: {common.rel_path(report)}"])
    return 0 if payload["status"] == "ok" else 1
