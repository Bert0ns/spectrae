"""Unit tests for ./x android: toolchain discovery, local.properties, and the build report."""

from __future__ import annotations

import contextlib
import json
import os
import platform
import struct
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

import xlib_path  # noqa: F401 (puts tools/ on sys.path)

from xlib import android, apk_check, common, lock, release_package


def make_elf(load_aligns: list[int]) -> bytes:
    """A minimal little-endian ELF64 header plus PT_LOAD program headers."""
    header = bytearray(64)
    header[:6] = b"\x7fELF\x02\x01"
    struct.pack_into("<Q", header, 0x20, 64)
    struct.pack_into("<HH", header, 0x36, 56, len(load_aligns))
    phdrs = bytearray()
    for align in load_aligns:
        entry = bytearray(56)
        struct.pack_into("<I", entry, 0, 1)
        struct.pack_into("<Q", entry, 48, align)
        phdrs += entry
    return bytes(header + phdrs)


def write_apk(path: Path, libs: dict[str, bytes], align: int | None = 16384) -> None:
    """Stores the libraries uncompressed, padded to `align` like zipalign -P 16 (None: no padding)."""
    with zipfile.ZipFile(path, "w") as archive:
        archive.writestr("classes.dex", b"dex")
        for name, data in libs.items():
            info = zipfile.ZipInfo(name)
            info.compress_type = zipfile.ZIP_STORED
            if align is not None:
                # An Android alignment extra field (0xD935) padded so the data starts aligned.
                start = archive.fp.tell() + 30 + len(name.encode()) + 6
                pad = -start % align
                info.extra = struct.pack("<HHH", 0xD935, 2 + pad, align // 1024) + bytes(pad)
            archive.writestr(info, data)


def permission_listing(*names: str) -> str:
    """What `aapt2 dump permissions` prints."""
    return "".join(
        ["package: io.github.bert0ns.spectrae\n", *(f"uses-permission: name='{n}'\n" for n in names)]
    )


RECORD_AUDIO = "android.permission.RECORD_AUDIO"


def make_sdk(root: Path, ndk: bool = True) -> Path:
    sdk = root / "Sdk"
    (sdk / "platforms" / "android-36").mkdir(parents=True)
    if ndk:
        (sdk / "ndk" / android.ANDROID_NDK_VERSION).mkdir(parents=True)
    return sdk


class XAndroidTest(unittest.TestCase):
    def test_find_android_sdk_prefers_env_then_home_default(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            env_sdk = make_sdk(root / "env")
            home = root / "home"
            home_sdk = make_sdk(home / "Android")
            self.assertEqual(android.find_android_sdk({"ANDROID_HOME": str(env_sdk)}, home), env_sdk)
            self.assertEqual(android.find_android_sdk({}, home), home_sdk)
            # A variable pointing at something that is not an SDK is skipped.
            self.assertEqual(android.find_android_sdk({"ANDROID_HOME": str(root)}, home), home_sdk)
            self.assertIsNone(android.find_android_sdk({}, root / "nowhere"))

    def test_find_android_ndk_needs_the_pinned_version(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            sdk = make_sdk(root)
            pinned = sdk / "ndk" / android.ANDROID_NDK_VERSION
            self.assertEqual(android.find_android_ndk(sdk, {}), pinned)
            other = root / "ndk" / "26.0.0"
            other.mkdir(parents=True)
            self.assertEqual(android.find_android_ndk(sdk, {"ANDROID_NDK_HOME": str(other)}), pinned)
            self.assertEqual(android.find_android_ndk(None, {"ANDROID_NDK_HOME": str(pinned)}), pinned)
            self.assertIsNone(android.find_android_ndk(make_sdk(root / "bare", ndk=False), {}))

    def test_parse_cmake_version(self) -> None:
        self.assertEqual(android.parse_cmake_version("cmake version 3.28.3"), (3, 28, 3))
        self.assertEqual(android.parse_cmake_version("cmake version 3.22.1-g37088a8"), (3, 22, 1))
        self.assertIsNone(android.parse_cmake_version("not cmake"))

    def test_ensure_local_properties_keeps_existing_values(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "local.properties"
            android.ensure_local_properties(path, Path("/sdk"), Path("/usr"))
            self.assertEqual(path.read_text(encoding="utf-8"), "sdk.dir=/sdk\ncmake.dir=/usr\n")

            path.write_text("# mine\nsdk.dir=/custom\n", encoding="utf-8")
            android.ensure_local_properties(path, Path("/sdk"), Path("/usr"))
            self.assertEqual(
                path.read_text(encoding="utf-8"), "# mine\nsdk.dir=/custom\ncmake.dir=/usr\n"
            )

    def test_deps_cache_dir_matches_cmake_defaults(self) -> None:
        self.assertEqual(android.deps_cache_dir({"SPECTRAE_DEPS_CACHE": "/c"}, "Linux"), Path("/c"))
        self.assertEqual(
            android.deps_cache_dir({"HOME": "/home/u"}, "Linux"), Path("/home/u/.cache/spectrae-deps")
        )
        self.assertEqual(
            android.deps_cache_dir({"LOCALAPPDATA": "C:/L"}, "Windows"), Path("C:/L/spectrae-deps")
        )

    def test_gradle_command_is_throttled_and_offline_friendly(self) -> None:
        cmd = android.gradle_command(2, Path("/cache"), "Linux")
        self.assertTrue(cmd[0].endswith("gradlew"))
        self.assertIn("--no-daemon", cmd)
        self.assertIn("--max-workers=2", cmd)
        self.assertIn("-Pspectrae.jobs=2", cmd)
        self.assertIn("-Pspectrae.depsCache=/cache", cmd)
        self.assertEqual(cmd[-1], "assembleDebug")
        self.assertTrue(android.gradle_command(2, Path("/cache"), "Windows")[0].endswith("gradlew.bat"))
        with mock.patch.dict(os.environ, {"SPECTRAE_JOBS": ""}):
            self.assertEqual(android.default_android_jobs(32), 4)
            self.assertEqual(android.default_android_jobs(8), 4)
            self.assertEqual(android.default_android_jobs(4), 2)
            self.assertEqual(android.default_android_jobs(1), 2)

    def _run(
        self,
        tmp: Path,
        gradle_rc: int,
        apk_libs: dict[str, bytes] | None,
        *,
        apk_bytes: bytes | None = None,
        zip_align: int | None = 16384,
        zipalign_rc: int | None = None,
        permissions: tuple[str, ...] = (RECORD_AUDIO,),
        manifest_tree: str = "E: manifest (line=2)\n",
        contents_error: str | None = None,
    ):
        """Runs ./x android with Gradle faked. `zipalign_rc` None means no zipalign in the SDK."""
        sdk = make_sdk(tmp)
        apk = tmp / "app-debug.apk"
        out_dir = tmp / "out"
        zipalign = tmp / "zipalign"
        aapt2 = tmp / "aapt2"
        calls: list[list[str]] = []

        def fake_run(cmd, **kwargs):
            calls.append(cmd)
            if cmd[0] == str(zipalign):
                return subprocess.CompletedProcess(cmd, zipalign_rc, stdout="")
            if cmd[0] == str(aapt2):
                out = permission_listing(*permissions) if cmd[2] == "permissions" else manifest_tree
                return subprocess.CompletedProcess(cmd, 0, stdout=out)
            if apk_bytes is not None:
                apk.write_bytes(apk_bytes)
            elif apk_libs is not None:
                write_apk(apk, apk_libs, zip_align)
            return subprocess.CompletedProcess(cmd, gradle_rc, stdout="BUILD\n* What went wrong:\nboom\n")

        with contextlib.ExitStack() as stack:
            stack.enter_context(mock.patch.object(common, "OUT_DIR", out_dir))
            stack.enter_context(mock.patch.object(android, "ANDROID_APK", apk))
            stack.enter_context(mock.patch.object(android, "ANDROID_DIR", tmp))
            stack.enter_context(mock.patch.object(android, "find_android_sdk", return_value=sdk))
            # Hermetic: no JDK needs to be on PATH, and zipalign is faked or absent.
            stack.enter_context(mock.patch.dict(os.environ, {"JAVA_HOME": str(tmp / "jdk")}))
            stack.enter_context(
                mock.patch.object(
                    apk_check, "find_zipalign", return_value=None if zipalign_rc is None else zipalign
                )
            )
            stack.enter_context(
                mock.patch.object(android, "find_cmake_dir", return_value=(Path("/usr"), "3.28.3"))
            )
            stack.enter_context(mock.patch.object(android, "deps_cache_dir", return_value=tmp / "cache"))
            stack.enter_context(mock.patch.object(android, "source_version", return_value="1.0.0"))
            stack.enter_context(mock.patch.object(android, "ensure_sdl3_source"))
            stack.enter_context(mock.patch.object(lock, "acquire_build_lock", contextlib.nullcontext))
            stack.enter_context(mock.patch.object(subprocess, "run", side_effect=fake_run))
            error = RuntimeError(contents_error) if contents_error else None
            stack.enter_context(
                mock.patch.object(release_package, "check_apk_contents", side_effect=error)
            )
            rc, payload, lines = android.run_android(2)
        report = json.loads((out_dir / "android.json").read_text(encoding="utf-8"))
        return rc, payload, lines, report, calls

    def test_run_android_reports_the_apk(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            libs = {"lib/arm64-v8a/libspectrae.so": make_elf([16384, 16384])}
            rc, payload, lines, report, calls = self._run(Path(tmp), 0, libs)
        self.assertEqual(rc, 0)
        self.assertEqual(report["status"], "ok")
        self.assertGreater(report["apk_bytes"], 0)
        self.assertEqual(report["page_misaligned_libs"], [])
        self.assertEqual(report["abi"], "arm64-v8a")
        self.assertTrue(lines[0].startswith("android: ok"))
        self.assertLessEqual(len(lines), 10)
        self.assertIn("--max-workers=2", calls[0])
        self.assertEqual(payload["cmake_version"], "3.28.3")

    def test_run_android_fails_when_the_apk_lacks_a_visual(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            libs = {"lib/arm64-v8a/libspectrae.so": make_elf([16384, 16384])}
            error = "the package is missing: assets/presets/presets/a.milk"
            rc, _payload, lines, report, _calls = self._run(Path(tmp), 0, libs, contents_error=error)
        self.assertEqual(rc, 1)
        self.assertEqual((report["status"], report["error"]), ("fail", error))
        self.assertIn(error, lines[0])

    def test_run_android_fails_on_gradle_error_within_budget(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            rc, _payload, lines, report, _calls = self._run(Path(tmp), 1, None)
        self.assertEqual(rc, 1)
        self.assertEqual(report["status"], "fail")
        self.assertEqual(report["gradle_rc"], 1)
        self.assertTrue(any("What went wrong" in line for line in lines))
        self.assertLessEqual(len(lines), 10)

    def test_run_android_records_the_manifest_permissions(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            libs = {"lib/arm64-v8a/libspectrae.so": make_elf([16384])}
            rc, _payload, _lines, report, _calls = self._run(Path(tmp), 0, libs, zipalign_rc=0)
        self.assertEqual(rc, 0)
        self.assertEqual(report["permissions"], [RECORD_AUDIO])

    def test_run_android_rejects_a_foreground_service_or_its_permissions(self) -> None:
        libs = {"lib/arm64-v8a/libspectrae.so": make_elf([16384])}
        forbidden = (
            "android.permission.FOREGROUND_SERVICE",
            "android.permission.FOREGROUND_SERVICE_MEDIA_PROJECTION",
            "android.permission.POST_NOTIFICATIONS",
        )
        for name in forbidden:
            with self.subTest(permission=name), tempfile.TemporaryDirectory() as tmp:
                rc, _payload, _lines, report, _calls = self._run(
                    Path(tmp), 0, libs, zipalign_rc=0, permissions=(RECORD_AUDIO, name)
                )
                self.assertEqual(rc, 1)
                self.assertIn(name, report["error"])
        tree = "A: http://schemas.android.com/apk/res/android:foregroundServiceType(0x01010599)=0x20\n"
        with tempfile.TemporaryDirectory() as tmp:
            rc, _payload, _lines, report, _calls = self._run(
                Path(tmp), 0, libs, zipalign_rc=0, manifest_tree=tree
            )
        self.assertEqual(rc, 1)
        self.assertIn("foreground service", report["error"])

    def test_run_android_rejects_an_unreadable_permission_listing(self) -> None:
        libs = {"lib/arm64-v8a/libspectrae.so": make_elf([16384])}
        with tempfile.TemporaryDirectory() as tmp:
            rc, _payload, _lines, report, _calls = self._run(
                Path(tmp), 0, libs, zipalign_rc=0, permissions=()
            )
        self.assertEqual(rc, 1)
        self.assertIn("no permissions", report["error"])

    def test_run_android_rejects_libraries_not_aligned_for_16k_pages(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            libs = {
                "lib/arm64-v8a/libSDL3.so": make_elf([16384]),
                "lib/arm64-v8a/libspectrae.so": make_elf([16384, 4096]),
            }
            rc, _payload, lines, report, _calls = self._run(Path(tmp), 0, libs)
        self.assertEqual(rc, 1)
        self.assertEqual(report["status"], "fail")
        self.assertEqual(
            report["page_misaligned_libs"], ["lib/arm64-v8a/libspectrae.so (LOAD align 0x1000)"]
        )
        self.assertIn("16 KB", lines[0])

    def test_run_android_rejects_libraries_at_unaligned_zip_offsets(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            libs = {"lib/arm64-v8a/libspectrae.so": make_elf([16384])}
            rc, _payload, lines, report, _calls = self._run(Path(tmp), 0, libs, zip_align=None)
        self.assertEqual(rc, 1)
        self.assertEqual(len(report["page_misaligned_libs"]), 1)
        self.assertIn("ZIP offset", report["page_misaligned_libs"][0])
        self.assertIn("16 KB", lines[0])

    def test_run_android_rejects_missing_or_empty_native_libraries(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            rc, _payload, _lines, report, _calls = self._run(Path(tmp), 0, {})
        self.assertEqual(rc, 1)
        self.assertIn("lib/arm64-v8a/", report["error"])
        with tempfile.TemporaryDirectory() as tmp:
            libs = {
                "lib/arm64-v8a/libSDL3.so": make_elf([16384]),
                "lib/arm64-v8a/libspectrae.so": b"",
            }
            rc, _payload, _lines, report, _calls = self._run(Path(tmp), 0, libs)
        self.assertEqual(rc, 1)
        self.assertEqual(report["empty_libs"], ["lib/arm64-v8a/libspectrae.so"])

    def test_run_android_reports_a_damaged_apk(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            rc, _payload, lines, report, _calls = self._run(
                Path(tmp), 0, None, apk_bytes=b"not a zip"
            )
        self.assertEqual(rc, 1)
        self.assertEqual(report["status"], "fail")
        self.assertIn("not a readable ZIP", report["error"])
        self.assertLessEqual(len(lines), 10)

    def test_run_android_runs_zipalign_check(self) -> None:
        libs = {"lib/arm64-v8a/libspectrae.so": make_elf([16384])}
        with tempfile.TemporaryDirectory() as tmp:
            rc, _payload, _lines, report, calls = self._run(Path(tmp), 0, libs, zipalign_rc=0)
        self.assertEqual(rc, 0)
        self.assertIn(["-c", "-P", "16"], [cmd[1:4] for cmd in calls])
        self.assertEqual(report["zipalign_rc"], 0)
        with tempfile.TemporaryDirectory() as tmp:
            rc, _payload, _lines, report, _calls = self._run(Path(tmp), 0, libs, zipalign_rc=1)
        self.assertEqual(rc, 1)
        self.assertIn("zipalign", report["error"])

    def test_find_zipalign_picks_newest_build_tools(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            sdk = make_sdk(Path(tmp))
            self.assertIsNone(apk_check.find_zipalign(sdk))
            exe = "zipalign.exe" if platform.system() == "Windows" else "zipalign"
            for version in ("9.0.0", "35.0.0", "36.0.0-rc1"):
                (sdk / "build-tools" / version).mkdir(parents=True)
            for version in ("9.0.0", "35.0.0"):
                (sdk / "build-tools" / version / exe).write_bytes(b"")
            self.assertEqual(apk_check.find_zipalign(sdk), sdk / "build-tools" / "35.0.0" / exe)
            self.assertIsNone(apk_check.find_zipalign(None))

    def test_elf_min_load_align(self) -> None:
        self.assertEqual(apk_check.elf_min_load_align(make_elf([65536, 16384])), 16384)
        self.assertIsNone(apk_check.elf_min_load_align(make_elf([])))
        self.assertIsNone(apk_check.elf_min_load_align(b"not an elf"))

    def test_run_android_reports_missing_toolchain(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            out_dir = Path(tmp) / "out"
            with mock.patch.object(common, "OUT_DIR", out_dir), mock.patch.object(
                android, "find_android_sdk", return_value=None
            ), mock.patch.object(android, "find_cmake_dir", return_value=(None, "")):
                rc, _payload, lines = android.run_android(2)[0:3]
            report = json.loads((out_dir / "android.json").read_text(encoding="utf-8"))
        self.assertEqual(rc, 1)
        self.assertEqual(report["status"], "fail")
        self.assertIn("ANDROID_HOME", report["error"])
        self.assertTrue(any("CMake" in line for line in lines))


if __name__ == "__main__":
    unittest.main()
