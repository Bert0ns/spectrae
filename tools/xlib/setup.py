"""`./x setup`: install the repository's git hooks for this clone and its worktrees."""

from __future__ import annotations

import argparse
import subprocess
from pathlib import Path

from xlib import common

HOOK_MARKER = b"# spectrae-hook:"


def hook_source() -> Path:
    return common.REPO_ROOT / "tools" / "githooks" / "post-checkout"


def hook_target() -> Path | None:
    """Where git looks for the hook (shared by every worktree), or None outside a git checkout."""
    try:
        proc = subprocess.run(
            ["git", "rev-parse", "--path-format=absolute", "--git-path", "hooks/post-checkout"],
            cwd=common.REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
    except OSError:
        return None
    return Path(proc.stdout.strip()) if proc.returncode == 0 else None


def hook_state() -> str:
    """Return "ok", "missing", "outdated", "foreign" (not ours), or "no-git"."""
    target = hook_target()
    if target is None:
        return "no-git"
    if not target.exists():
        return "missing"
    installed = target.read_bytes()
    if installed == hook_source().read_bytes():
        return "ok"
    return "outdated" if HOOK_MARKER in installed else "foreign"


def cmd_setup(_args: argparse.Namespace) -> int:
    before = hook_state()
    target = hook_target()
    ok = target is not None and before != "foreign"
    if ok and before != "ok":
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(hook_source().read_bytes())
        target.chmod(0o755)

    report_path = common.write_json(
        "setup",
        {
            "command": "setup",
            "status": "ok" if ok else "fail",
            "hook": str(target) if target else None,
            "before": before,
        },
    )
    if ok:
        detail = "already up to date" if before == "ok" else "installed"
        lines = [f"setup: ok (post-checkout hook {detail})"]
    elif before == "foreign":
        lines = [
            "setup: fail (another post-checkout hook exists; left unchanged)",
            f"merge {common.rel_path(hook_source())} into {target} by hand",
        ]
    else:
        lines = ["setup: fail (not a git checkout)"]
    lines.append(f"report: {common.rel_path(report_path)}")
    common.emit_summary(lines)
    return 0 if ok else 1
