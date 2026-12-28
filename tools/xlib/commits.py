"""`./x commits`: commit subjects, PR titles, and AI co-author trailers, for CI and commit-msg."""

from __future__ import annotations

import argparse
import os
import re
import subprocess
from pathlib import Path

from xlib import common

TYPES = "feat|fix|docs|test|refactor|perf|build|ci|chore"
SCOPES = "core|ports|app|engine|audio|render|ui|desktop|android|triage|tools|skills"
SUBJECT_RE = re.compile(rf"({TYPES})(\(({SCOPES})\))?!?: [a-z](.*[^.])?")
SKIP_RE = re.compile(r'Merge (pull request #\d+ from |branch |remote-tracking branch )|Revert "')
AI_TRAILER_RE = re.compile(
    r"Co-Authored-By:.*(claude|anthropic|gemini|openai|codex|copilot|cursor)", re.IGNORECASE
)
SCISSORS_RE = re.compile(r"^\S+ -+ >8 -+$", re.MULTILINE)
MAX_LENGTH = 72


def problems(label: str, message: str) -> list[str]:
    # Like git's %s, the subject is the whole first paragraph.
    subject = " ".join(message.strip().split("\n\n", 1)[0].splitlines())
    found: list[str] = []
    if not SKIP_RE.match(subject):
        if not SUBJECT_RE.fullmatch(subject):
            found.append(
                f"{label} is not 'type(scope): subject' with a known type and scope, "
                f"lowercase, no final period: {subject}"
            )
        if len(subject) > MAX_LENGTH:
            found.append(f"{label} has {len(subject)} characters, at most {MAX_LENGTH}: {subject}")
    if AI_TRAILER_RE.search(message):
        found.append(f"{label} credits an AI co-author; remove the trailer")
    return found


def _git(*args: str, stdin: str | None = None) -> str:
    return subprocess.run(
        ["git", *args],
        cwd=common.REPO_ROOT,
        input=stdin,
        stdout=subprocess.PIPE,
        encoding="utf-8",
        check=True,
    ).stdout


def range_problems(revisions: str) -> list[str]:
    found: list[str] = []
    for entry in _git("log", "-z", "--format=%h%n%B", revisions, "--").split("\0"):
        if entry:
            sha, _, message = entry.partition("\n")
            found += problems(f"commit {sha}", message)
    return found


def file_problems(path: Path) -> list[str]:
    """Checks the message git is about to commit, without its comments and `commit -v` diff."""
    text = SCISSORS_RE.split(path.read_text(encoding="utf-8", errors="replace"), maxsplit=1)[0]
    message = _git("stripspace", "--strip-comments", stdin=text)
    return problems("commit", message) if message else []  # Git itself stops an empty message.


def cmd_commits(args: argparse.Namespace) -> int:
    try:
        if args.title is not None:
            found = problems("PR title", args.title)
        elif args.range is not None:
            found = range_problems(args.range)
        else:
            found = file_problems(Path(args.message_file))
    except (OSError, subprocess.CalledProcessError) as error:
        found = [f"cannot read the commits: {error}"]
    common.write_json(
        "commits",
        {"command": "commits", "status": "fail" if found else "ok", "problems": found},
    )
    prefix = "::error::" if os.environ.get("GITHUB_ACTIONS") == "true" else "  "
    lines = [f"commits: {'fail' if found else 'ok'} ({len(found)} problems)"]
    common.emit_summary(lines + [prefix + problem for problem in found])
    return 1 if found else 0
