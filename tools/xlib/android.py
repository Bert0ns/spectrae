"""`./x android`: find the toolchain and build the arm64-v8a APK or release app bundle."""

from __future__ import annotations

import argparse
import hashlib
import os
import platform
import re
import shutil
import subprocess
import tarfile
import tempfile
import time
import urllib.request
import zipfile
from pathlib import Path
from typing import Any

from xlib import apk_check, common, lock, procutil, release

ANDROID_DIR = common.REPO_ROOT / "hosts" / "android"
ANDROID_APK = ANDROID_DIR / "app" / "build" / "outputs" / "apk" / "debug" / "app-debug.apk"
RELEASE_APK = ANDROID_DIR / "app" / "build" / "outputs" / "apk" / "release" / "app-release-unsigned.apk"
RELEASE_AAB = ANDROID_DIR / "app" / "build" / "outputs" / "bundle" / "release" / "app-release.aab"
ANDROID_NDK_VERSION = "27.1.12297006"
ANDROID_MIN_CMAKE = (3, 25)
# Must match the SDL3 pin in CMakeLists.txt: Gradle compiles SDL's Java sources from this tree.
SDL3_VERSION = "3.2.30"
SDL3_URL = f"https://github.com/libsdl-org/SDL/archive/refs/tags/release-{SDL3_VERSION}.tar.gz"
SDL3_SHA256 = "8bfb8f70a72f216dff66cde64b9d7b863d5e8aa46be7f2fd400d7f1f9baafe76"


def deps_cache_dir(env: dict[str, str] | None = None, system_name: str | None = None) -> Path:
    environ = os.environ if env is None else env
    sys_name = system_name if system_name is not None else platform.system()
    if environ.get("SPECTRAE_DEPS_CACHE"):
        return Path(environ["SPECTRAE_DEPS_CACHE"])
    if sys_name == "Windows" and environ.get("LOCALAPPDATA"):
        return Path(environ["LOCALAPPDATA"]) / "spectrae-deps"
    return Path(environ.get("HOME") or Path.home()) / ".cache" / "spectrae-deps"


def find_android_sdk(env: dict[str, str] | None = None, home: Path | None = None) -> Path | None:
    environ = os.environ if env is None else env
    home_dir = home if home is not None else Path.home()
    candidates = [environ.get("ANDROID_HOME"), environ.get("ANDROID_SDK_ROOT")]
    candidates += [str(home_dir / "Android" / "Sdk"), str(home_dir / "Library" / "Android" / "sdk")]
    for raw in candidates:
        if raw and (Path(raw) / "platforms").is_dir():
            return Path(raw)
    return None


def find_android_ndk(sdk: Path | None, env: dict[str, str] | None = None) -> Path | None:
    """The pinned NDK: from ANDROID_NDK_HOME / ANDROID_NDK_ROOT, else <sdk>/ndk/<version>."""
    environ = os.environ if env is None else env
    for key in ("ANDROID_NDK_HOME", "ANDROID_NDK_ROOT"):
        raw = environ.get(key)
        if raw and Path(raw).name == ANDROID_NDK_VERSION and Path(raw).is_dir():
            return Path(raw)
    if sdk is not None and (sdk / "ndk" / ANDROID_NDK_VERSION).is_dir():
        return sdk / "ndk" / ANDROID_NDK_VERSION
    return None


def parse_cmake_version(text: str) -> tuple[int, ...] | None:
    match = re.search(r"cmake version (\d+)\.(\d+)(?:\.(\d+))?", text)
    if not match:
        return None
    return tuple(int(part) for part in match.groups(default="0"))


def find_cmake_dir(sdk: Path | None) -> tuple[Path | None, str]:
    """A CMake >= 3.25 install prefix for AGP's cmake.dir: the SDK's newest, else the one on PATH."""
    candidates: list[Path] = []
    if sdk is not None and (sdk / "cmake").is_dir():
        candidates += sorted((sdk / "cmake").iterdir(), reverse=True)
    exe = shutil.which("cmake")
    if exe:
        candidates.append(Path(exe).resolve().parent.parent)
    for prefix in candidates:
        binary = prefix / "bin" / ("cmake.exe" if platform.system() == "Windows" else "cmake")
        if not binary.is_file():
            continue
        ok, first_line = procutil.probe_cmd([str(binary), "--version"])
        version = parse_cmake_version(first_line) if ok else None
        if version is not None and version[:2] >= ANDROID_MIN_CMAKE:
            return prefix, ".".join(str(v) for v in version)
    return None, ""


def ensure_local_properties(path: Path, sdk: Path, cmake_dir: Path) -> None:
    """Adds sdk.dir and cmake.dir to Gradle's local.properties, keeping any value already there."""
    lines = path.read_text(encoding="utf-8").splitlines() if path.is_file() else []
    keys = {line.split("=", 1)[0].strip() for line in lines if "=" in line and not line.startswith("#")}
    wanted = {"sdk.dir": sdk, "cmake.dir": cmake_dir}
    added = [f"{key}={value.as_posix()}" for key, value in wanted.items() if key not in keys]
    if added or not path.is_file():
        path.write_text("\n".join([*lines, *added]) + "\n", encoding="utf-8")


def download(url: str, sha256: str, target: Path) -> None:
    """Downloads `url` to `target`, which only appears once its checksum matched."""
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        part = Path(tmp) / target.name
        with urllib.request.urlopen(url, timeout=120) as response:
            part.write_bytes(response.read())
        digest = hashlib.sha256(part.read_bytes()).hexdigest()
        if digest != sha256:
            raise RuntimeError(f"{target.name} checksum mismatch: {digest}")
        part.replace(target)


def ensure_sdl3_source(cache: Path) -> Path:
    """The SDL3 source tree shared with CMake's FetchContent, downloaded when missing."""
    target = cache / f"sdl3-{SDL3_VERSION}-src"
    if (target / "android-project").is_dir() and (target / "CMakeLists.txt").is_file():
        return target
    cache.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=cache) as tmp:
        archive = Path(tmp) / "sdl3.tar.gz"
        download(SDL3_URL, SDL3_SHA256, archive)
        extract_dir = Path(tmp) / "src"
        with tarfile.open(archive) as tar:
            tar.extractall(extract_dir, filter="data")
        roots = [p for p in extract_dir.iterdir() if p.is_dir()]
        if len(roots) != 1:
            raise RuntimeError("unexpected SDL3 archive layout")
        if target.exists():
            shutil.rmtree(target)
        roots[0].rename(target)
    return target


def source_version(cmake_dir: Path) -> str:
    """The version of a source build, from the script that also compiles it into the app."""
    exe = "cmake.exe" if platform.system() == "Windows" else "cmake"
    script = common.REPO_ROOT / "cmake" / "BuildVersion.cmake"
    proc = subprocess.run(
        [str(cmake_dir / "bin" / exe), "-P", str(script)], capture_output=True, text=True, check=False
    )
    return proc.stdout.strip() or "unknown"


def gradle_command(
    jobs: int,
    cache: Path,
    system_name: str | None = None,
    release_version: release.Version | None = None,
    dev_version: str = "unknown",
    bundle: bool = False,
) -> list[str]:
    sys_name = system_name if system_name is not None else platform.system()
    wrapper = ANDROID_DIR / ("gradlew.bat" if sys_name == "Windows" else "gradlew")
    return [
        str(wrapper),
        "--no-daemon",
        f"--max-workers={jobs}",
        "--console=plain",
        f"-Pspectrae.depsCache={cache.as_posix()}",
        f"-Pspectrae.jobs={jobs}",
        *(
            [
                f"-Pspectrae.versionName={release_version.name}",
                f"-Pspectrae.versionCode={release_version.code}",
                "bundleRelease" if bundle else "assembleRelease",
            ]
            if release_version
            else [f"-Pspectrae.versionName={dev_version}", "assembleDebug"]
        ),
    ]


def run_android(
    jobs: int, release_version: release.Version | None = None, bundle: bool = False
) -> tuple[int, dict[str, Any], list[str]]:
    """Builds the APK, or with `bundle` (which needs a release version) the app bundle."""
    # Imported here: both import this module.
    from xlib import bundle as aab, release_package

    jobs = max(1, jobs)
    variant = "release" if release_version else "debug"
    built_apk = RELEASE_APK if release_version else ANDROID_APK
    if bundle:
        built_apk = RELEASE_AAB
    sdk = find_android_sdk()
    ndk = find_android_ndk(sdk)
    cmake_dir, cmake_version = find_cmake_dir(sdk)
    cache = deps_cache_dir()
    payload: dict[str, Any] = {
        "command": "android",
        "status": "fail",
        "abi": "arm64-v8a",
        "variant": variant,
        "jobs": jobs,
        "sdk": str(sdk) if sdk else None,
        "ndk": str(ndk) if ndk else None,
        "cmake_dir": str(cmake_dir) if cmake_dir else None,
        "cmake_version": cmake_version or None,
        "deps_cache": str(cache),
        "apk": None,
        "apk_bytes": None,
        "gradle_rc": None,
        "duration_s": 0.0,
        "error": None,
    }

    missing: list[str] = []
    if sdk is None:
        missing.append("Android SDK not found: set ANDROID_HOME (default ~/Android/Sdk)")
    if ndk is None:
        missing.append(
            f"NDK {ANDROID_NDK_VERSION} not found: sdkmanager 'ndk;{ANDROID_NDK_VERSION}'"
        )
    if cmake_dir is None:
        missing.append("CMake >= 3.25 not found: sudo apt install -y cmake (or sdkmanager)")
    if shutil.which("java") is None and not os.environ.get("JAVA_HOME"):
        missing.append("JDK 17 not found: sudo apt install -y openjdk-17-jdk-headless")
    signed = False
    if bundle:
        try:
            signed = release_package.signing_config(
                dict(os.environ), False, aab.UPLOAD_SIGNING_VARS
            )
        except RuntimeError as exc:
            missing.append(str(exc))
    if missing:
        payload["error"] = "; ".join(missing)
        report_path = common.write_json("android", payload)
        return 1, payload, [
            "android: fail (missing toolchain or configuration)",
            f"report: {common.rel_path(report_path)}",
            *missing[:8],
        ]

    assert sdk is not None and cmake_dir is not None
    env = procutil.build_env(common.REPO_ROOT)
    env["ANDROID_HOME"] = str(sdk)
    env["CMAKE_BUILD_PARALLEL_LEVEL"] = str(jobs)
    cmd = [
        *procutil.throttle_prefix(include_ionice=True),
        *gradle_command(
            jobs,
            cache,
            release_version=release_version,
            dev_version=source_version(cmake_dir),
            bundle=bundle,
        ),
    ]
    start = time.monotonic()
    log = ""
    with lock.acquire_build_lock():
        try:
            ensure_sdl3_source(cache)
            ensure_local_properties(ANDROID_DIR / "local.properties", sdk, cmake_dir)
            if built_apk.exists():
                built_apk.unlink()
            proc = subprocess.run(
                cmd,
                cwd=ANDROID_DIR,
                env=env,
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                check=False,
            )
            payload["gradle_rc"] = proc.returncode
            log = f"$ {' '.join(cmd)}\n{proc.stdout or ''}"
        except (OSError, RuntimeError, tarfile.TarError) as exc:
            payload["error"] = str(exc)
            log = f"error: {exc}\n"

    payload["duration_s"] = round(time.monotonic() - start, 2)
    log_path = common.write_log("android", log)
    payload["log"] = common.rel_path(log_path)
    ok = payload["gradle_rc"] == 0 and built_apk.is_file()
    kind = "aab" if bundle else "apk"
    if ok and bundle:
        assert release_version is not None
        try:
            built_apk = aab.finish_bundle(built_apk, release_version, sdk, cache, signed, payload)
        except (OSError, RuntimeError, ValueError, SyntaxError, KeyError, zipfile.BadZipFile,
                subprocess.TimeoutExpired) as exc:  # fmt: skip
            ok = False
            payload["error"] = str(exc)
    elif ok:
        apk_error = apk_check.check_apk(built_apk, apk_check.find_zipalign(sdk), payload)
        if not apk_error:
            try:
                release_package.check_apk_contents(built_apk)
            except RuntimeError as exc:
                apk_error = str(exc)
        if apk_error:
            ok = False
            payload["error"] = apk_error
    if ok:
        payload[kind] = common.rel_path(built_apk)
        payload[f"{kind}_bytes"] = built_apk.stat().st_size
        payload["status"] = "ok"
    elif payload["gradle_rc"] == 0 and not payload["error"]:
        payload["error"] = f"gradle succeeded but produced no {kind.upper()}"
    if bundle:
        assert release_version is not None
        payload.update(signed=signed, version=release_version.name, version_code=release_version.code)
    report_path = common.write_json("android", payload)

    if ok:
        size_mb = payload[f"{kind}_bytes"] / (1024 * 1024)
        lines = [
            f"android: ok (arm64-v8a {variant} {kind.upper()}, {size_mb:.1f} MiB, jobs={jobs}, "
            f"{payload['duration_s']:.2f}s)",
            f"{kind}: {payload[kind]}",
        ]
        if bundle:
            assert release_version is not None
            note = "signed with the upload key" if signed else (
                "UNSIGNED, Play rejects it: set ANDROID_UPLOAD_* (docs/releasing.md)"
            )
            lines.append(f"version {release_version.name} (code {release_version.code}), {note}")
    else:
        lines = [f"android: fail ({payload['error'] or 'gradle rc=' + str(payload['gradle_rc'])})"]
    lines += [f"report: {common.rel_path(report_path)}", f"log: {common.rel_path(log_path)}"]
    # A check that failed after a good build is already explained by the first line.
    if not ok and payload["gradle_rc"] != 0:
        failure_lines = [
            line
            for line in log.splitlines()
            if re.search(r"error|FAILED|What went wrong|undefined", line, re.IGNORECASE)
        ]
        lines += (failure_lines or common.tail_lines(log, limit=6))[: 10 - len(lines)]
    return (0 if ok else 1), payload, lines


def default_android_jobs(cpu_count: int | None = None) -> int:
    """Gradle workers and native jobs: capped at 4 since Gradle and Kotlin also need CPU."""
    return min(4, procutil.default_jobs(cpu_count))


def cmd_android(args: argparse.Namespace) -> int:
    jobs = args.jobs if args.jobs is not None else default_android_jobs()
    release_version = None
    if args.release or args.bundle:
        try:
            release_version = release.parse_tag(args.tag or release.DRY_RUN_TAG)
        except ValueError as exc:
            common.emit_summary([f"android: fail ({exc})"])
            return 1
    rc, _payload, lines = run_android(jobs, release_version, bundle=args.bundle)
    common.emit_summary(lines)
    return rc
