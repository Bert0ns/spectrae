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

    def test_doctor_libpulse_simple_is_optional_on_linux(self) -> None:
        captured: dict[str, object] = {}

        def fake_probe_cmd(cmd: list[str]) -> tuple[bool, str]:
            if cmd[0] == "pkg-config":
                return False, ""
            return True, "ok"

        def fake_write_json(name: str, payload: dict[str, object]) -> Path:
            captured["payload"] = payload
            return REPO_ROOT / "out" / f"{name}.json"

        with (
            mock.patch.object(X.platform, "system", return_value="Linux"),
            mock.patch.object(X, "probe_cmd", side_effect=fake_probe_cmd),
            mock.patch.object(X, "probe_header", return_value=True),
            mock.patch.object(X.shutil, "which", return_value="/usr/bin/adb"),
            mock.patch.object(X, "write_json", side_effect=fake_write_json),
            mock.patch.object(X, "emit_summary"),
        ):
            rc = X.cmd_doctor(argparse.Namespace())

        self.assertEqual(rc, 0)
        checks = {item["name"]: item for item in captured["payload"]["checks"]}  # type: ignore[index]
        self.assertIn("libpulse-simple", checks)
        self.assertFalse(checks["libpulse-simple"]["required"])
        self.assertFalse(checks["libpulse-simple"]["ok"])
        self.assertIn("pkg-config", checks["libpulse-simple"]["fix"])
        self.assertIn("libpulse-dev", checks["libpulse-simple"]["fix"])

    def test_lint_deps_isolates_pulse_headers_to_audio_pulse_adapter(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            allowed = root / "adapters" / "audio_pulse" / "src" / "pulse_audio_source.cpp"
            allowed.parent.mkdir(parents=True, exist_ok=True)
            allowed.write_text("#include <pulse/simple.h>\n#include <pulse/error.h>\n", encoding="utf-8")

            disallowed_app = root / "app" / "leak.cpp"
            disallowed_app.parent.mkdir(parents=True, exist_ok=True)
            disallowed_app.write_text("#include <pulse/simple.h>\n", encoding="utf-8")

            disallowed_other_adapter = root / "adapters" / "render_gl" / "leak.cpp"
            disallowed_other_adapter.parent.mkdir(parents=True, exist_ok=True)
            disallowed_other_adapter.write_text('#include "pulse/error.h"\n', encoding="utf-8")

            disallowed_cmake = root / "app" / "CMakeLists.txt"
            disallowed_cmake.write_text(
                "target_link_libraries(spectrae_app PRIVATE PkgConfig::SPECTRAE_PULSE_SIMPLE)\n",
                encoding="utf-8",
            )

            violations = X.scan_dependencies(root)
            self.assertEqual(len(violations), 3)
            self.assertTrue(all(v["rule"] == "pulse-isolation" for v in violations))
            self.assertEqual(
                sorted(v["file"] for v in violations),
                [
                    "adapters/render_gl/leak.cpp",
                    "app/CMakeLists.txt",
                    "app/leak.cpp",
                ],
            )

    def test_run_react_skips_on_windows(self) -> None:
        captured: dict[str, object] = {}

        def fake_write_json(name: str, payload: dict[str, object]) -> Path:
            captured["name"] = name
            captured["payload"] = payload
            return REPO_ROOT / "out" / f"{name}.json"

        with mock.patch.object(X, "write_json", side_effect=fake_write_json):
            rc, payload, lines = X.run_react("windows-msvc", system_name="Windows")

        self.assertEqual(rc, 0)
        self.assertEqual(captured["name"], "react")
        self.assertEqual(payload["status"], "skipped")
        self.assertIn("headless EGL unavailable on Windows", lines[0])
        self.assertLessEqual(len(lines), 10)

    def test_run_react_executes_headless_on_linux_and_summarizes_metrics(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            build_dir = tmp_path / "build"
            react_bin = build_dir / "tools" / "spectrae_react"
            react_bin.parent.mkdir(parents=True)
            react_bin.write_text("", encoding="utf-8")

            out_dir = tmp_path / "out"
            react_dir = out_dir / "react"
            react_dir.mkdir(parents=True)
            metrics = {
                "status": "ok",
                "renderer": "llvmpipe",
                "config": {"frames": 300, "min_motion_ratio": 5.0, "max_beat_lag": 2},
                "presets": [
                    {
                        "id": "native:spectrum_bars",
                        "status": "ok",
                        "filmstrip": "out/react/filmstrip_native_spectrum_bars.png",
                        "best_beat_lag": 0,
                        "best_beat_correlation": 0.978,
                        "fixtures": [
                            {"name": "silence", "motion_ratio": 1.0},
                            {"name": "click_120bpm", "motion_ratio": 59.7},
                            {"name": "bass_drop", "motion_ratio": 35.8},
                        ],
                    }
                ],
            }
            (react_dir / "react_metrics.json").write_text(
                __import__("json").dumps(metrics), encoding="utf-8"
            )

            recorded_cmd: list[str] = []
            recorded_env: dict[str, str] = {}

            def fake_run(cmd, env=None, **_kwargs):
                recorded_cmd.extend(cmd)
                if env:
                    recorded_env.update(env)
                return subprocess.CompletedProcess(args=cmd, returncode=0, stdout="spectrae_react: ok\n")

            with (
                mock.patch.object(X, "OUT_DIR", out_dir),
                mock.patch.object(X, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(X, "throttle_prefix", return_value=["nice", "-n", "15"]),
                mock.patch.dict(X.os.environ, {"DISPLAY": ":0", "WAYLAND_DISPLAY": "wayland-0"}),
                mock.patch.object(X.subprocess, "run", side_effect=fake_run),
            ):
                rc, payload, lines = X.run_react("linux-debug", system_name="Linux")

            self.assertEqual(rc, 0)
            self.assertEqual(payload["status"], "ok")
            self.assertEqual(payload["presets"], metrics["presets"])
            self.assertEqual(recorded_cmd[:4], ["nice", "-n", "15", str(react_bin)])
            self.assertEqual(recorded_env.get("LIBGL_ALWAYS_SOFTWARE"), "1")
            self.assertNotIn("DISPLAY", recorded_env)
            self.assertNotIn("WAYLAND_DISPLAY", recorded_env)
            self.assertLessEqual(len(lines), 10)
            self.assertIn("react: ok", lines[0])

    def test_run_gallery_executes_and_summarizes_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            build_dir = tmp_path / "build"
            gallery_bin = build_dir / "tools" / "spectrae_gallery"
            gallery_bin.parent.mkdir(parents=True)
            gallery_bin.write_text("", encoding="utf-8")

            out_dir = tmp_path / "out"
            gallery_dir = out_dir / "gallery"
            gallery_dir.mkdir(parents=True)
            manifest = {
                "status": "ok",
                "scene_count": 5,
                "viewport_count": 3,
                "entry_count": 15,
                "total_lint_violations": 0,
                "contact_sheet": "out/gallery/contact_sheet.png",
            }
            manifest_path = gallery_dir / "manifest.json"
            manifest_path.write_text('{"status": "stale", "entry_count": 99}', encoding="utf-8")

            recorded_cmd: list[str] = []
            manifest_existed_before_run: list[bool] = []

            def fake_run(cmd, **_kwargs):
                recorded_cmd.extend(cmd)
                manifest_existed_before_run.append(manifest_path.exists())
                manifest_path.write_text(__import__("json").dumps(manifest), encoding="utf-8")
                return subprocess.CompletedProcess(
                    args=cmd, returncode=0, stdout="spectrae_gallery: ok\n"
                )

            with (
                mock.patch.object(X, "OUT_DIR", out_dir),
                mock.patch.object(X, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(X, "throttle_prefix", return_value=["nice", "-n", "15"]),
                mock.patch.object(X.subprocess, "run", side_effect=fake_run),
            ):
                rc, payload, lines = X.run_gallery("linux-debug", system_name="Linux")

            self.assertEqual(manifest_existed_before_run, [False])
            self.assertEqual(rc, 0)
            self.assertEqual(payload["status"], "ok")
            self.assertEqual(payload["entry_count"], 15)
            self.assertEqual(payload["violation_count"], 0)
            self.assertIn("15 entries, 0 violations", lines[0])
            self.assertEqual(recorded_cmd[:4], ["nice", "-n", "15", str(gallery_bin)])
            self.assertLessEqual(len(lines), 10)
            self.assertIn("gallery: ok", lines[0])

    def test_run_gallery_ignores_stale_manifest_when_binary_fails_without_output(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            build_dir = tmp_path / "build"
            gallery_bin = build_dir / "tools" / "spectrae_gallery"
            gallery_bin.parent.mkdir(parents=True)
            gallery_bin.write_text("", encoding="utf-8")

            out_dir = tmp_path / "out"
            gallery_dir = out_dir / "gallery"
            gallery_dir.mkdir(parents=True)
            manifest_path = gallery_dir / "manifest.json"
            manifest_path.write_text(
                '{"status": "ok", "entry_count": 15, "total_lint_violations": 0}',
                encoding="utf-8",
            )

            with (
                mock.patch.object(X, "OUT_DIR", out_dir),
                mock.patch.object(X, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(X, "throttle_prefix", return_value=[]),
                mock.patch.object(
                    X.subprocess,
                    "run",
                    return_value=subprocess.CompletedProcess(
                        args=[], returncode=2, stdout="spectrae_gallery error: boom\n"
                    ),
                ),
            ):
                rc, payload, lines = X.run_gallery("linux-debug", system_name="Linux")

            self.assertEqual(rc, 1)
            self.assertEqual(payload["status"], "fail")
            self.assertEqual(payload["entry_count"], 0)
            self.assertFalse(manifest_path.exists())
            self.assertIn("boom", "\n".join(lines))

    def test_run_gallery_fails_on_lint_violations(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            tmp_path = Path(tmp)
            build_dir = tmp_path / "build"
            gallery_bin = build_dir / "tools" / "spectrae_gallery.exe"
            gallery_bin.parent.mkdir(parents=True)
            gallery_bin.write_text("", encoding="utf-8")

            out_dir = tmp_path / "out"
            gallery_dir = out_dir / "gallery"
            gallery_dir.mkdir(parents=True)
            manifest = {
                "status": "fail",
                "entry_count": 15,
                "total_lint_violations": 2,
                "contact_sheet": "out/gallery/contact_sheet.png",
            }

            def fake_fail_run(cmd, **_kwargs):
                (gallery_dir / "manifest.json").write_text(
                    __import__("json").dumps(manifest), encoding="utf-8"
                )
                return subprocess.CompletedProcess(
                    args=cmd,
                    returncode=1,
                    stdout="spectrae_gallery: fail entries=15 violations=2\n  FAIL [s/tv] tv_overscan (x): breach\n",
                )

            with (
                mock.patch.object(X, "OUT_DIR", out_dir),
                mock.patch.object(X, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(X, "throttle_prefix", return_value=[]),
                mock.patch.object(X.subprocess, "run", side_effect=fake_fail_run),
            ):
                rc, payload, lines = X.run_gallery("windows-msvc", system_name="Windows")

            self.assertEqual(rc, 1)
            self.assertEqual(payload["status"], "fail")
            self.assertEqual(payload["violation_count"], 2)
            self.assertLessEqual(len(lines), 10)
            self.assertIn("gallery: fail", lines[0])

    def test_cmd_check_runs_all_steps_including_gallery(self) -> None:
        captured: dict[str, object] = {}

        def fake_write_json(name: str, payload: dict[str, object]) -> Path:
            if name == "check":
                captured["payload"] = payload
            return REPO_ROOT / "out" / f"{name}.json"

        with (
            mock.patch.object(X, "scan_dependencies", return_value=[]),
            mock.patch.object(X, "run_tool_unit_tests", return_value=(True, "OK")),
            mock.patch.object(
                X,
                "run_build",
                return_value=(0, {"status": "ok", "duration_s": 1.0}, ["build: ok"]),
            ),
            mock.patch.object(
                X,
                "run_test",
                return_value=(0, {"status": "ok", "summary": "passed"}, ["test: ok"]),
            ),
            mock.patch.object(
                X,
                "run_react",
                return_value=(0, {"status": "ok", "summary": "2 presets ok"}, ["react: ok"]),
            ),
            mock.patch.object(
                X,
                "run_gallery",
                return_value=(
                    0,
                    {"status": "ok", "summary": "15 entries, 0 violations"},
                    ["gallery: ok"],
                ),
            ),
            mock.patch.object(X, "write_json", side_effect=fake_write_json),
            mock.patch.object(X, "emit_summary"),
        ):
            rc = X.cmd_check(argparse.Namespace())

        self.assertEqual(rc, 0)
        steps = {s["step"]: s["status"] for s in captured["payload"]["steps"]}  # type: ignore[index]
        self.assertEqual(steps["react"], "ok")
        self.assertEqual(steps["gallery"], "ok")

    def test_cmd_check_surfaces_gallery_fail_lines_within_budget(self) -> None:
        emitted: list[str] = []

        def fake_emit(lines: list[str]) -> None:
            emitted.extend(lines)

        gallery_fail_lines = [
            "gallery: fail (15 entries, 1 violations)",
            "contact_sheet: out/gallery/contact_sheet.png",
            "manifest: out/gallery/manifest.json",
            "report: out/gallery.json",
            "log: out/gallery.log",
            "$ nice -n 15 build/linux-debug/tools/spectrae_gallery --out-dir out/gallery",
            "spectrae_gallery: fail entries=15 violations=1",
            "  FAIL [overlay_default/tv] tv_overscan (brand_title): outside safe area",
        ]

        with (
            mock.patch.object(X, "scan_dependencies", return_value=[]),
            mock.patch.object(X, "run_tool_unit_tests", return_value=(True, "OK")),
            mock.patch.object(
                X,
                "run_build",
                return_value=(0, {"status": "ok", "duration_s": 1.0}, ["build: ok"]),
            ),
            mock.patch.object(
                X,
                "run_test",
                return_value=(0, {"status": "ok", "summary": "passed"}, ["test: ok"]),
            ),
            mock.patch.object(
                X,
                "run_react",
                return_value=(0, {"status": "ok", "summary": "2 presets ok"}, ["react: ok"]),
            ),
            mock.patch.object(
                X,
                "run_gallery",
                return_value=(
                    1,
                    {"status": "fail", "summary": "15 entries, 1 violations"},
                    gallery_fail_lines,
                ),
            ),
            mock.patch.object(X, "write_json", return_value=REPO_ROOT / "out" / "check.json"),
            mock.patch.object(X, "emit_summary", side_effect=fake_emit),
        ):
            rc = X.cmd_check(argparse.Namespace())

        self.assertEqual(rc, 1)
        self.assertLessEqual(len(emitted), 10)
        self.assertTrue(any("FAIL [overlay_default/tv]" in line for line in emitted))

    def test_cmd_check_gallery_fallback_skips_command_echo_line(self) -> None:
        emitted: list[str] = []

        gallery_fail_lines = [
            "gallery: fail (failed (rc=2))",
            "contact_sheet: out/gallery/contact_sheet.png",
            "manifest: out/gallery/manifest.json",
            "report: out/gallery.json",
            "log: out/gallery.log",
            "$ nice -n 15 build/linux-debug/tools/spectrae_gallery --out-dir out/gallery",
            "spectrae_gallery error: boom",
        ]

        with (
            mock.patch.object(X, "scan_dependencies", return_value=[]),
            mock.patch.object(X, "run_tool_unit_tests", return_value=(True, "OK")),
            mock.patch.object(
                X,
                "run_build",
                return_value=(0, {"status": "ok", "duration_s": 1.0}, ["build: ok"]),
            ),
            mock.patch.object(
                X,
                "run_test",
                return_value=(0, {"status": "ok", "summary": "passed"}, ["test: ok"]),
            ),
            mock.patch.object(
                X,
                "run_react",
                return_value=(0, {"status": "ok", "summary": "2 presets ok"}, ["react: ok"]),
            ),
            mock.patch.object(
                X,
                "run_gallery",
                return_value=(
                    1,
                    {"status": "fail", "summary": "failed (rc=2)"},
                    gallery_fail_lines,
                ),
            ),
            mock.patch.object(X, "write_json", return_value=REPO_ROOT / "out" / "check.json"),
            mock.patch.object(X, "emit_summary", side_effect=emitted.extend),
        ):
            rc = X.cmd_check(argparse.Namespace())

        self.assertEqual(rc, 1)
        self.assertLessEqual(len(emitted), 10)
        self.assertTrue(any("spectrae_gallery error: boom" in line for line in emitted))
        self.assertFalse(any(line.lstrip().startswith("$ ") for line in emitted))


if __name__ == "__main__":
    unittest.main()
