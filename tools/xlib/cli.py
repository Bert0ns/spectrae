"""Argument parsing and command dispatch."""

from __future__ import annotations

import argparse

from xlib import (
    android,
    build,
    check,
    commits,
    common,
    doctor,
    format_check,
    framerate,
    gallery,
    hw,
    lint_deps,
    react,
    release,
    screenshots,
    setup,
    test,
    triage,
)


def _bass_percent(text: str) -> int:
    value = _non_negative_int(text)
    if value > 200:
        raise argparse.ArgumentTypeError(f"must be 0 to 200, got {value}")
    return value


def _non_negative_int(text: str) -> int:
    try:
        value = int(text)
    except ValueError:
        raise argparse.ArgumentTypeError(f"expected an integer, got {text!r}") from None
    if value < 0:
        raise argparse.ArgumentTypeError(f"must be >= 0, got {value}")
    return value


def _frame_rates(text: str) -> list[int]:
    rates = [_non_negative_int(part) for part in text.split(",")]
    if any(rate == 0 or rate % 30 for rate in rates):
        raise argparse.ArgumentTypeError(f"expected multiples of 30, got {text!r}")
    return rates


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(prog="./x", description="Spectrae build and verification CLI")
    sub = parser.add_subparsers(dest="command", required=True)

    sub.add_parser("doctor", help="Verify pinned toolchains and print fix hints")
    sub.add_parser("setup", help="Install the git hooks and the pinned clang-format")

    p_lint = sub.add_parser("lint-deps", help="Verify module dependency boundaries")
    p_lint.add_argument("--root", help="Optional root directory to scan (used by tests)")

    p_format = sub.add_parser("format", help="Verify or apply clang-format formatting")
    format_mode = p_format.add_mutually_exclusive_group()
    format_mode.add_argument(
        "--fix", action="store_true", help="Format C/C++ files in-place using .clang-format"
    )
    format_mode.add_argument(
        "--staged", action="store_true", help="Check only what is staged (pre-commit hook)"
    )

    p_commits = sub.add_parser("commits", help="Check commit subjects, a PR title, and co-authors")
    commits_input = p_commits.add_mutually_exclusive_group(required=True)
    commits_input.add_argument("--title", help="PR title")
    commits_input.add_argument("--range", help="Commits, such as origin/master..HEAD")
    commits_input.add_argument("--message-file", help="Commit message file (commit-msg hook)")

    sub.add_parser("check", help="Run the local PR verification gate")

    p_build = sub.add_parser("build", help="Build C++ targets via CMakePresets.json")
    p_build.add_argument("--preset", help="CMake configure/build preset name")
    p_build.add_argument("--jobs", type=int, help="Parallel compile jobs (default: throttled)")
    p_build.add_argument(
        "--reconfigure",
        action="store_true",
        help="Force CMake configure (e.g. after env/toolchain changes)",
    )
    p_build.add_argument("--tag", default="", help="Release tag that gives the version (vX.Y.Z)")

    p_test = sub.add_parser("test", help="Run C++ unit and contract tests via CTest")
    p_test.add_argument("--preset", help="CMake preset name")
    p_test.add_argument("--filter", help="CTest regex filter (-R)")

    p_gallery = sub.add_parser("gallery", help="Render headless UI gallery and layout lints")
    p_gallery.add_argument("--preset", help="CMake preset name")
    p_gallery.add_argument("--out-dir", help="Optional output directory (default: out/gallery)")
    p_shots = sub.add_parser(
        "screenshots", help="Render the pictures of the README, website, Play listing, and UI spec"
    )
    p_shots.add_argument("--preset", help="CMake preset name")
    p_shots.add_argument("--filter", default="", help="Only pictures with this in their path")
    p_react = sub.add_parser("react", help="Run headless audio-reactivity checks")
    p_react.add_argument("--preset", help="CMake preset name")
    p_react.add_argument(
        "--bass-reaction", type=_bass_percent, default=100, help="Percent, 0 to 200"
    )
    p_react.add_argument(
        "--presets", help="Comma-separated native:<name> or milk:<path> (default: the gate's three)"
    )
    p_triage = sub.add_parser("triage", help="Render assets/presets.zip and write a tiered manifest")
    p_triage.add_argument("--preset", help="CMake preset name")
    p_triage.add_argument(
        "--limit", type=_non_negative_int, default=0, help="Presets to sample (0 = all)"
    )
    p_triage.add_argument(
        "--seed", type=_non_negative_int, default=1, help="Sampling seed used with --limit"
    )
    p_triage.add_argument(
        "--flashes", action="store_true", help="Also measure how often tv-safe presets flash (slow)"
    )
    p_triage.add_argument("--out", help="Manifest path (default: out/triage/manifest.json)")
    p_framerate = sub.add_parser(
        "framerate", help="Compare the bundled presets at other frame rates with 60 fps (minutes)"
    )
    p_framerate.add_argument("--preset", help="CMake preset name")
    p_framerate.add_argument(
        "--rates", type=_frame_rates, default=[30, 120, 180], help="Default: 30,120,180"
    )
    p_framerate.add_argument("--filter", default="", help="Only presets with this in their name")
    p_framerate.add_argument(
        "--seconds", type=_non_negative_int, default=6, help="Length of each run, at least 4"
    )
    p_android = sub.add_parser("android", help="Build the arm64-v8a APK or AAB (hosts/android)")
    p_android.add_argument("--jobs", type=int, help="Native compile jobs and Gradle workers")
    p_android.add_argument("--release", action="store_true", help="Unsigned release APK")
    p_android.add_argument(
        "--bundle", action="store_true", help="Release app bundle for Google Play"
    )
    p_android.add_argument("--tag", help="Release tag that sets the version (--release, --bundle)")
    p_release = sub.add_parser("release", help="Plan, package, and checksum a tagged release")
    actions = p_release.add_subparsers(dest="action", required=True)
    p_plan = actions.add_parser("plan", help="Validate the tag and decide whether to publish")
    p_plan.add_argument(
        "--event", required=True, choices=("push", "workflow_dispatch", "pull_request")
    )
    p_plan.add_argument("--tag", default="", help="vX.Y.Z[-alpha|-beta|-rc]")
    p_plan.add_argument("--dry-run", default="true", choices=("true", "false", ""))
    p_package = actions.add_parser("package", help="Package and verify one platform")
    p_package.add_argument("platform", choices=("linux", "windows", "android"))
    p_package.add_argument("--tag", required=True)
    p_package.add_argument(
        "--require-signing", action="store_true", help="Fail instead of an unsigned APK"
    )
    p_sums = actions.add_parser("checksums", help="Write SHA256SUMS.txt and release notes")
    p_sums.add_argument("--tag", required=True)
    p_sums.add_argument("--dir", required=True, help="Directory holding the release artifacts")
    p_sums.add_argument("--require-signing", action="store_true", help="Require a signed APK")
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
    p_hw.add_argument(
        "--screenshot",
        choices=("visual", "overlay"),
        default="visual",
        help="What the screenshot shows (overlay: use --duration 20 or more)",
    )
    p_hw.add_argument("--min-fps", type=float, default=50.0)
    p_hw.add_argument("--max-p95-ms", type=float, default=25.0)
    sub.add_parser("dev", help="Developer device convenience helpers (M4)")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    commands = {
        "doctor": doctor.cmd_doctor,
        "setup": setup.cmd_setup,
        "lint-deps": lint_deps.cmd_lint_deps,
        "format": format_check.cmd_format,
        "commits": commits.cmd_commits,
        "check": check.cmd_check,
        "build": build.cmd_build,
        "test": test.cmd_test,
        "gallery": gallery.cmd_gallery,
        "react": react.cmd_react,
        "screenshots": screenshots.cmd_screenshots,
        "triage": triage.cmd_triage,
        "framerate": framerate.cmd_framerate,
        "android": android.cmd_android,
        "hw": hw.cmd_hw,
        "release": release.cmd_release,
    }
    if args.command in commands:
        return commands[args.command](args)
    milestones = {"dev": "M4"}
    return common.cmd_stub(args.command, milestones[args.command])
