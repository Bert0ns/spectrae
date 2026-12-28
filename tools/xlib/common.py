"""Repository paths, out/ reports, and the 10-line summary shared by every command."""

from __future__ import annotations

import json
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
OUT_DIR = REPO_ROOT / "out"
# Build outputs and caches that lint-deps and format never scan.
EXCLUDED_DIRS = {"third_party", "build", "out", ".cxx", ".gradle", ".kotlin", "__pycache__"}


def rel_path(path: Path) -> str:
    try:
        return str(path.relative_to(REPO_ROOT))
    except ValueError:
        return str(path)


def write_json(name: str, payload: dict[str, Any]) -> Path:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / f"{name}.json"
    path.write_text(json.dumps(payload, indent=2) + "\n", encoding="utf-8")
    return path


def write_log(name: str, content: str) -> Path:
    OUT_DIR.mkdir(parents=True, exist_ok=True)
    path = OUT_DIR / f"{name}.log"
    path.write_text(content, encoding="utf-8")
    return path


def emit_summary(lines: list[str]) -> None:
    for line in lines[:10]:
        print(line)


def cut_list(items: list[str], limit: int, report: Path) -> list[str]:
    """At most `limit` lines; the last one says how many items are missing."""
    if len(items) <= limit:
        return items
    kept = items[: limit - 1]
    return [*kept, f"  ... and {len(items) - len(kept)} more (see {rel_path(report)})"]


def tail_lines(text: str, limit: int = 4) -> list[str]:
    non_empty = [line.rstrip() for line in text.splitlines() if line.strip()]
    return non_empty[-limit:]


def cmd_stub(name: str, milestone: str) -> int:
    report_path = write_json(
        name,
        {
            "command": name,
            "status": "not_implemented",
            "milestone": milestone,
        },
    )
    emit_summary(
        [
            f"{name}: not implemented yet (scheduled for {milestone})",
            f"report: {report_path.relative_to(REPO_ROOT)}",
        ]
    )
    return 2
