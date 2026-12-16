"""Hermetic tests for `./x hw phone`: a fake adb, a recorded device report, and no hardware."""

from __future__ import annotations

import argparse
import contextlib
import copy
import io
import json
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from test_x_cli import REPO_ROOT, load_x_module

X = load_x_module()

FIXTURE = REPO_ROOT / "tests" / "tools" / "fixtures" / "hw_phone_selftest.json"
REPORT = json.loads(FIXTURE.read_text(encoding="utf-8"))
PNG = X.PNG_SIGNATURE + b"image"
SERIAL = "RFCY70WKZ5F"
ADB_EXE = "/mnt/c/sdk/platform-tools/adb.exe"


class FakeAdb:
    """Stands in for subprocess.run: answers the adb (and wslpath) calls of a selftest run."""

    def __init__(self, **options) -> None:
        self.devices = options.get("devices", [(SERIAL, "device")])
        self.report = options.get("report", REPORT)  # None: the app never writes one.
        self.alive = options.get("alive", True)
        self.install = options.get("install", "Success\n")
        self.granted = options.get("granted", True)
        self.screenshot = options.get("screenshot", PNG)
        self.logcat = options.get(
            "logcat", "01-01 00:00:00.000  42  43 I SDL: spectrae-selftest: exit result=clean\n"
        )
        self.run_id = ""
        self.calls: list[list[str]] = []

    def __call__(self, cmd, **_kwargs) -> subprocess.CompletedProcess:
        self.calls.append([str(part) for part in cmd])
        if cmd[0] == "wslpath":
            return subprocess.CompletedProcess(cmd, 0, "\\\\wsl\\app-debug.apk\n")
        args = self.calls[-1][1:]
        if args[:1] == ["-s"]:
            args = args[2:]
        rc, out = self.answer(args)
        return subprocess.CompletedProcess(cmd, rc, out if isinstance(out, bytes) else out.encode())

    def answer(self, args: list[str]) -> tuple[int, str | bytes]:
        joined = " ".join(args)
        if args[0] == "devices":
            rows = "".join(f"{serial}\t{state}\n" for serial, state in self.devices)
            return 0, "List of devices attached\r\n" + rows
        if args[0] == "install":
            return 0, self.install
        if "getprop" in args:
            props = {
                "ro.product.manufacturer": "samsung",
                "ro.product.model": "SM-F966B",
                "ro.build.version.release": "17",
                "ro.build.version.sdk": "37",
                "ro.product.cpu.abi": "arm64-v8a",
            }
            return 0, props[args[-1]] + "\n"
        if "dumpsys package" in joined:
            return 0, f"      {X.RECORD_AUDIO}: granted={'true' if self.granted else 'false'}\n"
        if "am start" in joined:
            self.run_id = args[args.index("spectrae.selftest.run-id") + 1]
            return 0, "Status: ok\n"
        if "run-as" in args and "cat" in args:
            if self.report is None:
                return 1, "cat: No such file or directory\n"
            return 0, json.dumps({**self.report, "run_id": self.run_id})
        if "thermalservice" in args:
            return 0, "IsStatusOverride: false\nThermal Status: 1\n"
        if "pidof" in args:
            return (0, "42\n") if self.alive else (1, "")
        if "screencap" in args:
            return 0, self.screenshot
        if args[0] == "logcat":
            return 0, "" if "-c" in args else self.logcat
        return 0, ""


class FakeTime:
    def __init__(self) -> None:
        self.now = 0.0

    def monotonic(self) -> float:
        return self.now

    def sleep(self, seconds: float) -> None:
        self.now += seconds


class HwPhoneTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out = Path(tmp.name) / "out"
        self.apk = Path(tmp.name) / "app-debug.apk"
        self.apk.write_bytes(b"apk")
        self.clock = FakeTime()
        for patcher in (
            mock.patch.object(X, "OUT_DIR", self.out),
            mock.patch.object(X, "ANDROID_APK", self.apk),
            mock.patch.object(X.time, "monotonic", self.clock.monotonic),
            mock.patch.object(X.time, "sleep", self.clock.sleep),
            mock.patch.object(X.platform, "system", return_value="Linux"),
            mock.patch.object(
                X.shutil, "which", lambda name: ADB_EXE if name == "adb.exe" else None
            ),
            mock.patch.dict(X.os.environ, {}, clear=True),
        ):
            patcher.start()
            self.addCleanup(patcher.stop)

    def run_hw(self, fake: FakeAdb, *argv: str):
        args = X.build_parser().parse_args(["hw", "phone", *argv])
        with mock.patch.object(X.subprocess, "run", fake):
            rc, payload, lines = X.run_hw_phone(args)
        self.assertLessEqual(len(lines), 10)
        self.assertEqual(json.loads((self.out / "hw_phone.json").read_text()), payload)
        return rc, payload, lines

    def test_healthy_run_passes_and_collects_every_field(self) -> None:
        fake = FakeAdb()
        rc, payload, lines = self.run_hw(fake)

        self.assertEqual(payload["failures"], [])
        self.assertEqual((rc, payload["status"]), (0, "ok"))
        self.assertEqual(payload["device"]["model"], "SM-F966B")
        self.assertEqual(payload["device"]["api_level"], 37)
        self.assertEqual(payload["device"]["abi"], "arm64-v8a")
        self.assertIn("Adreno", payload["gl_renderer"])
        for key in ("p50", "p95", "p99"):
            self.assertIn(key, payload["frame_ms"])
        self.assertIn("dropped_frames", payload)
        for key in ("mode", "callbacks_per_second", "underruns", "nonzero_frame_ratio", "peak", "rms"):
            self.assertIn(key, payload["audio"])
        self.assertTrue(payload["clean_exit"])
        self.assertEqual(payload["thermal_status"], 1)
        self.assertEqual((self.out / "hw_phone.png").read_bytes(), PNG)
        self.assertIn("hw phone: ok (SM-F966B, API 37", lines[0])

    def test_uses_adb_exe_with_a_windows_path_and_no_appops(self) -> None:
        fake = FakeAdb()
        self.run_hw(fake)

        self.assertTrue(all(c[0] == ADB_EXE for c in fake.calls if c[0] != "wslpath"))
        install = next(c for c in fake.calls if "install" in c)
        self.assertEqual(install[-1], "\\\\wsl\\app-debug.apk")
        self.assertIn(["-s", SERIAL], [c[1:3] for c in fake.calls])
        commands = [" ".join(c) for c in fake.calls]
        self.assertTrue(any(f"pm grant {X.PACKAGE} {X.RECORD_AUDIO}" in c for c in commands))
        self.assertTrue(any("--ez spectrae.selftest true" in c for c in commands))
        self.assertFalse(any("appops" in c for c in commands))

    def test_find_adb_prefers_adb_exe(self) -> None:
        with mock.patch.object(X.shutil, "which", lambda name: f"/bin/{name}"):
            self.assertEqual(X.find_adb(), "/bin/adb.exe")
        with mock.patch.object(X.shutil, "which", lambda n: "/bin/adb" if n == "adb" else None):
            self.assertEqual(X.find_adb(), "/bin/adb")

    def test_missing_device_fails_fast_with_a_fix_hint(self) -> None:
        fake = FakeAdb(devices=[("emulator-5554", "device")])
        rc, payload, lines = self.run_hw(fake)

        self.assertEqual(rc, 1)
        self.assertEqual(len(fake.calls), 1)
        self.assertEqual(self.clock.now, 0.0)
        self.assertTrue(any("no phone attached" in line and "adb.exe connect" in line for line in lines))

    def test_missing_adb_fails(self) -> None:
        with mock.patch.object(X.shutil, "which", return_value=None):
            rc, payload, _lines = self.run_hw(FakeAdb())
        self.assertEqual(rc, 1)
        self.assertIn("adb not found", payload["failures"][0])

    def test_device_selection(self) -> None:
        rows = X.parse_adb_devices("List of devices attached\nA\tdevice\nB\tunauthorized\nC\tdevice\n")
        self.assertEqual(rows, [("A", "device"), ("B", "unauthorized"), ("C", "device")])
        self.assertEqual(X.select_device(rows, "C"), "C")
        self.assertEqual(X.select_device(rows[:2], None), "A")
        for attached, serial, message in (
            (rows, None, "--serial"),
            (rows, "B", "unauthorized"),
            (rows, "Z", "not attached"),
            (rows[1:2], None, "unauthorized"),
        ):
            with self.assertRaisesRegex(X.HwError, message):
                X.select_device(attached, serial)

    def test_all_black_frames_fail(self) -> None:
        report = copy.deepcopy(REPORT)
        report["video"]["non_black_samples"] = 0
        report["status"], report["failures"] = "fail", ["all-black frames: 19 of 19 samples"]
        rc, payload, lines = self.run_hw(FakeAdb(report=report))

        self.assertEqual(rc, 1)
        self.assertEqual(payload["failures"], ["all-black frames: 19 of 19 samples"])
        self.assertIn("FAIL: all-black frames: 19 of 19 samples", lines)

    def test_silence_fails_unless_allowed(self) -> None:
        report = copy.deepcopy(REPORT)
        report["audio"].update(peak=0.0, rms=0.0, nonzero_frame_ratio=0.0)
        rc, payload, _lines = self.run_hw(FakeAdb(report=report))
        self.assertEqual(rc, 1)
        self.assertIn("missing audio signal", payload["failures"][0])

        rc, payload, lines = self.run_hw(FakeAdb(report=report), "--allow-silence")
        self.assertEqual(rc, 0)
        self.assertIn("missing audio signal", payload["warnings"][0])
        self.assertTrue(any(line.startswith("warn: ") for line in lines))

    def test_timeout_fails_and_stops_the_app(self) -> None:
        fake = FakeAdb(report=None)
        rc, payload, _lines = self.run_hw(fake, "--timeout", "5")

        self.assertEqual(rc, 1)
        self.assertIn("timed out after 5s", payload["failures"][0])
        self.assertIn("force-stop", " ".join(fake.calls[-2]))
        self.assertIsNone(payload["screenshot"])

    def test_crash_without_a_report_fails_early(self) -> None:
        logcat = "01-01 00:00:00.000  42  42 E AndroidRuntime: Process: io.github.bert0ns.spectrae, PID: 42\n"
        rc, payload, _lines = self.run_hw(FakeAdb(report=None, alive=False, logcat=logcat))

        self.assertEqual(rc, 1)
        self.assertIn("app exited without a report", payload["failures"][0])
        self.assertLess(self.clock.now, 10.0)
        self.assertEqual(len(payload["fatal_errors"]), 1)

    def test_fatal_log_and_unclean_exit_fail_a_run_with_a_report(self) -> None:
        logcat = "01-01 00:00:00.000  42  44 F libc: Fatal signal 11 (SIGSEGV)\n"
        rc, payload, _lines = self.run_hw(FakeAdb(logcat=logcat))

        self.assertEqual(rc, 1)
        self.assertFalse(payload["clean_exit"])
        self.assertIn("the app did not exit cleanly after the selftest", payload["failures"])
        self.assertIn("1 fatal log lines", payload["failures"][-1])

    def test_fatal_lines_ignore_other_apps(self) -> None:
        logcat = (
            "01-01 00:00:00.000  99  99 E AndroidRuntime: FATAL EXCEPTION: main\n"
            "01-01 00:00:00.000  99  99 E AndroidRuntime: Process: com.other, PID: 99\n"
            "01-01 00:00:00.000  42  42 I SDL: spectrae: viewport 1x1\n"
        )
        self.assertEqual(X.find_fatal_lines(logcat, {"42"}), [])

    def test_install_and_permission_failures(self) -> None:
        for fake, message in (
            (FakeAdb(install="Failure [INSTALL_FAILED_UPDATE_INCOMPATIBLE]\n"), "adb uninstall"),
            (FakeAdb(granted=False), "not granted"),
        ):
            rc, payload, _lines = self.run_hw(fake)
            self.assertEqual(rc, 1)
            self.assertIn(message, payload["failures"][0])

    def test_missing_apk_is_built_first(self) -> None:
        self.apk.unlink()
        failed = (1, {}, ["android: fail (missing toolchain)"])
        with mock.patch.object(X, "run_android", return_value=failed) as build:
            rc, payload, _lines = self.run_hw(FakeAdb())
        build.assert_called_once()
        self.assertEqual(rc, 1)
        self.assertEqual(payload["failures"], ["android: fail (missing toolchain)"])

    def test_missing_screenshot_fails(self) -> None:
        rc, payload, _lines = self.run_hw(FakeAdb(screenshot=b"error"))
        self.assertEqual(rc, 1)
        self.assertEqual(payload["failures"], ["no screenshot could be captured"])

    def test_screenshot_skips_the_dark_display_of_a_foldable(self) -> None:
        def adb_run(*args, **_kwargs):
            if "-d" not in args:
                return 0, b"[Warning] Multiple displays were found\n" + X.PNG_SIGNATURE + b"a"
            return 0, X.PNG_SIGNATURE + (b"bright inner panel" if "2" in args else b"a")

        adb = mock.Mock()
        adb.run = adb_run
        adb.text.return_value = "Display 1 (HWC display 0)\nDisplay 2 (HWC display 3)\n"
        self.assertEqual(X.take_screenshot(adb), X.PNG_SIGNATURE + b"bright inner panel")

    def test_evaluate_report_gates(self) -> None:
        def failures(**changes):
            report = copy.deepcopy(REPORT)
            report.update(changes)
            return X.evaluate_report(
                report, audio_mode="visualizer", min_fps=50, max_p95_ms=25, allow_silence=False
            )[0]

        self.assertEqual(failures(), [])
        self.assertIn("fps 30.0 below 50", failures(fps=30.0))
        self.assertIn("p95 frame time", failures(frame_ms={"p50": 16.0, "p95": 40.0})[0])
        self.assertIn("rendered 10 of 600", failures(frames_rendered=10)[0])
        self.assertIn("rebuild with --build", failures(schema=0)[0])
        self.assertIn("no audio capture", failures(audio={**REPORT["audio"], "mode": "none"})[0])

    def test_parse_report_rejects_partial_and_stale_files(self) -> None:
        self.assertIsNone(X.parse_report('{"run_id": "a"', "a"))
        self.assertIsNone(X.parse_report('{"run_id": "old"}', "a"))
        self.assertEqual(X.parse_report('{"run_id": "a"}', "a"), {"run_id": "a"})


class HwCommandTest(unittest.TestCase):
    def test_arguments(self) -> None:
        parser = X.build_parser()
        args = parser.parse_args(["hw"])
        self.assertEqual((args.target, args.frames, args.duration, args.audio), ("all", 600, 10, "visualizer"))
        args = parser.parse_args(
            ["hw", "phone", "--serial", "S", "--build", "--frames", "900", "--engine", "projectm"]
        )
        self.assertEqual(
            (args.target, args.serial, args.build, args.frames, args.engine),
            ("phone", "S", True, 900, "projectm"),
        )
        with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
            parser.parse_args(["hw", "phone", "--audio", "playback"])

    def test_firetv_is_deferred(self) -> None:
        with tempfile.TemporaryDirectory(dir=REPO_ROOT) as tmp, mock.patch.object(X, "OUT_DIR", Path(tmp)):
            out = io.StringIO()
            with contextlib.redirect_stdout(out):
                self.assertEqual(X.main(["hw", "firetv"]), 2)
        self.assertIn("M5", out.getvalue())

    def test_all_runs_the_phone_and_notes_firetv(self) -> None:
        lines = [f"line {i}" for i in range(10)]
        out = io.StringIO()
        with mock.patch.object(X, "run_hw_phone", return_value=(1, {}, lines)):
            with contextlib.redirect_stdout(out):
                self.assertEqual(X.cmd_hw(argparse.Namespace(target="all")), 1)
        printed = out.getvalue().splitlines()
        self.assertEqual(len(printed), 10)
        self.assertEqual(printed[-1], "firetv: skipped (deferred to M5)")


if __name__ == "__main__":
    unittest.main()
