"""Packages and verifies the Linux, Windows, and Android release artifacts."""

from __future__ import annotations

import argparse
import base64
import json
import os
import platform
import shutil
import subprocess
import sys
import tarfile
import tempfile
import zipfile
from collections.abc import Iterable, Mapping
from pathlib import Path
from typing import Any

from xlib import android, apk_check, build, common, procutil, release

sys.path.insert(0, str(common.REPO_ROOT / "tools" / "pack"))
import build_notice  # noqa: E402

RELEASE_DIR = common.OUT_DIR / "release"
PRESETS = {"linux": "linux-dist", "windows": "windows-dist"}
BUNDLED_PACK_MESSAGE = "playing the bundled preset pack"
SIGNING_VARS = (
    "ANDROID_KEYSTORE_BASE64",
    "ANDROID_KEYSTORE_PASSWORD",
    "ANDROID_KEY_ALIAS",
    "ANDROID_KEY_PASSWORD",
)
APK_REQUIRED = (
    "lib/arm64-v8a/libprojectM-4.so",
    "lib/arm64-v8a/libSDL3.so",
    "lib/arm64-v8a/libspectrae.so",
    "assets/licenses/AGPL-3.0.txt",
    "assets/licenses/LGPL-2.1.txt",
    "assets/licenses/NOTICE.txt",
    "assets/presets/manifest.json",
)

README = """Spectrae {version}

Run spectrae_desktop{exe}. It plays the preset pack in presets/ and reacts to the audio the
computer is playing. Keys: H overlay, D preset list, Right/Left next/previous, Esc or Q quit.
Run it with --help for options.

{platform_note}
Licenses and third-party notices are in LICENSE and licenses/.
Source: https://github.com/Bert0ns/spectrae/tree/{tag}
"""
PLATFORM_NOTES = {
    "linux": "Needs glibc 2.39 or newer, OpenGL ES 3.0 (Mesa or vendor drivers), and PulseAudio or\n"
    "PipeWire (libpulse-simple).\n"
    "As a screensaver, start `spectrae_desktop --screensaver` from an idle daemon such as swayidle,\n"
    "hypridle, or xidlehook. The first key, click, or mouse movement closes it.\n",
    "windows": "Needs 64-bit Windows 10 or newer and an OpenGL 3.3 driver.\n"
    "To use it as the screensaver, right-click Spectrae.scr in this folder and choose Install.\n"
    "Keep it here: it loads projectM-4.dll and presets/ from beside itself.\n"
    "A terminal does not wait for the program. To wait for it, for example in a script, use\n"
    "`start /wait /b spectrae_desktop.exe --help` in cmd, or\n"
    "`.\\spectrae_desktop.exe --help | Out-Host` in PowerShell.\n",
}


def check_pack(names: Iterable[str], root: str) -> None:
    """Fails unless a package that holds `names` has every file of the committed preset pack."""
    listed = (build_notice.PACK_DIR / "pack_files.txt").read_text(encoding="utf-8").splitlines()
    missing = sorted({f"{root}{name}" for name in listed} - set(names))
    if missing:
        more = f" and {len(missing) - 3} more" if len(missing) > 3 else ""
        raise RuntimeError(f"the package is missing: {', '.join(missing[:3])}{more}")


def cmake_cache_on(build_dir: Path, name: str) -> bool:
    cache = build_dir / "CMakeCache.txt"
    if not cache.is_file():
        raise RuntimeError(f"no CMakeCache.txt in {common.rel_path(build_dir)}; build it first")
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.startswith(f"{name}:"):
            return line.split("=", 1)[-1].strip().upper() in ("ON", "TRUE", "1", "YES")
    return False


def projectm_library(build_dir: Path, platform_name: str) -> Path:
    """The built libprojectM, found by name so the CMake output layout can change."""
    if platform_name == "windows":
        # The build also copies the DLL next to each executable that loads it.
        build_dir = build_dir / "hosts" / "desktop"
    pattern = "projectM-4.dll" if platform_name == "windows" else "libprojectM-4.so*"
    found = sorted(p for p in build_dir.rglob(pattern) if p.is_file() and not p.is_symlink())
    if len(found) != 1:
        raise RuntimeError(f"expected one {pattern} in {common.rel_path(build_dir)}, found {len(found)}")
    return found[0]


def vc_runtime_dlls(env: Mapping[str, str]) -> list[Path]:
    """The redistributable C++ runtime of the active MSVC toolchain, for PCs without it installed."""
    redist = env.get("VCToolsRedistDir")
    found = sorted(Path(redist).glob("x64/Microsoft.VC*.CRT/*.dll")) if redist else []
    if not {"msvcp140.dll", "vcruntime140.dll"} <= {p.name.lower() for p in found}:
        raise RuntimeError("no Visual C++ runtime DLLs; run from an x64 MSVC environment (VCToolsRedistDir)")
    return found


def stage_desktop(platform_name: str, version: release.Version, build_dir: Path, stage: Path) -> bool:
    """Fills the package directory and returns whether libprojectM ships in it."""
    exe = ".exe" if platform_name == "windows" else ""
    binary = build_dir / "hosts" / "desktop" / f"spectrae_desktop{exe}"
    if not binary.is_file():
        raise RuntimeError(f"missing {common.rel_path(binary)}; run ./x build --preset first")
    with_projectm = cmake_cache_on(build_dir, "SPECTRAE_ENABLE_PROJECTM")
    if platform_name == "linux" and not with_projectm:
        raise RuntimeError("the Linux release must be built with libprojectM")

    licenses = stage / "licenses"
    licenses.mkdir(parents=True)
    shutil.copy2(binary, stage / binary.name)
    if platform_name == "windows":
        screensaver = binary.parent / "Spectrae.scr"
        if not screensaver.is_file():
            raise RuntimeError(f"missing {common.rel_path(screensaver)}; run ./x build --preset first")
        shutil.copy2(screensaver, stage / screensaver.name)
        for dll in vc_runtime_dlls(os.environ):
            shutil.copy2(dll, stage / dll.name)
    if with_projectm:
        library = projectm_library(build_dir, platform_name)
        if platform_name == "windows":
            shutil.copy2(library, stage / library.name)
        else:
            (stage / "lib").mkdir()
            # The executable asks for the SONAME; the plain name is what people look for.
            shutil.copy2(library, stage / "lib" / "libprojectM-4.so.4")
            (stage / "lib" / "libprojectM-4.so").symlink_to("libprojectM-4.so.4")
        shutil.copy2(build_notice.ASSETS_DIR / "licenses" / "LGPL-2.1.txt", licenses)
    shutil.copytree(build_notice.PACK_DIR, stage / "presets")
    shutil.copy2(common.REPO_ROOT / "LICENSE", stage / "LICENSE")
    shutil.copy2(common.REPO_ROOT / "LICENSE", licenses / "LICENSE")
    notice = build_notice.build_notice(platform_name, with_projectm=with_projectm)
    (licenses / "NOTICE.txt").write_text(notice, encoding="utf-8")
    readme = README.format(
        version=version.name, tag=version.tag, exe=exe, platform_note=PLATFORM_NOTES[platform_name]
    )
    (stage / "README.txt").write_text(readme, encoding="utf-8")
    return with_projectm


def archive_tree(stage: Path, archive: Path) -> None:
    """A .tar.gz or .zip holding `stage` as its single top-level directory."""
    if archive.suffix == ".zip":
        with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED) as out:
            for path in sorted(stage.rglob("*")):
                if path.is_file():
                    out.write(path, f"{stage.name}/{path.relative_to(stage).as_posix()}")
    else:
        with tarfile.open(archive, "w:gz") as out:
            out.add(stage, arcname=stage.name)


def verify_desktop(
    archive: Path, platform_name: str, with_projectm: bool, version: str
) -> dict[str, Any]:
    """Runs the headless selftest from a fresh extraction of the archive."""
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp).resolve()
        if archive.suffix == ".zip":
            with zipfile.ZipFile(archive) as zipped:
                zipped.extractall(root)
        else:
            with tarfile.open(archive) as tar:
                tar.extractall(root, filter="data")
        (package_dir,) = [p for p in root.iterdir() if p.is_dir()]
        check_pack((p.relative_to(package_dir).as_posix() for p in package_dir.rglob("*")), "presets/")
        exe = package_dir / ("spectrae_desktop.exe" if platform_name == "windows" else "spectrae_desktop")
        env = procutil.headless_gl_env()
        if platform_name == "linux":
            env.pop("LD_LIBRARY_PATH", None)
            linked = subprocess.run(
                ["ldd", str(exe)], env=env, capture_output=True, text=True, check=True
            ).stdout
            if f"=> {package_dir / 'lib'}/libprojectM-4.so.4 " not in linked:
                raise RuntimeError("spectrae_desktop does not load libprojectM from the package")
        report_path = root / "selftest.json"
        proc = subprocess.run(
            [str(exe), "--selftest", "--frames", "30", "--out", str(report_path)],
            cwd=root,
            env=env,
            capture_output=True,
            text=True,
            timeout=300,
            check=False,
        )
        common.write_log("release-selftest", proc.stdout + proc.stderr)
        if proc.returncode != 0 or not report_path.is_file():
            raise RuntimeError(f"packaged selftest failed (rc={proc.returncode}), see out/release-selftest.log")
        report = json.loads(report_path.read_text(encoding="utf-8"))
        if report.get("version") != version:
            raise RuntimeError(
                f"the program says it is {report.get('version')}, not {version}; "
                "run ./x build with --tag first"
            )
        engine = report.get("engine")
        # GitHub's Windows runners have no OpenGL 3.3 driver, so the selftest draws in software there.
        # Starting at all still proves that the package's projectM-4.dll loads.
        no_gl = platform_name == "windows" and report.get("renderer") == "software"
        played = engine == "projectm" and BUNDLED_PACK_MESSAGE in proc.stderr
        if with_projectm and not played and not no_gl:
            raise RuntimeError(f"packaged selftest did not play the bundled pack (engine={engine})")
        return {"engine": engine, "presets_loaded": report.get("presets_loaded")}


def archive_projectm_source(build_dir: Path, archive: Path) -> None:
    """The patched libprojectM source the shipped library was built from (LGPL-2.1)."""
    source = build_dir / "_deps" / "projectm-src"
    if not (source / "CMakeLists.txt").is_file():
        raise RuntimeError(f"no patched libprojectM source at {common.rel_path(source)}")

    root = archive.name.removesuffix(".tar.gz")
    # Upstream's screenshots and wallpaper are not build inputs and are most of the checkout.
    skipped = {f"{root}/.spectrae-patch-stamp", f"{root}/background.png", f"{root}/docs/web"}

    def keep(info: tarfile.TarInfo) -> tarfile.TarInfo | None:
        return None if info.name in skipped else info

    with tarfile.open(archive, "w:gz") as out:
        out.add(source, arcname=root, filter=keep)


def package_desktop(platform_name: str, version: release.Version) -> dict[str, Any]:
    build_dir, _config = build.load_preset_info(PRESETS[platform_name])
    RELEASE_DIR.mkdir(parents=True, exist_ok=True)
    name = (
        release.linux_archive_name(version.name)
        if platform_name == "linux"
        else release.windows_archive_name(version.name)
    )
    archive = RELEASE_DIR / name
    with tempfile.TemporaryDirectory() as tmp:
        stage = Path(tmp) / name.removesuffix(".tar.gz").removesuffix(".zip")
        with_projectm = stage_desktop(platform_name, version, build_dir, stage)
        archive_tree(stage, archive)
    selftest = verify_desktop(archive, platform_name, with_projectm, version.name)
    artifacts = [name]
    if platform_name == "linux":
        source = release.source_archive_name(version.name)
        archive_projectm_source(build_dir, RELEASE_DIR / source)
        artifacts.append(source)
    return {"artifacts": artifacts, "projectm": with_projectm, "selftest": selftest}


def signing_config(
    env: dict[str, str], require: bool, names: tuple[str, ...] = SIGNING_VARS
) -> bool:
    """True to sign. A partial set of secrets is an error, never a silent unsigned build."""
    present = [name for name in names if env.get(name)]
    if len(present) == len(names):
        return True
    missing = ", ".join(name for name in names if name not in present)
    if present or require:
        raise RuntimeError(f"missing signing secrets: {missing}")
    return False


def check_apk_contents(apk: Path) -> None:
    with zipfile.ZipFile(apk) as archive:
        names = set(archive.namelist())
        missing = [name for name in APK_REQUIRED if name not in names]
        if missing:
            raise RuntimeError(f"APK is missing: {', '.join(missing)}")
        check_pack(names, "assets/presets/")
        notice = archive.read("assets/licenses/NOTICE.txt").decode("utf-8")
    if notice != build_notice.build_notice("android"):
        raise RuntimeError("APK NOTICE.txt is stale; run python3 tools/pack/build_notice.py")


def sign_apk(apksigner: Path, unsigned: Path, signed: Path, env: dict[str, str]) -> None:
    with tempfile.TemporaryDirectory() as tmp:
        keystore = Path(tmp) / "release.keystore"
        keystore.write_bytes(base64.b64decode(env["ANDROID_KEYSTORE_BASE64"]))
        # Passwords go through the environment, never argv.
        commands = [
            [
                str(apksigner), "sign",
                "--ks", str(keystore),
                "--ks-key-alias", env["ANDROID_KEY_ALIAS"],
                "--ks-pass", "env:ANDROID_KEYSTORE_PASSWORD",
                "--key-pass", "env:ANDROID_KEY_PASSWORD",
                "--v4-signing-enabled", "false",
                "--out", str(signed),
                str(unsigned),
            ],
            [str(apksigner), "verify", "--verbose", "--print-certs", str(signed)],
        ]  # fmt: skip
        for command in commands:
            proc = subprocess.run(command, env=env, capture_output=True, text=True, check=False)
            if proc.returncode != 0:
                signed.unlink(missing_ok=True)
                raise RuntimeError(f"apksigner {command[1]} failed: {proc.stderr.strip()[-300:]}")
        common.write_log("release-apksigner", proc.stdout)


def package_android(version: release.Version, require_signing: bool) -> dict[str, Any]:
    unsigned = android.RELEASE_APK
    if not unsigned.is_file():
        raise RuntimeError("no release APK; run ./x android --release --tag first")
    env = dict(os.environ)
    signed = signing_config(env, require_signing)
    sdk = android.find_android_sdk()
    if sdk is None:
        raise RuntimeError("Android SDK not found")
    zipalign = apk_check.find_zipalign(sdk)
    if zipalign is None:
        raise RuntimeError("no zipalign in the SDK build-tools")
    RELEASE_DIR.mkdir(parents=True, exist_ok=True)
    apk = RELEASE_DIR / release.apk_name(version.name, signed)
    if signed:
        apksigner = "apksigner.bat" if platform.system() == "Windows" else "apksigner"
        sign_apk(zipalign.parent / apksigner, unsigned, apk, env)
    else:
        shutil.copy2(unsigned, apk)
    # Checked after signing, which rewrites the ZIP.
    checks: dict[str, Any] = {}
    error = apk_check.check_apk(apk, zipalign, checks)
    if error:
        raise RuntimeError(error)
    check_apk_contents(apk)
    return {"artifacts": [apk.name], "signed": signed, **checks}


def package(platform_name: str, version: release.Version, args: argparse.Namespace) -> dict[str, Any]:
    if platform_name == "android":
        return package_android(version, args.require_signing)
    return package_desktop(platform_name, version)
