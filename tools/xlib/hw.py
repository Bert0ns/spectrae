"""`./x hw`: run a selftest on a device and judge its report."""

from __future__ import annotations

import argparse
import json
import os
import re
import time
from typing import Any

from xlib import adbutil, android, common

HW_ACTIVITY = f"{adbutil.PACKAGE}/.SpectraeActivity"
HW_SCHEMA = 2  # kSelftestSchema in hosts/android/include/hosts/android/selftest.hpp.
RECORD_AUDIO = "android.permission.RECORD_AUDIO"
# Below these, the "live" capture is not hearing any music.
HW_MIN_PEAK = 0.02
HW_MIN_NONZERO_RATIO = 0.1
HW_MIN_CALLBACKS_PER_S = 1.0


def parse_report(text: str, run_id: str) -> dict[str, Any] | None:
    """The device report, or None while the file is missing or belongs to another run."""
    try:
        data = json.loads(text)
    except json.JSONDecodeError:
        return None
    if not isinstance(data, dict) or data.get("run_id") != run_id:
        return None
    return data


def evaluate_report(
    report: dict[str, Any],
    *,
    audio_mode: str,
    min_fps: float,
    max_p95_ms: float,
    allow_silence: bool,
    engine: str = "auto",
) -> tuple[list[str], list[str]]:
    """(failures, warnings) for a device report."""
    if report.get("schema") != HW_SCHEMA:
        return [f"report schema {report.get('schema')} != {HW_SCHEMA}: rebuild with --build"], []
    failures = [str(f) for f in report.get("failures") or []]
    warnings: list[str] = []
    # The report names the engine active at the end, so a mid-run fallback shows up here.
    if engine != "auto" and report.get("engine") != engine:
        failures.append(f"engine {report.get('engine')} does not match requested --engine {engine}")

    def number(*keys: str) -> float | None:
        value: Any = report
        for key in keys:
            value = value.get(key) if isinstance(value, dict) else None
        return float(value) if isinstance(value, (int, float)) else None

    rendered, requested = number("frames_rendered"), number("frames_requested")
    if rendered is None or requested is None or rendered < requested:
        failures.append(f"rendered {report.get('frames_rendered')} of {report.get('frames_requested')} frames")
    samples, non_black = number("video", "samples"), number("video", "non_black_samples")
    if not samples or non_black != samples:
        if not any("black" in f or "sampled" in f for f in failures):
            failures.append(f"non-black frame check failed ({non_black} of {samples} samples)")
    fps = number("fps")
    if fps is None or fps < min_fps:
        failures.append(f"fps {fps} below {min_fps:g}")
    p95 = number("frame_ms", "p95")
    if p95 is None or p95 > max_p95_ms:
        failures.append(f"p95 frame time {p95} ms above {max_p95_ms:g} ms")

    mode = (report.get("audio") or {}).get("mode", "none")
    if mode == "none":
        failures.append("no audio capture backend started")
    elif mode != audio_mode:
        warnings.append(f"capture mode is {mode}, asked for {audio_mode}")
    peak = number("audio", "peak") or 0.0
    nonzero = number("audio", "nonzero_frame_ratio") or 0.0
    rate = number("audio", "callbacks_per_second") or 0.0
    if peak < HW_MIN_PEAK or nonzero < HW_MIN_NONZERO_RATIO or rate < HW_MIN_CALLBACKS_PER_S:
        message = (
            f"missing audio signal (peak={peak:.3f}, nonzero={nonzero:.0%}, {rate:.1f} callbacks/s): "
            "play music on the phone"
        )
        (warnings if allow_silence else failures).append(message)
    return failures, warnings


def _wait_until(timeout: float, probe: Any, interval: float = 1.0) -> Any:
    """probe() until it returns something other than None, or None after `timeout` seconds."""
    deadline = time.monotonic() + timeout
    while True:
        result = probe()
        if result is not None or time.monotonic() >= deadline:
            return result
        time.sleep(interval)


def save_screenshot(adb: adbutil.Adb, payload: dict[str, Any]) -> None:
    png = adbutil.take_screenshot(adb)
    if png is not None:
        path = common.OUT_DIR / "hw_phone.png"
        path.write_bytes(png)
        payload["screenshot"] = common.rel_path(path)


def thermal_status(adb: adbutil.Adb) -> int | None:
    """PowerManager THERMAL_STATUS_*: 0 is none."""
    match = re.search(r"Thermal Status: (\d+)", adb.text("shell", "dumpsys", "thermalservice", check=False))
    return int(match.group(1)) if match else None


def slow_frames_line(slow: dict[str, Any], thermal: tuple[int | None, int | None]) -> str:
    """Dropped frames by cause, and the slowest frames with the longest work measured in each."""
    dropped = [f"{cause} {count}" for cause, count in (slow.get("dropped_by_cause") or {}).items() if count]
    worst = []
    for frame in (slow.get("slowest") or [])[:3]:
        parts = {name: ms for name, ms in frame["ms"].items() if name != "cpu"}  # The sum of the others.
        longest = max(parts, key=parts.__getitem__)
        worst.append(f"{frame['frame_ms']} ms {frame['cause']} ({longest} {parts[longest]})")
    return (
        f"dropped by cause: {', '.join(dropped) or 'none dropped'}; slowest: {', '.join(worst) or '-'}; "
        f"thermal {thermal[0]} -> {thermal[1]}"
    )


def run_selftest_on_device(adb: adbutil.Adb, args: argparse.Namespace, payload: dict[str, Any]) -> None:
    """Installs the APK, runs one selftest, and fills `payload`. Raises HwError."""
    payload["device"] = adbutil.device_info(adb)

    if args.build or not android.ANDROID_APK.is_file():
        rc, _build, lines = android.run_android(android.default_android_jobs())
        if rc != 0:
            raise adbutil.HwError(lines[0])
    install = adb.text("install", "-r", "-d", adb.host_path(android.ANDROID_APK), timeout=300, check=False)
    if "Success" not in install:
        reason = common.tail_lines(install, limit=1)
        hint = f"; adb uninstall {adbutil.PACKAGE}" if "UPDATE_INCOMPATIBLE" in install else ""
        raise adbutil.HwError(f"install failed: {reason[0] if reason else 'no output'}{hint}")

    adb.run("shell", "pm", "grant", adbutil.PACKAGE, RECORD_AUDIO)
    dump = adb.text("shell", "dumpsys", "package", adbutil.PACKAGE)
    if f"{RECORD_AUDIO}: granted=true" not in dump:
        raise adbutil.HwError(f"{RECORD_AUDIO} is still not granted after pm grant")

    run_id = f"{int(time.time())}-{os.getpid()}"
    report_name = f"hw_selftest_{run_id}.json"
    for command in (["input", "keyevent", "KEYCODE_WAKEUP"], ["wm", "dismiss-keyguard"]):
        adb.run("shell", *command, check=False)
    adb.run("shell", "am", "force-stop", adbutil.PACKAGE)
    adb.run("logcat", "-c", check=False)

    extras = ["--ez", "spectrae.selftest", "true", "--es", "audio", args.audio]
    for name, value in (
        ("out", report_name),
        ("run-id", run_id),
        ("frames", args.frames),
        ("seconds", args.duration),
        ("engine", args.engine),
    ):
        extras += ["--es", f"spectrae.selftest.{name}", str(value)]
    payload["thermal_status_start"] = thermal_status(adb)
    started = adb.text("shell", "am", "start", "-W", "-n", HW_ACTIVITY, *extras, timeout=60)
    if re.search(r"^Error", started, re.MULTILINE):
        raise adbutil.HwError(f"am start failed: {common.tail_lines(started, limit=1)[0]}")
    # Three quarters into the shortest possible run: the app is still rendering, and the script
    # has closed the overlay and switched back to the requested engine (at 2/3). It shows the
    # controls from 1/3 to 1/2.
    capture_point = 0.36 if args.screenshot == "overlay" else 0.75
    capture_at = time.monotonic() + capture_point * max(args.duration, args.frames / 60)

    def app_pids() -> list[str]:
        return adbutil.decode(adb.run("shell", "pidof", adbutil.PACKAGE, check=False)[1]).split()

    pids = set(app_pids())  # Its crash lines are ours even after the process is gone.
    dead_polls = 0

    def poll_report() -> tuple[str, dict[str, Any] | None] | None:
        nonlocal dead_polls
        rc, data = adb.run("exec-out", "run-as", adbutil.PACKAGE, "cat", f"files/{report_name}", check=False)
        report = parse_report(adbutil.decode(data), run_id) if rc == 0 else None
        if report is not None:
            return "report", report
        alive = app_pids()
        pids.update(alive)
        dead_polls = 0 if alive else dead_polls + 1
        if alive and payload["screenshot"] is None and time.monotonic() >= capture_at:
            try:
                save_screenshot(adb, payload)
            except adbutil.HwError:
                pass  # The capture after the report is still to come.
        return ("exited", None) if dead_polls >= 3 else None

    timeout = args.timeout or max(args.duration, args.frames / 30) + 45
    try:
        outcome = _wait_until(timeout, poll_report)
        if outcome is not None and outcome[1] is not None:
            payload["selftest"] = outcome[1]
            if payload["screenshot"] is None:  # The report beat the mid-run capture.
                save_screenshot(adb, payload)  # First: the app only holds its last frames briefly.
            payload["thermal_status"] = thermal_status(adb)

            def poll_exit() -> str | None:
                log = adb.text("logcat", "-d", "-v", "threadtime", check=False)
                match = re.search(r"spectrae-selftest: exit result=(\w+)", log)
                return match.group(1) if match else None

            payload["clean_exit"] = _wait_until(30, poll_exit) == "clean"
    finally:
        log = adb.text("logcat", "-d", "-v", "threadtime", check=False)
        payload["log"] = common.rel_path(common.write_log("hw_phone", log))
        payload["fatal_errors"] = adbutil.find_fatal_lines(log, pids)[:20]
        adb.run("shell", "am", "force-stop", adbutil.PACKAGE, check=False)
        adb.run("shell", "run-as", adbutil.PACKAGE, "rm", "-f", f"files/{report_name}", check=False)

    if outcome is None:
        raise adbutil.HwError(
            f"timed out after {timeout:.0f}s waiting for the report: is the phone unlocked with the "
            "screen on? (--build refreshes a stale APK)"
        )
    if outcome[1] is None:
        crash = payload["fatal_errors"]
        raise adbutil.HwError(f"app exited without a report: {crash[0] if crash else 'see ' + payload['log']}")


def run_hw_phone(args: argparse.Namespace) -> tuple[int, dict[str, Any], list[str]]:
    payload: dict[str, Any] = {
        "command": "hw phone",
        "status": "fail",
        "failures": [],
        "warnings": [],
        "device": None,
        "screenshot": None,
        "clean_exit": False,
        "thermal_status_start": None,
        "thermal_status": None,  # When the report arrived.
        "fatal_errors": [],
        "log": None,
        "selftest": None,
    }
    common.OUT_DIR.mkdir(parents=True, exist_ok=True)
    (common.OUT_DIR / "hw_phone.png").unlink(missing_ok=True)  # Never report an earlier run's image.
    failures: list[str] = payload["failures"]
    try:
        exe = adbutil.find_adb()
        if exe is None:
            raise adbutil.HwError("adb not found: install Android platform-tools (adb.exe on the WSL PATH)")
        payload["adb"] = exe
        _rc, listing = adbutil.Adb(exe).run("devices", timeout=20)
        serial = args.serial or os.environ.get("ANDROID_SERIAL")
        adb = adbutil.Adb(exe, adbutil.select_device(adbutil.parse_adb_devices(adbutil.decode(listing)), serial))
        run_selftest_on_device(adb, args, payload)
    except adbutil.HwError as exc:
        failures.append(str(exc))

    report = payload["selftest"]
    if report is not None:
        found, warnings = evaluate_report(
            report,
            audio_mode=args.audio,
            min_fps=args.min_fps,
            max_p95_ms=args.max_p95_ms,
            allow_silence=args.allow_silence,
            engine=args.engine,
        )
        failures += found
        payload["warnings"] += warnings
        # The fields of issue #39, at the top level of out/hw_phone.json.
        for key in ("gl_renderer", "engine", "fps", "frame_ms", "dropped_frames", "audio", "video"):
            payload[key] = report.get(key)
        if payload["screenshot"] is None:
            failures.append("no screenshot could be captured")
        if not payload["clean_exit"]:
            failures.append("the app did not exit cleanly after the selftest")
    if payload["fatal_errors"]:
        failures.append(f"{len(payload['fatal_errors'])} fatal log lines: {payload['fatal_errors'][0]}")

    ok = report is not None and not failures
    payload["status"] = "ok" if ok else "fail"
    report_path = common.write_json("hw_phone", payload)

    device = payload["device"]
    head = f"hw phone: {payload['status']}"
    if device:
        head += f" ({device['model']}, API {device['api_level']}, {device['abi']}, {device['serial']})"
    lines = [head]
    if report is not None:
        audio, video = report.get("audio") or {}, report.get("video") or {}
        frame_ms = report.get("frame_ms") or {}
        overlay = report.get("overlay") or {}
        overlay_ms = overlay.get("frame_ms") or {}
        lines += [
            f"render: {report.get('engine')} {report.get('frames_rendered')} frames, "
            f"{report.get('fps')} fps, p50/p95/p99 {frame_ms.get('p50')}/{frame_ms.get('p95')}/"
            f"{frame_ms.get('p99')} ms, dropped {report.get('dropped_frames')}",
            f"overlay shown: {overlay.get('visible_frames')} frames, p50/p95/p99 {overlay_ms.get('p50')}/"
            f"{overlay_ms.get('p95')}/{overlay_ms.get('p99')} ms, dropped {overlay.get('dropped_frames')}",
        ]
        screens = report.get("screens") or {}
        if screens:
            lines.append(
                "screens p95 ms (dropped): "
                + ", ".join(
                    f"{name} {(times.get('frame_ms') or {}).get('p95')} ({times.get('dropped_frames')})"
                    for name, times in screens.items()
                )
            )
        lines += [
            slow_frames_line(
                report.get("slow_frames") or {}, (payload["thermal_status_start"], payload["thermal_status"])
            ),
            f"audio: {audio.get('mode')}, {audio.get('callbacks_per_second')} callbacks/s, "
            f"nonzero {audio.get('nonzero_frame_ratio')}, peak {audio.get('peak')}, "
            f"rms {audio.get('rms')}, underruns {audio.get('underruns')}",
            f"video: non-black {video.get('non_black_samples')}/{video.get('samples')}, "
            f"luma {video.get('mean_luma')}, delta {video.get('mean_delta')}, "
            f"clean exit {'yes' if payload['clean_exit'] else 'no'}",
        ]
    outputs = f"report: {common.rel_path(report_path)}"
    if payload["screenshot"]:
        outputs += f", screenshot: {payload['screenshot']}"
    lines.append(outputs)
    lines += [f"FAIL: {f}" for f in failures] + [f"warn: {w}" for w in payload["warnings"]]
    return (0 if ok else 1), payload, lines[:10]


def cmd_hw(args: argparse.Namespace) -> int:
    if args.target == "firetv":
        return common.cmd_stub("hw_firetv", "M5")
    rc, _payload, lines = run_hw_phone(args)
    if args.target == "all":
        lines = [*lines[:9], "firetv: skipped (deferred to M5)"]
    common.emit_summary(lines)
    return rc
