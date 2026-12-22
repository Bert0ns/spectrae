"""Unit tests for ./x android --bundle: upload signing and the checks on the app bundle."""

from __future__ import annotations

import base64
import os
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

import xlib_path  # noqa: F401 (puts tools/ on sys.path)

from xlib import android, bundle, common, release

VERSION = release.parse_tag("v1.2.3")
UPLOAD_ENV = {
    "ANDROID_UPLOAD_KEYSTORE_BASE64": base64.b64encode(b"keystore").decode(),
    "ANDROID_UPLOAD_KEYSTORE_PASSWORD": "store-secret",
    "ANDROID_UPLOAD_KEY_ALIAS": "upload",
    "ANDROID_UPLOAD_KEY_PASSWORD": "key-secret",
}


def manifest(code: int = VERSION.code, name: str = VERSION.name, application: str = "") -> str:
    return (
        '<manifest xmlns:android="http://schemas.android.com/apk/res/android" '
        f'android:versionCode="{code}" android:versionName="{name}" '
        f'package="io.github.bert0ns.spectrae"><application {application}/></manifest>'
    )


class ManifestTest(unittest.TestCase):
    def test_accepts_a_release_manifest(self) -> None:
        bundle.check_manifest(manifest(), VERSION)
        bundle.check_manifest(manifest(application='android:debuggable="false"'), VERSION)

    def test_rejects_debuggable_and_a_version_other_than_the_tag(self) -> None:
        for xml, message in (
            (manifest(application='android:debuggable="true"'), "debuggable"),
            (manifest(code=1), "versionCode is 1"),
            (manifest(name="0.9.0"), "versionName is 0.9.0"),
        ):
            with self.assertRaisesRegex(RuntimeError, message):
                bundle.check_manifest(xml, VERSION)


class EntriesTest(unittest.TestCase):
    def test_needs_libraries_symbols_and_every_asset(self) -> None:
        libraries = ("libprojectM-4.so", "libSDL3.so", "libspectrae.so")
        licenses = ("AGPL-3.0.txt", "LGPL-2.1.txt", "NOTICE.txt")
        entries = [f"base/lib/arm64-v8a/{name}" for name in libraries]
        entries += [f"{bundle.SYMBOLS_DIR}{name}.dbg" for name in libraries]
        entries += [f"base/assets/licenses/{name}" for name in licenses]
        entries += ["base/assets/presets/manifest.json", "base/assets/presets/presets/a.milk"]
        with tempfile.TemporaryDirectory() as tmp:
            assets = Path(tmp) / "assets"
            (assets / "presets" / "presets").mkdir(parents=True)
            (assets / "presets" / "presets" / "a.milk").write_text("a", encoding="utf-8")
            path = Path(tmp) / "app.aab"

            def write(names: list[str]) -> None:
                with zipfile.ZipFile(path, "w") as archive:
                    for name in names:
                        archive.writestr(name, "x")

            write(entries)
            bundle.check_bundle_entries(path, assets)
            for dropped in entries:
                write([name for name in entries if name != dropped])
                with self.assertRaisesRegex(RuntimeError, "bundle is missing"):
                    bundle.check_bundle_entries(path, assets)


class SigningTest(unittest.TestCase):
    def test_the_upload_key_has_its_own_variables(self) -> None:
        self.assertEqual(set(bundle.UPLOAD_SIGNING_VARS), set(UPLOAD_ENV))

    def test_passwords_stay_out_of_argv(self) -> None:
        calls: list[list[str]] = []

        def fake_run(command: list[str], **_kwargs: object) -> subprocess.CompletedProcess[str]:
            calls.append(command)
            return subprocess.CompletedProcess(command, 0, stdout="jar verified.\n", stderr="")

        with mock.patch.object(subprocess, "run", side_effect=fake_run), mock.patch.object(
            bundle, "java_tool", side_effect=lambda name: name
        ):
            bundle.sign_bundle(Path("in.aab"), Path("out.aab"), UPLOAD_ENV)
        argv = " ".join(part for command in calls for part in command)
        self.assertNotIn("secret", argv)
        self.assertIn("-storepass:env ANDROID_UPLOAD_KEYSTORE_PASSWORD", argv)

    def test_an_unsigned_jar_is_not_verified(self) -> None:
        done = subprocess.CompletedProcess([], 0, stdout="jar is unsigned.\n", stderr="")
        with mock.patch.object(subprocess, "run", return_value=done), mock.patch.object(
            bundle, "java_tool", side_effect=lambda name: name
        ), self.assertRaisesRegex(RuntimeError, "did not verify"):
            bundle.sign_bundle(Path("in.aab"), Path("out.aab"), UPLOAD_ENV)

    def test_a_bundle_that_fails_a_check_is_removed(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            (root / "app.aab").write_bytes(b"x")
            with mock.patch.object(common, "OUT_DIR", root / "out"), mock.patch.object(
                bundle, "check_bundle", side_effect=RuntimeError("bad")
            ), self.assertRaisesRegex(RuntimeError, "bad"):
                bundle.finish_bundle(root / "app.aab", VERSION, root, root, False, {})
            self.assertEqual(list((root / "out" / "bundle").iterdir()), [])


class GradleTest(unittest.TestCase):
    def test_bundle_runs_bundle_release_with_the_tag_version(self) -> None:
        cmd = android.gradle_command(2, Path("/c"), "Linux", release_version=VERSION, bundle=True)
        self.assertEqual(cmd[-1], "bundleRelease")
        self.assertIn(f"-Pspectrae.versionCode={VERSION.code}", cmd)

    def test_a_partial_upload_key_fails_before_building(self) -> None:
        with tempfile.TemporaryDirectory() as tmp, mock.patch.object(
            common, "OUT_DIR", Path(tmp)
        ), mock.patch.dict(os.environ, {"ANDROID_UPLOAD_KEY_ALIAS": "upload"}), mock.patch.object(
            subprocess, "run"
        ) as run, mock.patch.object(
            android, "find_android_sdk", return_value=None
        ), mock.patch.object(android, "find_cmake_dir", return_value=(None, "")):
            rc, payload, _lines = android.run_android(2, VERSION, bundle=True)
        self.assertEqual(rc, 1)
        self.assertIn("ANDROID_UPLOAD_KEYSTORE_BASE64", payload["error"])
        run.assert_not_called()


if __name__ == "__main__":
    unittest.main()
