"""`./x setup`: install the repository's git hooks for this clone and its worktrees."""

from __future__ import annotations

import argparse
import subprocess
from pathlib import Path

from xlib import clang_format, common

HOOKS = ("post-checkout", "commit-msg", "pre-commit")
HOOK_MARKER = b"# spectrae-hook:"


def hook_source(name: str) -> Path:
    return common.REPO_ROOT / "tools" / "githooks" / name


def hook_target(name: str) -> Path | None:
    """Where git looks for the hook (shared by every worktree), or None outside a git checkout."""
    try:
        proc = subprocess.run(
            ["git", "rev-parse", "--path-format=absolute", "--git-path", f"hooks/{name}"],
            cwd=common.REPO_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
    except OSError:
        return None
    return Path(proc.stdout.strip()) if proc.returncode == 0 else None


def hook_state(name: str) -> str:
    """Return "ok", "missing", "outdated", "foreign" (not ours), or "no-git"."""
    target = hook_target(name)
    if target is None:
        return "no-git"
    if not target.exists():
        return "missing"
    installed = target.read_bytes()
    if installed == hook_source(name).read_bytes():
        return "ok"
    return "outdated" if HOOK_MARKER in installed else "foreign"


def cmd_setup(_args: argparse.Namespace) -> int:
    before = {name: hook_state(name) for name in HOOKS}
    foreign = [name for name in HOOKS if before[name] == "foreign"]
    for name in HOOKS:
        target = hook_target(name)
        if target is not None and before[name] in ("missing", "outdated"):
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(hook_source(name).read_bytes())
            target.chmod(0o755)

    ok = not foreign and "no-git" not in before.values()
    formatter = clang_format.find()  # Now, so that the first commit does not wait for it.
    report_path = common.write_json(
        "setup",
        {
            "command": "setup",
            "status": "ok" if ok else "fail",
            "before": before,
            "clang_format": formatter,
        },
    )
    if ok:
        changed = [name for name in HOOKS if before[name] != "ok"]
        detail = f"installed {', '.join(changed)}" if changed else "already up to date"
        lines = [f"setup: ok (hooks {detail})"]
    elif foreign:
        lines = [f"setup: fail (left unchanged, not ours: {', '.join(foreign)})"]
        for name in foreign:
            lines.append(f"merge {common.rel_path(hook_source(name))} into {hook_target(name)} by hand")
    else:
        lines = ["setup: fail (not a git checkout)"]
    if formatter is None:
        lines.append(f"warning: cannot download clang-format {clang_format.VERSION}")
    lines.append(f"report: {common.rel_path(report_path)}")
    common.emit_summary(lines)
    return 0 if ok else 1
