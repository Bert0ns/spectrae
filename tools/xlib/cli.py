"""Argument parsing and command dispatch."""

from __future__ import annotations

import argparse

from xlib import (
    android,
    build,
    check,
    common,
    doctor,
    format_check,
    gallery,
    hw,
    lint_deps,
    react,
    test,
    triage,
)


def _non_negative_int(text: str) -> int:
    try:
        value = int(text)
    except ValueError:
        raise argparse.ArgumentTypeError(f"expected an integer, got {text!r}") from None
    if value < 0:
        raise argparse.ArgumentTypeError(f"must be >= 0, got {value}")
    return value


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="./x", description="Spectrae build and verification CLI")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("doctor", help="Verify pinned toolchains and print fix hints")

    p_lint = sub.add_parser("lint-deps", help="Verify module dependency boundaries")
    p_lint.add_argument("--root", help="Optional root directory to scan (used by tests)")

    p_format = sub.add_parser("format", help="Verify or apply clang-format formatting")
    p_format.add_argument(
        "--fix", action="store_true", help="Format C/C++ files in-place using .clang-format"
    )

    sub.add_parser("check", help="Run the local PR verification gate")

    p_build = sub.add_parser("build", help="Build C++ targets via CMakePresets.json")
    p_build.add_argument("--preset", help="CMake configure/build preset name")
    p_build.add_argument("--jobs", type=int, help="Parallel compile jobs (default: throttled)")

    p_test = sub.add_parser("test", help="Run C++ unit and contract tests via CTest")
    p_test.add_argument("--preset", help="CMake preset name")
    p_test.add_argument("--filter", help="CTest regex filter (-R)")

    p_gallery = sub.add_parser("gallery", help="Render headless UI gallery and layout lints")
    p_gallery.add_argument("--preset", help="CMake preset name")
    p_gallery.add_argument("--out-dir", help="Optional output directory (default: out/gallery)")
    p_react = sub.add_parser("react", help="Run headless audio-reactivity checks")
    p_react.add_argument("--preset", help="CMake preset name")
    p_triage = sub.add_parser("triage", help="Render assets/presets.zip and write a tiered manifest")
    p_triage.add_argument("--preset", help="CMake preset name")
    p_triage.add_argument(
        "--limit", type=_non_negative_int, default=0, help="Presets to sample (0 = all)"
    )
    p_triage.add_argument(
        "--seed", type=_non_negative_int, default=1, help="Sampling seed used with --limit"
    )
    p_triage.add_argument("--out", help="Manifest path (default: out/triage/manifest.json)")
    p_android = sub.add_parser("android", help="Build the arm64-v8a debug APK (hosts/android)")
    p_android.add_argument("--jobs", type=int, help="Native compile jobs and Gradle workers")
    p_hw = sub.add_parser("hw", help="Run hardware selftests over ADB")
    p_hw.add_argument("target", nargs="?", default="all", choices=("phone", "firetv", "all"))
    p_hw.add_argument("--serial", help="ADB serial (default: ANDROID_SERIAL, else the only device)")
    p_hw.add_argument("--build", action="store_true", help="Rebuild the APK before installing it")
    p_hw.add_argument("--frames", type=_non_negative_int, default=600, help="Frames to render")
    p_hw.add_argument(
        "--duration", type=_non_negative_int, default=10, help="Minimum run time in seconds"
    )
    p_hw.add_argument("--engine", choices=("auto", "projectm", "native"), default="auto")
    p_hw.add_argument("--audio", choices=("visualizer", "mic"), default="visualizer")
    p_hw.add_argument(
        "--allow-silence", action="store_true", help="Warn instead of failing without audio signal"
    )
    p_hw.add_argument("--timeout", type=_non_negative_int, default=0, help="Seconds (0 = automatic)")
    p_hw.add_argument("--min-fps", type=float, default=50.0)
    p_hw.add_argument("--max-p95-ms", type=float, default=25.0)
    sub.add_parser("dev", help="Developer device convenience helpers (M4)")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    commands = {
        "doctor": doctor.cmd_doctor,
        "lint-deps": lint_deps.cmd_lint_deps,
        "format": format_check.cmd_format,
        "check": check.cmd_check,
        "build": build.cmd_build,
        "test": test.cmd_test,
        "gallery": gallery.cmd_gallery,
        "react": react.cmd_react,
        "triage": triage.cmd_triage,
        "android": android.cmd_android,
        "hw": hw.cmd_hw,
    }
    if args.command in commands:
        return commands[args.command](args)
    milestones = {"dev": "M4"}
    return common.cmd_stub(args.command, milestones[args.command])
