"""Unit tests for ./x build/test throttling, preset defaults, and locking."""

from __future__ import annotations

import importlib.machinery
import importlib.util
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]


def load_x_module():
    loader = importlib.machinery.SourceFileLoader("spectrae_x_cli", str(REPO_ROOT / "x"))
    spec = importlib.util.spec_from_loader(loader.name, loader)
    assert spec is not None
    module = importlib.util.module_from_spec(spec)
    loader.exec_module(module)
    return module


X = load_x_module()


class XCliTest(unittest.TestCase):
    def test_default_preset_by_platform(self) -> None:
        self.assertEqual(X.default_preset("Linux"), "linux-debug")
        self.assertEqual(X.default_preset("Windows"), "windows-msvc")
        self.assertEqual(X.default_preset("Darwin"), "linux-debug")

    def test_default_jobs_throttled(self) -> None:
        self.assertEqual(X.default_jobs(1), 2)
        self.assertEqual(X.default_jobs(2), 2)
        self.assertEqual(X.default_jobs(4), 2)
        self.assertEqual(X.default_jobs(6), 3)
        self.assertEqual(X.default_jobs(8), 3)
        self.assertEqual(X.default_jobs(16), 3)
        self.assertEqual(X.default_jobs(0), 2)

    def test_throttle_prefix_non_linux_is_empty(self) -> None:
        self.assertEqual(X.throttle_prefix(include_ionice=True, system_name="Windows"), [])
        self.assertEqual(X.throttle_prefix(include_ionice=False, system_name="Windows"), [])

    def test_load_preset_info_reads_cmake_presets(self) -> None:
        linux_dir, linux_cfg = X.load_preset_info("linux-debug")
        self.assertEqual(linux_dir, REPO_ROOT / "build" / "linux-debug")
        self.assertIsNone(linux_cfg)

        win_dir, win_cfg = X.load_preset_info("windows-msvc")
        self.assertEqual(win_dir, REPO_ROOT / "build" / "windows-msvc")
        self.assertEqual(win_cfg, "RelWithDebInfo")

    def test_acquire_build_lock_creates_parent_dir(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            lock_path = Path(tmp) / "nested" / "spectrae-build.lock"
            with X.acquire_build_lock(lock_path):
                self.assertTrue(lock_path.parent.is_dir())


if __name__ == "__main__":
    unittest.main()
