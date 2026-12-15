"""Unit tests for ./x build/test throttling, preset defaults, and locking."""

from __future__ import annotations

import argparse
import importlib.machinery
import importlib.util
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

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
        self.assertIsNone(win_cfg)

    def test_acquire_build_lock_creates_parent_dir(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            lock_path = Path(tmp) / "nested" / "spectrae-build.lock"
            with X.acquire_build_lock(lock_path):
                self.assertTrue(lock_path.parent.is_dir())

    @unittest.skipIf(X.fcntl is None, "fcntl locking is POSIX-only")
    def test_acquire_build_lock_is_mutually_exclusive(self) -> None:
        import fcntl

        with tempfile.TemporaryDirectory() as tmp:
            lock_path = Path(tmp) / "nested" / "spectrae-build.lock"
            with X.acquire_build_lock(lock_path):
                with lock_path.open("a+", encoding="utf-8") as contender:
                    with self.assertRaises(BlockingIOError):
                        fcntl.flock(contender.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            with lock_path.open("a+", encoding="utf-8") as contender:
                fcntl.flock(contender.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
                fcntl.flock(contender.fileno(), fcntl.LOCK_UN)

    def test_run_test_passes_no_tests_error_and_tails_failure(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp) / "build"
            build_dir.mkdir(parents=True)
            recorded_cmd: list[str] = []

            def fake_run(cmd, **_kwargs):
                recorded_cmd.extend(cmd)
                return subprocess.CompletedProcess(
                    args=cmd,
                    returncode=8,
                    stdout="line1\nline2\nline3\nNo tests were found!!!\nline5\n",
                )

            with (
                mock.patch.object(X, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(X, "throttle_prefix", return_value=[]),
                mock.patch.object(X.subprocess, "run", side_effect=fake_run),
                mock.patch.object(X, "write_log", return_value=REPO_ROOT / "out" / "test.log"),
                mock.patch.object(X, "write_json", return_value=REPO_ROOT / "out" / "test.json"),
            ):
                rc, payload, lines = X.run_test("linux-debug", test_filter="missing_xyz")

            self.assertEqual(rc, 1)
            self.assertEqual(payload["status"], "fail")
            self.assertIn("--no-tests=error", recorded_cmd)
            self.assertIn("-R", recorded_cmd)
            self.assertIn("missing_xyz", recorded_cmd)
            self.assertLessEqual(len(lines), 10)
            self.assertEqual(lines[-4:], ["line2", "line3", "No tests were found!!!", "line5"])

    def test_doctor_does_not_check_vcpkg(self) -> None:
        captured: dict[str, object] = {}

        def fake_write_json(name: str, payload: dict[str, object]) -> Path:
            captured["name"] = name
            captured["payload"] = payload
            return REPO_ROOT / "out" / "doctor.json"

        with (
            mock.patch.object(X, "probe_cmd", return_value=(True, "ok")),
            mock.patch.object(X, "probe_header", return_value=True),
            mock.patch.object(X.shutil, "which", return_value="/usr/bin/adb"),
            mock.patch.object(X, "write_json", side_effect=fake_write_json),
            mock.patch.object(X, "emit_summary"),
        ):
            rc = X.cmd_doctor(argparse.Namespace())

        self.assertEqual(rc, 0)
        checks = captured["payload"]["checks"]  # type: ignore[index]
        names = [item["name"] for item in checks]  # type: ignore[index]
        self.assertNotIn("vcpkg", names)


if __name__ == "__main__":
    unittest.main()
