#!/usr/bin/env python3
"""Spectrae single CLI entrypoint.

Every command prints at most 10 summary lines to stdout and writes detailed
structured results to out/<command>.json. The commands live in tools/xlib/.
"""

from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / "tools"))

from xlib.cli import main  # noqa: E402

if __name__ == "__main__":
    sys.stdout.reconfigure(errors="backslashreplace")  # Windows pipes are often cp1252.
    raise SystemExit(main())
