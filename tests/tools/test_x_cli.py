"""Unit tests for ./x build/test throttling, preset defaults, and locking."""

from __future__ import annotations

import argparse
import contextlib
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from xlib_path import REPO_ROOT

from xlib import (
    build,
    check,
    cli,
    clang_format,
    common,
    doctor,
    format_check,
    framerate,
    gallery,
    lint_deps,
    lock,
    procutil,
    react,
    test,
    triage,
)


class XEntrypointTest(unittest.TestCase):
    def test_x_runs_the_package_from_any_directory(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            # A copy of the entrypoint and package, so the real out/ reports stay untouched.
            copy = Path(tmp) / "repo"
            shutil.copytree(REPO_ROOT / "tools" / "xlib", copy / "tools" / "xlib")
            shutil.copy(REPO_ROOT / "x", copy / "x")
            (copy / "core").mkdir()
            (copy / "core" / "bad.cpp").write_text('#include "app/session.hpp"\n', encoding="utf-8")
            proc = subprocess.run(
                [sys.executable, str(copy / "x"), "lint-deps"],
                cwd=tmp,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                check=False,
            )
            self.assertEqual(proc.returncode, 1, proc.stdout)
            self.assertIn("lint-deps: fail (1 violations)", proc.stdout)
            self.assertTrue((copy / "out" / "lint-deps.json").is_file())


class XCliTest(unittest.TestCase):
    def test_default_preset_by_platform(self) -> None:
        self.assertEqual(build.default_preset("Linux"), "linux-debug")
        self.assertEqual(build.default_preset("Windows"), "windows-msvc")
        self.assertEqual(build.default_preset("Darwin"), "linux-debug")

    def test_default_jobs_throttled(self) -> None:
        empty_env: dict[str, str] = {}
        self.assertEqual(procutil.default_jobs(1, empty_env), 2)
        self.assertEqual(procutil.default_jobs(2, empty_env), 2)
        self.assertEqual(procutil.default_jobs(4, empty_env), 2)
        self.assertEqual(procutil.default_jobs(6, empty_env), 4)
        self.assertEqual(procutil.default_jobs(8, empty_env), 6)
        self.assertEqual(procutil.default_jobs(16, empty_env), 12)
        self.assertEqual(procutil.default_jobs(0, empty_env), 2)
        self.assertEqual(procutil.default_jobs(8, {"SPECTRAE_JOBS": "5"}), 5)
        self.assertEqual(procutil.default_jobs(8, {"SPECTRAE_JOBS": "0"}), 6)
        self.assertEqual(procutil.default_jobs(8, {"SPECTRAE_JOBS": "nope"}), 6)

    def test_build_env_sets_ccache_defaults_without_overriding(self) -> None:
        repo = Path("/repo")
        env = procutil.build_env(repo, {})
        self.assertEqual(env["CCACHE_NOHASHDIR"], "1")
        self.assertEqual(env["CCACHE_BASEDIR"], str(repo))

        opt_out = procutil.build_env(
            repo,
            {"CCACHE_HASHDIR": "true", "CCACHE_BASEDIR": "/custom"},
        )
        self.assertNotIn("CCACHE_NOHASHDIR", opt_out)
        self.assertEqual(opt_out["CCACHE_HASHDIR"], "true")
        self.assertEqual(opt_out["CCACHE_BASEDIR"], "/custom")

    def test_build_env_leaves_out_the_windows_path_of_wsl(self) -> None:
        path = os.pathsep.join(["/usr/bin", "/mnt/c/Windows/System32", "/home/me/bin"])
        with mock.patch.object(platform, "release", return_value="6.18.58.1-microsoft-standard-WSL2"):
            env = procutil.build_env(Path("/repo"), {"PATH": path})
        self.assertEqual(env["PATH"], os.pathsep.join(["/usr/bin", "/home/me/bin"]))
        # Elsewhere /mnt may hold a disk with the tools on it.
        with mock.patch.object(platform, "release", return_value="6.8.0-31-generic"):
            env = procutil.build_env(Path("/repo"), {"PATH": path})
        self.assertEqual(env["PATH"], path)

    def test_run_build_skips_reconfigure_when_build_ninja_is_fresh(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp) / "build" / "linux-debug"
            build_dir.mkdir(parents=True)
            build_ninja = build_dir / "build.ninja"
            build_ninja.write_text("# ninja\n", encoding="utf-8")
            presets_mtime = (REPO_ROOT / "CMakePresets.json").stat().st_mtime
            os.utime(build_ninja, (presets_mtime + 10, presets_mtime + 10))
            calls: list[tuple[list[str], dict[str, str] | None]] = []

            def fake_run(cmd, **kwargs):
                calls.append((list(cmd), kwargs.get("env")))
                return subprocess.CompletedProcess(args=cmd, returncode=0, stdout="ok\n")

            with (
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=[]),
                mock.patch.object(lock, "acquire_build_lock", return_value=contextlib.nullcontext()),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
                mock.patch.object(common, "write_log", return_value=REPO_ROOT / "out" / "build.log"),
                mock.patch.object(common, "write_json", return_value=REPO_ROOT / "out" / "build.json"),
            ):
                rc, payload, _lines = build.run_build("linux-debug", 6)
                self.assertEqual(rc, 0)
                self.assertFalse(payload["configured"])
                self.assertEqual(len(calls), 1)
                self.assertEqual(calls[0][0][:2], ["cmake", "--build"])
                self.assertIsNotNone(calls[0][1])
                self.assertEqual(calls[0][1]["CCACHE_NOHASHDIR"], "1")

                calls.clear()
                os.utime(build_ninja, (presets_mtime - 10, presets_mtime - 10))
                rc_stale, payload_stale, _lines_stale = build.run_build("linux-debug", 6)
                self.assertEqual(rc_stale, 0)
                self.assertTrue(payload_stale["configured"])
                self.assertEqual(len(calls), 2)
                self.assertEqual(calls[0][0][:2], ["cmake", "--preset"])

                calls.clear()
                os.utime(build_ninja, (presets_mtime + 10, presets_mtime + 10))
                rc2, payload2, _lines2 = build.run_build("linux-debug", 6, reconfigure=True)
                self.assertEqual(rc2, 0)
                self.assertTrue(payload2["configured"])
                self.assertEqual(len(calls), 2)
                self.assertEqual(calls[0][0][:2], ["cmake", "--preset"])
                self.assertEqual(calls[1][0][:2], ["cmake", "--build"])

                # A release tag configures, and so does the next build without one.
                calls.clear()
                cache = build_dir / "CMakeCache.txt"
                build.run_build("linux-debug", 6, release_version="1.2.3")
                self.assertIn("-DSPECTRAE_RELEASE_VERSION=1.2.3", calls[0][0])
                cache.write_text("SPECTRAE_RELEASE_VERSION:STRING=1.2.3\n", encoding="utf-8")
                calls.clear()
                build.run_build("linux-debug", 6, release_version="1.2.3")
                self.assertEqual(len(calls), 1)
                calls.clear()
                build.run_build("linux-debug", 6)
                self.assertIn("-DSPECTRAE_RELEASE_VERSION=", calls[0][0])

    def test_throttle_prefix_non_linux_is_empty(self) -> None:
        self.assertEqual(procutil.throttle_prefix(include_ionice=True, system_name="Windows"), [])
        self.assertEqual(procutil.throttle_prefix(include_ionice=False, system_name="Windows"), [])

    def test_load_preset_info_reads_cmake_presets(self) -> None:
        linux_dir, linux_cfg = build.load_preset_info("linux-debug")
        self.assertEqual(linux_dir, REPO_ROOT / "build" / "linux-debug")
        self.assertIsNone(linux_cfg)

        win_dir, win_cfg = build.load_preset_info("windows-msvc")
        self.assertEqual(win_dir, REPO_ROOT / "build" / "windows-msvc")
        self.assertIsNone(win_cfg)

    def test_acquire_build_lock_creates_parent_dir(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            lock_path = Path(tmp) / "nested" / "spectrae-build.lock"
            with lock.acquire_build_lock(lock_path):
                self.assertTrue(lock_path.parent.is_dir())

    @unittest.skipIf(lock.fcntl is None, "fcntl locking is POSIX-only")
    def test_acquire_build_lock_is_mutually_exclusive(self) -> None:
        import fcntl

        with tempfile.TemporaryDirectory() as tmp:
            lock_path = Path(tmp) / "nested" / "spectrae-build.lock"
            with lock.acquire_build_lock(lock_path):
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
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=[]),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
                mock.patch.object(common, "write_log", return_value=REPO_ROOT / "out" / "test.log"),
                mock.patch.object(common, "write_json", return_value=REPO_ROOT / "out" / "test.json"),
            ):
                rc, payload, lines = test.run_test("linux-debug", test_filter="missing_xyz")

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
            mock.patch.object(procutil, "probe_cmd", return_value=(True, "ok")),
            mock.patch.object(doctor, "probe_header", return_value=True),
            mock.patch.object(shutil, "which", return_value="/usr/bin/adb"),
            mock.patch.object(common, "write_json", side_effect=fake_write_json),
            mock.patch.object(common, "emit_summary"),
        ):
            rc = doctor.cmd_doctor(argparse.Namespace())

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
            mock.patch.object(platform, "system", return_value="Linux"),
            mock.patch.object(procutil, "probe_cmd", side_effect=fake_probe_cmd),
            mock.patch.object(doctor, "probe_header", return_value=True),
            mock.patch.object(shutil, "which", return_value="/usr/bin/adb"),
            mock.patch.object(common, "write_json", side_effect=fake_write_json),
            mock.patch.object(common, "emit_summary"),
        ):
            rc = doctor.cmd_doctor(argparse.Namespace())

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

            violations = lint_deps.scan_dependencies(root)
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

        with mock.patch.object(common, "write_json", side_effect=fake_write_json):
            rc, payload, lines = react.run_react("windows-msvc", system_name="Windows")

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
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=["nice", "-n", "15"]),
                mock.patch.dict(os.environ, {"DISPLAY": ":0", "WAYLAND_DISPLAY": "wayland-0"}),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
            ):
                rc, payload, lines = react.run_react("linux-debug", system_name="Linux")
                default_cmd = list(recorded_cmd)
                recorded_cmd.clear()
                react.run_react("linux-debug", system_name="Linux", bass_reaction=0)
                bass_cmd = list(recorded_cmd)
                recorded_cmd.clear()
                react.run_react("linux-debug", system_name="Linux", presets_csv="milk:a.milk")

            self.assertNotIn("--bass-reaction", default_cmd)
            self.assertNotIn("--presets", default_cmd)
            self.assertEqual(bass_cmd, [*default_cmd, "--bass-reaction", "0"])
            self.assertEqual(recorded_cmd, [*default_cmd, "--presets", "milk:a.milk"])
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
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=["nice", "-n", "15"]),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
            ):
                rc, payload, lines = gallery.run_gallery("linux-debug", system_name="Linux")

            self.assertEqual(manifest_existed_before_run, [False])
            self.assertEqual(rc, 0)
            self.assertEqual(payload["status"], "ok")
            self.assertEqual(payload["entry_count"], 15)
            self.assertEqual(payload["violation_count"], 0)
            self.assertIn("15 entries, 0 violations", lines[0])
            self.assertEqual(recorded_cmd[:4], ["nice", "-n", "15", str(gallery_bin)])
            self.assertEqual(recorded_cmd[-2:], ["--jobs", str(procutil.default_jobs())])
            self.assertLessEqual(len(lines), 10)
            self.assertIn("gallery: ok", lines[0])

    def test_run_gallery_lint_only_leaves_the_pictures_alone(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = Path(tmp) / "build"
            gallery_bin = build_dir / "tools" / "spectrae_gallery"
            gallery_bin.parent.mkdir(parents=True)
            gallery_bin.write_text("", encoding="utf-8")
            out_dir = Path(tmp) / "out"
            pictures = out_dir / "gallery" / "manifest.json"
            pictures.parent.mkdir(parents=True)
            pictures.write_text("pictures", encoding="utf-8")
            recorded_cmd: list[str] = []

            def fake_run(cmd, **_kwargs):
                recorded_cmd.extend(cmd)
                manifest = out_dir / "gallery_lint" / "manifest.json"
                manifest.parent.mkdir(parents=True)
                manifest.write_text(
                    '{"status": "ok", "entry_count": 15, "contact_sheet": ""}', encoding="utf-8"
                )
                return subprocess.CompletedProcess(args=cmd, returncode=0, stdout="ok\n")

            with (
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
            ):
                rc, _payload, lines = gallery.run_gallery(
                    "linux-debug", system_name="Linux", lint_only=True
                )

            self.assertEqual(rc, 0)
            self.assertEqual(recorded_cmd[-1], "--lint-only")
            self.assertIn("contact_sheet: none", lines[1])
            self.assertEqual(pictures.read_text(encoding="utf-8"), "pictures")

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
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=[]),
                mock.patch.object(
                    subprocess,
                    "run",
                    return_value=subprocess.CompletedProcess(
                        args=[], returncode=2, stdout="spectrae_gallery error: boom\n"
                    ),
                ),
            ):
                rc, payload, lines = gallery.run_gallery("linux-debug", system_name="Linux")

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
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=[]),
                mock.patch.object(subprocess, "run", side_effect=fake_fail_run),
            ):
                rc, payload, lines = gallery.run_gallery("windows-msvc", system_name="Windows")

            self.assertEqual(rc, 1)
            self.assertEqual(payload["status"], "fail")
            self.assertEqual(payload["violation_count"], 2)
            self.assertLessEqual(len(lines), 10)
            self.assertIn("gallery: fail", lines[0])

    def test_run_triage_skips_on_windows(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(common, "OUT_DIR", Path(tmp)):
            rc, payload, lines = triage.run_triage("windows-msvc", system_name="Windows")
        self.assertEqual(rc, 0)
        self.assertEqual(payload["status"], "skipped")
        self.assertIn("triage: skipped", lines[0])

    def test_run_triage_skips_when_projectm_is_off(self) -> None:
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(common, "OUT_DIR", Path(tmp)),
            mock.patch.object(build, "load_preset_info", return_value=(Path(tmp) / "build", None)),
        ):
            rc, payload, lines = triage.run_triage("linux-debug", ensure_build=False, system_name="Linux")
        self.assertEqual(rc, 0)
        self.assertEqual(payload["status"], "skipped")
        self.assertIn("SPECTRAE_ENABLE_PROJECTM=OFF", lines[0])

    def test_extract_zip_cached_reuses_extraction(self) -> None:
        import zipfile

        with tempfile.TemporaryDirectory() as tmp:
            zip_path = Path(tmp) / "presets.zip"
            with zipfile.ZipFile(zip_path, "w") as archive:
                archive.writestr("pack/a.milk", "[preset00]\n")
            dest = Path(tmp) / "cache"
            triage.extract_zip_cached(zip_path, dest)
            self.assertTrue((dest / "pack" / "a.milk").is_file())

            (dest / "pack" / "a.milk").unlink()
            triage.extract_zip_cached(zip_path, dest)
            self.assertFalse((dest / "pack" / "a.milk").exists(), "unchanged zip is not re-extracted")

            with zipfile.ZipFile(zip_path, "w") as archive:
                archive.writestr("pack/b.milk", "[preset00]\n" * 4)
            triage.extract_zip_cached(zip_path, dest)
            self.assertTrue((dest / "pack" / "b.milk").is_file())

    def test_run_triage_extracts_assets_and_summarizes_manifest(self) -> None:
        import json
        import zipfile

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "assets").mkdir()
            with zipfile.ZipFile(root / "assets" / "presets.zip", "w") as archive:
                archive.writestr("pack/a.milk", "[preset00]\n")
            with zipfile.ZipFile(root / "assets" / "textures.zip", "w") as archive:
                archive.writestr("textures/clouds.jpg", "jpg")
            build_dir = root / "build"
            triage_bin = build_dir / "tools" / "spectrae_triage"
            triage_bin.parent.mkdir(parents=True)
            triage_bin.write_text("", encoding="utf-8")
            out_dir = root / "out"
            manifest = {
                "version": 1,
                "generated_by": "spectrae_triage",
                "counts": {"tv_safe": 1, "desktop_only": 1, "blocked": 2},
                "presets": [
                    {"id": "a", "tier": "tv-safe", "reason": ""},
                    {"id": "b", "tier": "desktop-only", "reason": ""},
                    {"id": "c", "tier": "blocked", "reason": "load failed"},
                    {"id": "d", "tier": "blocked", "reason": "frozen: no motion between frames"},
                ],
            }
            recorded: dict[str, object] = {}

            def fake_run(cmd, env=None, **_kwargs):
                recorded["cmd"] = cmd
                recorded["env"] = env
                out = Path(cmd[cmd.index("--out") + 1])
                out.parent.mkdir(parents=True, exist_ok=True)
                out.write_text(json.dumps(manifest), encoding="utf-8")
                return subprocess.CompletedProcess(args=cmd, returncode=0, stdout="ok\n")

            with (
                mock.patch.object(common, "REPO_ROOT", root),
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=[]),
                mock.patch.dict(os.environ, {"DISPLAY": ":0", "WAYLAND_DISPLAY": "wayland-0"}),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
            ):
                rc, payload, lines = triage.run_triage("linux-debug", limit=30, seed=42, system_name="Linux")
                plain_cmd = recorded["cmd"]
                triage.run_triage("linux-debug", flashes=True, system_name="Linux")
                flashes_cmd = recorded["cmd"]

            cmd = plain_cmd
            env = recorded["env"]
            assert isinstance(cmd, list) and isinstance(env, dict)
            self.assertNotIn("--flashes", cmd)
            self.assertIn("--flashes", flashes_cmd)
            self.assertEqual(rc, 0)
            self.assertEqual(cmd[0], str(triage_bin))
            presets_dir = Path(cmd[cmd.index("--presets-dir") + 1])
            self.assertTrue((presets_dir / "pack" / "a.milk").is_file())
            self.assertTrue(presets_dir.is_relative_to(out_dir / "triage" / "cache"))
            textures_dir = Path(cmd[cmd.index("--textures-dir") + 1])
            self.assertTrue((textures_dir / "textures" / "clouds.jpg").is_file())
            self.assertEqual(cmd[cmd.index("--limit") + 1], "30")
            self.assertEqual(cmd[cmd.index("--seed") + 1], "42")
            self.assertEqual(
                Path(cmd[cmd.index("--timings-out") + 1]), out_dir / "triage" / "timings.json"
            )
            self.assertEqual(env.get("LIBGL_ALWAYS_SOFTWARE"), "1")
            self.assertEqual(env.get("LP_NUM_THREADS"), "0")
            self.assertNotIn("DISPLAY", env)
            self.assertNotIn("WAYLAND_DISPLAY", env)
            self.assertEqual(payload["counts"], manifest["counts"])
            self.assertEqual(payload["blocked_reasons"], {"load failed": 1, "frozen": 1})
            self.assertIn("tv-safe=1, desktop-only=1, blocked=2", lines[0])
            self.assertTrue((out_dir / "triage.json").is_file())
            self.assertLessEqual(len(lines), 10)

    @unittest.skipIf(os.name == "nt", "the stand-in tool is a script with a shebang")
    def test_run_framerate_merges_the_parts_and_counts_what_differs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            binary = root / "build" / "tools" / "spectrae_framerate"
            binary.parent.mkdir(parents=True)
            # Preset "0" is twice as fast at 30 fps and flashes more, "1" is the same as at 60 fps.
            binary.write_text(
                f"#!{sys.executable}\n"
                "import json, sys\n"
                "arg = lambda name: sys.argv[sys.argv.index(name) + 1]\n"
                "shard = arg('--shard').split('/')[0]\n"
                "run = dict(brightness=0.5, motion=0.1, turnover=0.2, detail=0.1, cost_ms=2.0,\n"
                "           repeated=0.0, flashes=0)\n"
                "run['mixed'] = dict(run, detail=0.05)\n"
                "off = dict(run, motion=0.2, flashes=4) if shard == '0' else run\n"
                "preset = {'id': shard, '60': run, 'noise': {'flashes': 1}, '30': off,\n"
                "          '30_differs': ['motion'] if shard == '0' else []}\n"
                "json.dump([preset], open(arg('--out'), 'w'))\n"
                "sys.exit(int(arg('--filter') == 'broken'))\n",
                encoding="utf-8",
            )
            binary.chmod(0o755)
            with (
                mock.patch.object(common, "OUT_DIR", root / "out"),
                mock.patch.object(build, "load_preset_info", return_value=(root / "build", None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=[]),
                mock.patch.object(procutil, "default_jobs", return_value=2),
            ):
                rc, payload, lines = framerate.run_framerate("linux-debug", [30], system_name="Linux")
                broken_rc, broken, _ = framerate.run_framerate(
                    "linux-debug", [30], "broken", system_name="Linux"
                )
        self.assertEqual(rc, 0)
        self.assertEqual([p["id"] for p in payload["presets"]], ["0", "1"])
        summary = payload["rates"]["30"]
        self.assertEqual(summary["differing"], {"0": ["motion"]})
        self.assertEqual(summary["ratios"]["motion"], round(2**0.5, 3))
        self.assertEqual(summary["ratios"]["brightness"], 1.0)
        self.assertEqual(summary["mixed_ratios"]["detail"], 0.5)
        self.assertEqual(summary["flashing_more"], ["0"])
        self.assertIn("1 differ", lines[2])
        self.assertEqual((broken_rc, broken["status"]), (1, "fail"))

    def test_run_framerate_is_skipped_on_windows(self) -> None:
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.object(common, "OUT_DIR", Path(tmp)),
        ):
            rc, payload, _ = framerate.run_framerate("windows-msvc", [30], system_name="Windows")
        self.assertEqual((rc, payload["status"]), (0, "skipped"))

    def test_run_triage_removes_stale_outputs_when_binary_fails(self) -> None:
        import zipfile

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "assets").mkdir()
            with zipfile.ZipFile(root / "assets" / "presets.zip", "w") as archive:
                archive.writestr("pack/a.milk", "[preset00]\n")
            build_dir = root / "build"
            triage_bin = build_dir / "tools" / "spectrae_triage"
            triage_bin.parent.mkdir(parents=True)
            triage_bin.write_text("", encoding="utf-8")
            out_dir = root / "out"
            (out_dir / "triage").mkdir(parents=True)
            manifest_path = out_dir / "triage" / "manifest.json"
            timings_path = out_dir / "triage" / "timings.json"
            manifest_path.write_text(
                '{"version": 1, "counts": {"tv_safe": 9}, "presets": []}', encoding="utf-8"
            )
            timings_path.write_text("{}", encoding="utf-8")
            recorded: dict[str, object] = {}

            def fake_run(cmd, env=None, **_kwargs):
                recorded["env"] = env
                return subprocess.CompletedProcess(
                    args=cmd, returncode=1, stdout="spectrae_triage error: boom\n"
                )

            with (
                mock.patch.object(common, "REPO_ROOT", root),
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(build, "load_preset_info", return_value=(build_dir, None)),
                mock.patch.object(procutil, "throttle_prefix", return_value=[]),
                mock.patch.dict(os.environ, {"LP_NUM_THREADS": "4"}),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
            ):
                rc, payload, lines = triage.run_triage("linux-debug", system_name="Linux")

            self.assertEqual(rc, 1)
            self.assertEqual(payload["status"], "fail")
            self.assertEqual(payload["counts"], {})
            self.assertFalse(manifest_path.exists())
            self.assertFalse(timings_path.exists())
            self.assertIn("boom", "\n".join(lines))
            env = recorded["env"]
            assert isinstance(env, dict)
            self.assertEqual(env.get("LP_NUM_THREADS"), "4", "a caller's LP_NUM_THREADS wins")

    def test_triage_rejects_negative_limit_and_seed(self) -> None:
        parser = cli.build_parser()
        self.assertEqual(parser.parse_args(["triage", "--limit", "20", "--seed", "0"]).limit, 20)
        for flag in ("--limit", "--seed"):
            with (
                self.subTest(flag=flag),
                mock.patch("sys.stderr"),
                self.assertRaises(SystemExit),
            ):
                parser.parse_args(["triage", flag, "-1"])

    def test_cmd_check_runs_all_steps_including_gallery(self) -> None:
        captured: dict[str, object] = {}

        def fake_write_json(name: str, payload: dict[str, object]) -> Path:
            if name == "check":
                captured["payload"] = payload
            return REPO_ROOT / "out" / f"{name}.json"

        with (
            mock.patch.object(lint_deps, "scan_dependencies", return_value=[]),
            mock.patch.object(
                format_check,
                "run_format",
                return_value=(0, {"status": "ok", "summary": "10 files clean"}, ["format: ok"]),
            ),
            mock.patch.object(check, "run_tool_unit_tests", return_value=(True, "OK")),
            mock.patch.object(
                build,
                "run_build",
                return_value=(0, {"status": "ok", "duration_s": 1.0}, ["build: ok"]),
            ),
            mock.patch.object(
                test,
                "run_test",
                return_value=(0, {"status": "ok", "summary": "passed"}, ["test: ok"]),
            ),
            mock.patch.object(
                react,
                "run_react",
                return_value=(0, {"status": "ok", "summary": "2 presets ok"}, ["react: ok"]),
            ),
            mock.patch.object(
                gallery,
                "run_gallery",
                return_value=(
                    0,
                    {"status": "ok", "summary": "15 entries, 0 violations"},
                    ["gallery: ok"],
                ),
            ),
            mock.patch.object(common, "write_json", side_effect=fake_write_json),
            mock.patch.object(common, "emit_summary"),
        ):
            rc = check.cmd_check(argparse.Namespace())

        self.assertEqual(rc, 0)
        step_names = [s["step"] for s in captured["payload"]["steps"]]  # type: ignore[index]
        self.assertEqual(step_names[:2], ["lint-deps", "format"])
        steps = {s["step"]: s["status"] for s in captured["payload"]["steps"]}  # type: ignore[index]
        self.assertEqual(steps["format"], "ok")
        self.assertEqual(steps["react"], "ok")
        self.assertEqual(steps["gallery"], "ok")

    def test_cmd_check_skips_what_needs_the_build_when_it_fails(self) -> None:
        captured: dict[str, object] = {}
        emitted: list[str] = []

        def fake_write_json(name: str, payload: dict[str, object]) -> Path:
            captured[name] = payload
            return REPO_ROOT / "out" / f"{name}.json"

        with (
            mock.patch.object(lint_deps, "scan_dependencies", return_value=[]),
            mock.patch.object(
                format_check,
                "run_format",
                return_value=(0, {"status": "ok", "summary": "10 files clean"}, ["format: ok"]),
            ),
            mock.patch.object(check, "run_tool_unit_tests", return_value=(False, "FAILED")),
            mock.patch.object(
                build,
                "run_build",
                return_value=(
                    1,
                    {"status": "fail", "duration_s": 1.0},
                    ["build: fail", "report: r", "log: l", "error: no such file"],
                ),
            ),
            mock.patch.object(test, "run_test") as run_test,
            mock.patch.object(react, "run_react") as run_react,
            mock.patch.object(gallery, "run_gallery") as run_gallery,
            mock.patch.object(common, "write_json", side_effect=fake_write_json),
            mock.patch.object(common, "emit_summary", side_effect=emitted.extend),
        ):
            rc = check.cmd_check(argparse.Namespace())

        self.assertEqual(rc, 1)
        for step in (run_test, run_react, run_gallery):
            step.assert_not_called()
        steps = [(s["step"], s["status"]) for s in captured["check"]["steps"]]  # type: ignore[index]
        self.assertEqual(
            steps,
            [
                ("lint-deps", "ok"),
                ("format", "ok"),
                ("tool-tests", "fail"),
                ("build", "fail"),
                ("test", "skipped"),
                ("react", "skipped"),
                ("gallery", "skipped"),
            ],
        )
        self.assertIn("error: no such file", emitted)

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
            mock.patch.object(lint_deps, "scan_dependencies", return_value=[]),
            mock.patch.object(
                format_check,
                "run_format",
                return_value=(0, {"status": "ok", "summary": "10 files clean"}, ["format: ok"]),
            ),
            mock.patch.object(check, "run_tool_unit_tests", return_value=(True, "OK")),
            mock.patch.object(
                build,
                "run_build",
                return_value=(0, {"status": "ok", "duration_s": 1.0}, ["build: ok"]),
            ),
            mock.patch.object(
                test,
                "run_test",
                return_value=(0, {"status": "ok", "summary": "passed"}, ["test: ok"]),
            ),
            mock.patch.object(
                react,
                "run_react",
                return_value=(0, {"status": "ok", "summary": "2 presets ok"}, ["react: ok"]),
            ),
            mock.patch.object(
                gallery,
                "run_gallery",
                return_value=(
                    1,
                    {"status": "fail", "summary": "15 entries, 1 violations"},
                    gallery_fail_lines,
                ),
            ),
            mock.patch.object(common, "write_json", return_value=REPO_ROOT / "out" / "check.json"),
            mock.patch.object(common, "emit_summary", side_effect=fake_emit),
        ):
            rc = check.cmd_check(argparse.Namespace())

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
            mock.patch.object(lint_deps, "scan_dependencies", return_value=[]),
            mock.patch.object(
                format_check,
                "run_format",
                return_value=(0, {"status": "ok", "summary": "10 files clean"}, ["format: ok"]),
            ),
            mock.patch.object(check, "run_tool_unit_tests", return_value=(True, "OK")),
            mock.patch.object(
                build,
                "run_build",
                return_value=(0, {"status": "ok", "duration_s": 1.0}, ["build: ok"]),
            ),
            mock.patch.object(
                test,
                "run_test",
                return_value=(0, {"status": "ok", "summary": "passed"}, ["test: ok"]),
            ),
            mock.patch.object(
                react,
                "run_react",
                return_value=(0, {"status": "ok", "summary": "2 presets ok"}, ["react: ok"]),
            ),
            mock.patch.object(
                gallery,
                "run_gallery",
                return_value=(
                    1,
                    {"status": "fail", "summary": "failed (rc=2)"},
                    gallery_fail_lines,
                ),
            ),
            mock.patch.object(common, "write_json", return_value=REPO_ROOT / "out" / "check.json"),
            mock.patch.object(common, "emit_summary", side_effect=emitted.extend),
        ):
            rc = check.cmd_check(argparse.Namespace())

        self.assertEqual(rc, 1)
        self.assertLessEqual(len(emitted), 10)
        self.assertTrue(any("spectrae_gallery error: boom" in line for line in emitted))
        self.assertFalse(any(line.lstrip().startswith("$ ") for line in emitted))

    def test_discover_format_files_excludes_third_party_build_and_out(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            expected = [
                "adapters/a.cc",
                "app/b.hpp",
                "core/c.cpp",
                "hosts/d.c",
                "ports/e.h",
                "shell/i.cpp",
                "tests/f.cpp",
                "tools/g.hpp",
                "ui/h.cpp",
            ]
            ignored = [
                "third_party/ext.cpp",
                "build/gen.cpp",
                "out/artifact.hpp",
                "hosts/android/build/generated.cpp",
                "hosts/android/app/.cxx/Debug/CMakeCXXCompilerId.cpp",
                "hosts/android/.gradle/cache.c",
                "adapters/third_party/vendored.c",
                "tests/out/scratch.h",
                "docs/readme.md",
                "core/CMakeLists.txt",
            ]
            for rel in expected + ignored:
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("", encoding="utf-8")

            discovered = [p.relative_to(root).as_posix() for p in format_check.discover_format_files(root)]
            self.assertEqual(discovered, sorted(expected))

    def test_run_format_passes_on_clean_files(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            out_dir = root / "out"
            src = root / "core" / "clean.cpp"
            src.parent.mkdir(parents=True, exist_ok=True)
            src.write_text("int main() {\n  return 0;\n}\n", encoding="utf-8")
            recorded_cmd: list[str] = []

            def fake_run(cmd, **_kwargs):
                recorded_cmd.extend(cmd)
                return subprocess.CompletedProcess(args=cmd, returncode=0, stdout="")

            with (
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(clang_format, "find", return_value="/usr/bin/clang-format"),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
            ):
                rc, payload, lines = format_check.run_format(root=root, system_name="Linux")

            self.assertEqual(rc, 0)
            self.assertEqual(payload["status"], "ok")
            self.assertEqual(payload["file_count"], 1)
            self.assertEqual(payload["offending_files"], [])
            self.assertEqual(
                recorded_cmd[:4],
                ["/usr/bin/clang-format", "--dry-run", "--Werror", "--style=file"],
            )
            self.assertIn("core/clean.cpp", recorded_cmd)
            self.assertTrue((out_dir / "format.json").is_file())
            self.assertIn("format: ok", lines[0])

    def test_run_format_fails_on_unformatted_files_and_reports_them(self) -> None:
        import json

        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            out_dir = root / "out"
            for rel in ("core/bad.cpp", "ui/also_bad.hpp"):
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("int x=1;\n", encoding="utf-8")

            diag = (
                "core/bad.cpp:1:6: error: code should be clang-formatted [-Wclang-format-violations]\n"
                "ui/also_bad.hpp:1:6: error: code should be clang-formatted [-Wclang-format-violations]\n"
            )

            with (
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(clang_format, "find", return_value="/usr/bin/clang-format"),
                mock.patch.object(
                    subprocess,
                    "run",
                    return_value=subprocess.CompletedProcess(args=[], returncode=1, stdout=diag),
                ),
            ):
                rc, payload, lines = format_check.run_format(root=root, system_name="Linux")

            self.assertEqual(rc, 1)
            self.assertEqual(payload["status"], "fail")
            self.assertEqual(payload["offending_count"], 2)
            self.assertEqual(payload["offending_files"], ["core/bad.cpp", "ui/also_bad.hpp"])
            written = json.loads((out_dir / "format.json").read_text(encoding="utf-8"))
            self.assertEqual(written["offending_files"], ["core/bad.cpp", "ui/also_bad.hpp"])
            self.assertLessEqual(len(lines), 10)
            self.assertTrue(any("core/bad.cpp" in line for line in lines))
            self.assertTrue(any("ui/also_bad.hpp" in line for line in lines))

    def test_run_format_skips_when_unavailable_on_windows_and_fails_on_linux(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_dir = Path(tmp) / "out"
            with (
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(clang_format, "find", return_value=None),
            ):
                rc_win, payload_win, lines_win = format_check.run_format(system_name="Windows")
                rc_lin, payload_lin, lines_lin = format_check.run_format(system_name="Linux")
                rc_direct_win, payload_direct_win, _ = format_check.run_format(
                    system_name="Windows", skip_missing_on_windows=False
                )

            self.assertEqual(rc_win, 0)
            self.assertEqual(payload_win["status"], "skipped")
            self.assertIn("format: skipped", lines_win[0])

            self.assertEqual(rc_lin, 1)
            self.assertEqual(payload_lin["status"], "fail")
            self.assertIn("clang-format", "\n".join(lines_lin))

            self.assertEqual(rc_direct_win, 1)
            self.assertEqual(payload_direct_win["status"], "fail")

    def test_run_format_fix_invokes_inplace_mode(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            out_dir = root / "out"
            src = root / "app" / "main.cpp"
            src.parent.mkdir(parents=True, exist_ok=True)
            src.write_text("int main(){return 0;}\n", encoding="utf-8")
            recorded_cmd: list[str] = []

            def fake_run(cmd, **_kwargs):
                recorded_cmd.extend(cmd)
                return subprocess.CompletedProcess(args=cmd, returncode=0, stdout="")

            with (
                mock.patch.object(common, "OUT_DIR", out_dir),
                mock.patch.object(clang_format, "find", return_value="/usr/bin/clang-format"),
                mock.patch.object(subprocess, "run", side_effect=fake_run),
            ):
                rc, payload, lines = format_check.run_format(fix=True, root=root, system_name="Linux")

            self.assertEqual(rc, 0)
            self.assertEqual(payload["status"], "ok")
            self.assertEqual(payload["mode"], "fix")
            self.assertEqual(recorded_cmd[:3], ["/usr/bin/clang-format", "-i", "--style=file"])
            self.assertIn("1 files formatted", lines[0])

    def test_cmd_check_surfaces_format_failure_within_line_budget(self) -> None:
        emitted: list[str] = []
        captured: dict[str, object] = {}

        def fake_write_json(name: str, payload: dict[str, object]) -> Path:
            if name == "check":
                captured["payload"] = payload
            return REPO_ROOT / "out" / f"{name}.json"

        with (
            mock.patch.object(lint_deps, "scan_dependencies", return_value=[]),
            mock.patch.object(
                format_check,
                "run_format",
                return_value=(
                    1,
                    {"status": "fail", "summary": "1/10 files unformatted"},
                    [
                        "format: fail (1/10 files unformatted)",
                        "report: out/format.json",
                        "log: out/format.log",
                        "  core/src/wav.cpp",
                    ],
                ),
            ),
            mock.patch.object(check, "run_tool_unit_tests", return_value=(True, "OK")),
            mock.patch.object(
                build,
                "run_build",
                return_value=(0, {"status": "ok", "duration_s": 1.0}, ["build: ok"]),
            ),
            mock.patch.object(
                test,
                "run_test",
                return_value=(0, {"status": "ok", "summary": "passed"}, ["test: ok"]),
            ),
            mock.patch.object(
                react,
                "run_react",
                return_value=(0, {"status": "ok", "summary": "2 presets ok"}, ["react: ok"]),
            ),
            mock.patch.object(
                gallery,
                "run_gallery",
                return_value=(
                    0,
                    {"status": "ok", "summary": "15 entries, 0 violations"},
                    ["gallery: ok"],
                ),
            ),
            mock.patch.object(common, "write_json", side_effect=fake_write_json),
            mock.patch.object(common, "emit_summary", side_effect=emitted.extend),
        ):
            rc = check.cmd_check(argparse.Namespace())

        self.assertEqual(rc, 1)
        self.assertLessEqual(len(emitted), 10)
        steps = {s["step"]: s["status"] for s in captured["payload"]["steps"]}  # type: ignore[index]
        self.assertEqual(steps["format"], "fail")
        self.assertTrue(any("format: fail" in line for line in emitted))
        self.assertTrue(any("core/src/wav.cpp" in line for line in emitted))


if __name__ == "__main__":
    unittest.main()
