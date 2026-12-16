"""The build lock that serializes compilations across worktrees."""

from __future__ import annotations

from contextlib import contextmanager
from pathlib import Path
from typing import Iterator

try:
    import fcntl
except ImportError:  # Windows does not ship fcntl.
    fcntl = None  # type: ignore[assignment]


@contextmanager
def acquire_build_lock(lock_path: Path | None = None) -> Iterator[None]:
    path = lock_path or (Path.home() / ".cache" / "spectrae-build.lock")
    path.parent.mkdir(parents=True, exist_ok=True)
    if fcntl is None:
        yield
        return
    with path.open("a+", encoding="utf-8") as fh:
        fcntl.flock(fh.fileno(), fcntl.LOCK_EX)
        try:
            yield
        finally:
            fcntl.flock(fh.fileno(), fcntl.LOCK_UN)
