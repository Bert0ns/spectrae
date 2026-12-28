"""Unit tests for ./x release: tags, publish decisions, checksums, packaging, and the workflow."""

from __future__ import annotations

import base64
import contextlib
import hashlib
import io
import json
import os
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

import xlib_path  # noqa: F401 (puts tools/ on sys.path)

from xlib import android, cli, common, release, release_package

sys.path.insert(0, str(xlib_path.REPO_ROOT / "tools" / "pack"))
import build_notice  # noqa: E402

try:
    import yaml
except ImportError:  # Not stdlib; the workflow checks are skipped without it.
    yaml = None

WORKFLOW = xlib_path.REPO_ROOT / ".github" / "workflows" / "release.yml"
PACK_FILES = (build_notice.PACK_DIR / "pack_files.txt").read_text(encoding="utf-8").splitlines()
SECRETS = {name: "value" for name in release_package.SIGNING_VARS}


class TagTest(unittest.TestCase):
    def test_stable_and_prerelease_tags(self) -> None:
        stable = release.parse_tag("v1.2.3")
        self.assertEqual((stable.name, stable.prerelease, stable.code), ("1.2.3", False, 1020399))
        for tag in ("v1.2.3-alpha", "v1.2.3-beta.2", "v1.2.3-rc1"):
            self.assertTrue(release.parse_tag(tag).prerelease, tag)

    def test_version_codes_increase_with_release_order(self) -> None:
        tags = ["v0.1.0-alpha", "v0.1.0-alpha.2", "v0.1.0-beta", "v0.1.0-rc.1", "v0.1.0",
                "v0.1.1-alpha", "v0.2.0", "v1.0.0"]  # fmt: skip
        codes = [release.parse_tag(tag).code for tag in tags]
        self.assertEqual(codes, sorted(set(codes)))

    def test_rejects_malformed_and_out_of_range_tags(self) -> None:
        for tag in ("1.2.3", "v1.2", "v1.2.3-nightly", "v1.2.3\nrc", "v1.100.0",
                    "v1.0.0-alpha.30", "v1.2.3;rm", "v0.0.0-alpha"):  # fmt: skip
            with self.assertRaises(ValueError, msg=tag):
                release.parse_tag(tag)


class PlanTest(unittest.TestCase):
    def test_tag_push_publishes(self) -> None:
        outputs = release.plan("push", "v1.0.0", True)
        self.assertEqual((outputs["publish"], outputs["prerelease"], outputs["ref"]),
                         ("true", "false", ""))  # fmt: skip

    def test_dry_run_dispatch_does_not_publish_and_defaults_the_tag(self) -> None:
        outputs = release.plan("workflow_dispatch", "", True)
        self.assertEqual((outputs["publish"], outputs["tag"]), ("false", release.DRY_RUN_TAG))

    def test_real_dispatch_builds_the_tag(self) -> None:
        outputs = release.plan("workflow_dispatch", "v2.0.0-beta", False)
        self.assertEqual((outputs["publish"], outputs["prerelease"], outputs["ref"]),
                         ("true", "true", "refs/tags/v2.0.0-beta"))  # fmt: skip

    def test_real_dispatch_needs_a_tag(self) -> None:
        with self.assertRaises(ValueError):
            release.plan("workflow_dispatch", "", False)

    def test_pull_request_never_publishes(self) -> None:
        self.assertEqual(release.plan("pull_request", "", False)["publish"], "false")

    def plan_outputs(self, *args: str) -> str:
        with tempfile.TemporaryDirectory() as tmp:
            output = Path(tmp) / "output"
            with mock.patch.object(common, "OUT_DIR", Path(tmp) / "out"), mock.patch.dict(
                os.environ, {"GITHUB_OUTPUT": str(output)}
            ), contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(cli.main(["release", "plan", *args]), 0)
            return output.read_text(encoding="utf-8")

    def test_cli_writes_github_outputs(self) -> None:
        self.assertIn("publish=true\n", self.plan_outputs("--event", "push", "--tag", "v1.0.0"))

    def test_only_an_explicit_false_turns_the_dry_run_off(self) -> None:
        dispatch = ("--event", "workflow_dispatch", "--tag", "v1.0.0")
        for args, publish in (((), "false"), (("--dry-run", ""), "false"),
                              (("--dry-run", "true"), "false"), (("--dry-run", "false"), "true")):  # fmt: skip
            with self.subTest(args=args):
                self.assertIn(f"publish={publish}\n", self.plan_outputs(*dispatch, *args))


class ChecksumTest(unittest.TestCase):
    def fill(self, dist: Path, signed: bool) -> list[str]:
        names = [
            release.linux_archive_name("1.0.0"),
            release.windows_archive_name("1.0.0"),
            release.apk_name("1.0.0", signed),
            release.source_archive_name("1.0.0"),
        ]
        for name in names:
            (dist / name).write_bytes(name.encode())
        return names

    def test_lists_every_artifact_and_is_stable_on_rerun(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            dist = Path(tmp)
            names = self.fill(dist, signed=True)
            for _ in range(2):
                self.assertEqual(release.write_checksums(dist, "1.0.0", True), sorted(names))
            lines = (dist / release.CHECKSUMS).read_text(encoding="utf-8").splitlines()
            self.assertEqual(
                lines, [f"{hashlib.sha256(n.encode()).hexdigest()}  {n}" for n in sorted(names)]
            )

    def test_publishing_rejects_an_unsigned_apk(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            self.fill(Path(tmp), signed=False)
            with self.assertRaises(ValueError):
                release.write_checksums(Path(tmp), "1.0.0", True)
            release.write_checksums(Path(tmp), "1.0.0", False)

    def test_missing_platform_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            self.fill(Path(tmp), signed=True)
            (Path(tmp) / release.windows_archive_name("1.0.0")).unlink()
            with self.assertRaisesRegex(ValueError, "windows"):
                release.write_checksums(Path(tmp), "1.0.0", True)


def fake_build(root: Path, platform_name: str, projectm: bool) -> Path:
    build_dir = root / "build"
    desktop = build_dir / "hosts" / "desktop"
    desktop.mkdir(parents=True)
    exe = ".exe" if platform_name == "windows" else ""
    (desktop / f"spectrae_desktop{exe}").write_bytes(b"exe")
    if platform_name == "windows":
        (desktop / "Spectrae.scr").write_bytes(b"exe")
    value = "ON" if projectm else "OFF"
    (build_dir / "CMakeCache.txt").write_text(
        f"SPECTRAE_ENABLE_PROJECTM:BOOL={value}\n", encoding="utf-8"
    )
    library = build_dir / "_deps" / "projectm-build" / "src"
    library.mkdir(parents=True)
    if projectm:
        name = "projectM-4.dll" if platform_name == "windows" else "libprojectM-4.so.4.1.8"
        (library / name).write_bytes(b"library")
        if platform_name == "windows":  # spectrae_bundle_projectm_dll() copies it beside the host.
            (desktop / name).write_bytes(b"library")
    return build_dir


def fake_redist(root: Path) -> dict[str, str]:
    crt = root / "redist" / "x64" / "Microsoft.VC145.CRT"
    crt.mkdir(parents=True)
    for name in ("msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"):
        (crt / name).write_bytes(b"crt")
    return {"VCToolsRedistDir": str(root / "redist")}


class PackageTest(unittest.TestCase):
    version = release.parse_tag("v1.0.0")

    def stage(self, root: Path, platform_name: str, projectm: bool) -> Path:
        stage = root / "spectrae-1.0.0"
        with mock.patch.dict(os.environ, fake_redist(root)):
            release_package.stage_desktop(
                platform_name, self.version, fake_build(root, platform_name, projectm), stage
            )
        return stage

    @unittest.skipIf(os.name == "nt", "symlinks need privileges on Windows")
    def test_linux_archive_holds_the_library_pack_and_licenses(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            stage = self.stage(Path(tmp), "linux", projectm=True)
            archive = Path(tmp) / "package.tar.gz"
            release_package.archive_tree(stage, archive)
            with tarfile.open(archive) as tar:
                names = {n.removeprefix("spectrae-1.0.0/") for n in tar.getnames()}
                link = tar.getmember("spectrae-1.0.0/lib/libprojectM-4.so")
            self.assertTrue(link.issym())
            for name in ("spectrae_desktop", "lib/libprojectM-4.so.4", "presets/manifest.json",
                         "licenses/LGPL-2.1.txt", "licenses/NOTICE.txt", "licenses/LICENSE",
                         "LICENSE", "README.txt"):  # fmt: skip
                self.assertIn(name, names)
            release_package.check_pack(names, "presets/")

    @unittest.skipIf(os.name == "nt", "symlinks need privileges on Windows")
    def test_linux_refuses_a_build_without_projectm(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            with self.assertRaisesRegex(RuntimeError, "libprojectM"):
                self.stage(Path(tmp), "linux", projectm=False)

    def test_windows_ships_the_dll_only_when_projectm_is_built(self) -> None:
        for projectm in (False, True):
            with self.subTest(projectm=projectm), tempfile.TemporaryDirectory() as tmp:
                stage = self.stage(Path(tmp), "windows", projectm)
                archive = Path(tmp) / "package.zip"
                release_package.archive_tree(stage, archive)
                with zipfile.ZipFile(archive) as zipped:
                    names = {n.removeprefix("spectrae-1.0.0/") for n in zipped.namelist()}
                self.assertEqual("projectM-4.dll" in names, projectm)
                self.assertEqual("licenses/LGPL-2.1.txt" in names, projectm)
                self.assertLessEqual(
                    {"spectrae_desktop.exe", "Spectrae.scr", "msvcp140.dll", "vcruntime140_1.dll"},
                    names,
                )
                self.assertIn("licenses/NOTICE.txt", names)
                release_package.check_pack(names, "presets/")
                notice = (stage / "licenses" / "NOTICE.txt").read_text(encoding="utf-8")
                self.assertEqual("libprojectM v" in notice, projectm)
                self.assertEqual("Milan Ikits" in notice, projectm)

    def test_windows_without_the_screensaver_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = fake_build(Path(tmp), "windows", projectm=False)
            (build_dir / "hosts" / "desktop" / "Spectrae.scr").unlink()
            with mock.patch.dict(os.environ, fake_redist(Path(tmp))), self.assertRaisesRegex(
                RuntimeError, "Spectrae.scr"
            ):
                release_package.stage_desktop(
                    "windows", self.version, build_dir, Path(tmp) / "stage"
                )

    def test_windows_without_the_vc_runtime_fails(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "VCToolsRedistDir"):
            release_package.vc_runtime_dlls({})

    def test_projectm_enabled_without_a_dll_fails(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            build_dir = fake_build(Path(tmp), "windows", projectm=True)
            (build_dir / "hosts" / "desktop" / "projectM-4.dll").unlink()
            with mock.patch.dict(os.environ, fake_redist(Path(tmp))), self.assertRaisesRegex(
                RuntimeError, "projectM-4.dll"
            ):
                release_package.stage_desktop(
                    "windows", self.version, build_dir, Path(tmp) / "stage"
                )

    def test_libprojectm_source_archive_drops_the_patch_stamp(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / "_deps" / "projectm-src"
            source.mkdir(parents=True)
            (source / "CMakeLists.txt").write_text("", encoding="utf-8")
            (source / ".spectrae-patch-stamp").write_text("", encoding="utf-8")
            archive = Path(tmp) / "src.tar.gz"
            release_package.archive_projectm_source(Path(tmp), archive)
            with tarfile.open(archive) as tar:
                self.assertEqual(sorted(tar.getnames()), ["src", "src/CMakeLists.txt"])


class VerifyDesktopTest(unittest.TestCase):
    def verify(
        self,
        platform_name: str,
        report: dict[str, object],
        stderr: str = "",
        rc: int = 0,
        pack: list[str] = PACK_FILES,
    ) -> None:
        def run(command: list[str], **_: object) -> subprocess.CompletedProcess[str]:
            exe = Path(command[-1] if command[0] == "ldd" else command[0])
            if command[0] == "ldd":
                linked = f"libprojectM-4.so.4 => {exe.parent / 'lib'}/libprojectM-4.so.4 (0x0)"
                return subprocess.CompletedProcess(command, 0, linked, "")
            Path(command[command.index("--out") + 1]).write_text(json.dumps(report), encoding="utf-8")
            return subprocess.CompletedProcess(command, rc, "", stderr)

        with tempfile.TemporaryDirectory() as tmp:
            archive = Path(tmp) / "package.zip"
            with zipfile.ZipFile(archive, "w") as zipped:
                for name in pack:
                    zipped.writestr(f"spectrae-1.0.0/presets/{name}", "")
            with mock.patch.object(common, "OUT_DIR", Path(tmp) / "out"), mock.patch.object(
                subprocess, "run", side_effect=run
            ):
                release_package.verify_desktop(archive, platform_name, True, "1.2.3")

    def test_projectm_must_play_the_bundled_pack(self) -> None:
        playing = {"version": "1.2.3", "engine": "projectm", "renderer": "llvmpipe"}
        for platform_name in ("linux", "windows"):
            with self.subTest(platform=platform_name):
                self.verify(platform_name, playing, release_package.BUNDLED_PACK_MESSAGE)
                with self.assertRaisesRegex(RuntimeError, "bundled pack"):
                    self.verify(platform_name, playing)
                with self.assertRaisesRegex(RuntimeError, "bundled pack"):
                    self.verify(platform_name, playing | {"engine": "native"})
                with self.assertRaisesRegex(RuntimeError, "says it is 1.2.4, not 1.2.3"):
                    self.verify(platform_name, playing | {"version": "1.2.4"})

    def test_every_visual_must_be_in_the_archive(self) -> None:
        playing = {"version": "1.2.3", "engine": "projectm", "renderer": "llvmpipe"}
        lotus = next(name for name in PACK_FILES if "Lotus" in name)
        for platform_name in ("linux", "windows"):
            with self.subTest(platform=platform_name), self.assertRaisesRegex(
                RuntimeError, f"missing: presets/{lotus}"
            ):
                self.verify(
                    platform_name,
                    playing,
                    release_package.BUNDLED_PACK_MESSAGE,
                    pack=[name for name in PACK_FILES if name != lotus],
                )

    def test_only_windows_may_fall_back_to_software(self) -> None:
        software = {"version": "1.2.3", "engine": "none", "renderer": "software"}
        self.verify("windows", software)
        with self.assertRaisesRegex(RuntimeError, "bundled pack"):
            self.verify("linux", software)
        with self.assertRaisesRegex(RuntimeError, "selftest failed"):
            self.verify("windows", software, rc=1)


class ApkContentsTest(unittest.TestCase):
    def check(self, names: tuple[str, ...], notice: str) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            apk = Path(tmp) / "app.apk"
            with zipfile.ZipFile(apk, "w") as archive:
                for name in names:
                    archive.writestr(name, notice if name.endswith("NOTICE.txt") else "x")
            release_package.check_apk_contents(apk)

    def test_needs_every_library_and_a_current_notice(self) -> None:
        notice = build_notice.build_notice("android")
        pack = [f"assets/presets/{name}" for name in PACK_FILES]
        names = tuple(dict.fromkeys([*release_package.APK_REQUIRED, *pack]))
        self.check(names, notice)
        visual = next(name for name in pack if "Event_Horizon" in name)
        for name in (*release_package.APK_REQUIRED, visual):
            with self.subTest(missing=name), self.assertRaisesRegex(RuntimeError, name):
                self.check(tuple(n for n in names if n != name), notice)
        with self.assertRaisesRegex(RuntimeError, "stale"):
            self.check(names, "old")


class SigningTest(unittest.TestCase):
    def test_all_secrets_sign_and_none_is_unsigned(self) -> None:
        self.assertTrue(release_package.signing_config(SECRETS, require=True))
        self.assertFalse(release_package.signing_config({}, require=False))

    def test_publishing_without_secrets_and_partial_secrets_fail(self) -> None:
        with self.assertRaises(RuntimeError):
            release_package.signing_config({}, require=True)
        with self.assertRaisesRegex(RuntimeError, "ANDROID_KEY_PASSWORD"):
            release_package.signing_config(
                {k: v for k, v in SECRETS.items() if k != "ANDROID_KEY_PASSWORD"}, require=False
            )

    def test_passwords_stay_out_of_argv_and_a_bad_signature_is_removed(self) -> None:
        env = dict(SECRETS, ANDROID_KEYSTORE_BASE64=base64.b64encode(b"ks").decode(),
                   ANDROID_KEYSTORE_PASSWORD="store-secret", ANDROID_KEY_PASSWORD="key-secret")  # fmt: skip
        failed = subprocess.CompletedProcess([], 1, "", "boom")
        with tempfile.TemporaryDirectory() as tmp:
            signed = Path(tmp) / "signed.apk"
            signed.write_bytes(b"partial")
            with mock.patch.object(subprocess, "run", return_value=failed) as run:
                with self.assertRaisesRegex(RuntimeError, "boom"):
                    release_package.sign_apk(Path("apksigner"), Path("in.apk"), signed, env)
            argv = " ".join(run.call_args.args[0])
            self.assertNotIn("store-secret", argv)
            self.assertNotIn("key-secret", argv)
            self.assertFalse(signed.exists())


class GradleTest(unittest.TestCase):
    def test_release_builds_the_tag_version(self) -> None:
        command = android.gradle_command(2, Path("/c"), "Linux", release.parse_tag("v1.2.3"))
        self.assertIn("-Pspectrae.versionName=1.2.3", command)
        self.assertIn("-Pspectrae.versionCode=1020399", command)
        self.assertEqual(command[-1], "assembleRelease")
        debug = android.gradle_command(2, Path("/c"), "Linux", dev_version="1.2.3-dev (abc1234)")
        self.assertEqual(debug[-1], "assembleDebug")
        self.assertIn("-Pspectrae.versionName=1.2.3-dev (abc1234)", debug)
        self.assertFalse(any("versionCode" in argument for argument in debug))


class NoticeTest(unittest.TestCase):
    def test_committed_android_notice_is_current(self) -> None:
        self.assertEqual(
            build_notice.ANDROID_NOTICE.read_text(encoding="utf-8"),
            build_notice.build_notice("android"),
            "run python3 tools/pack/build_notice.py",
        )

    def test_every_bundled_preset_is_credited(self) -> None:
        manifest = build_notice.PACK_DIR / "manifest.json"
        presets = json.loads(manifest.read_text(encoding="utf-8"))["presets"]
        for platform_name in build_notice.PLATFORMS:
            notice = build_notice.build_notice(platform_name)
            credits = [line for line in notice.splitlines() if line.startswith("- ")]
            for preset in presets:
                title = preset["name"].split(" - ", 1)[-1]
                self.assertIn(f"- {preset['author'] or 'unknown'}: {title}", credits)
            self.assertIn("https://github.com/Bert0ns/spectrae/issues", notice)

    def test_own_presets_are_apart_from_the_community_ones(self) -> None:
        for platform_name in build_notice.PLATFORMS:
            notice = build_notice.build_notice(platform_name)
            own, rest = notice.split("\nThird-party software notices\n")
            own_credits = [line for line in own.splitlines() if line.startswith("- ")]
            self.assertEqual(
                own_credits,
                [f"- Spectrae: {title}"
                 for title in ("Event Horizon", "Lotus", "Northern Lake", "Silk Threads")],
            )  # fmt: skip
            self.assertIn("under the same license, AGPL-3.0-only", own)
            self.assertNotIn("- Spectrae: ", rest)

    def test_full_license_texts_are_included(self) -> None:
        mit_end = "THE SOFTWARE IS PROVIDED \"AS IS\""
        for platform_name in ("linux", "android"):
            notice = build_notice.build_notice(platform_name)
            # projectm-eval, hlslparser, GLM, and miniz each carry the whole MIT permission text;
            # the OFL opens its own with the same words.
            self.assertEqual(notice.count("Permission is hereby granted, free of charge"), 5)
            self.assertEqual(notice.count(mit_end), 4)
            for needle in ("Nullsoft", "Adrien Descamps", "Alan Ott", "Sam Lantinga",
                           "Mikko Mononen", "The Archivo Project Authors", "SIL OPEN FONT LICENSE Version 1.1",
                           "TERMS AND CONDITIONS FOR USE, REPRODUCTION, AND DISTRIBUTION"):  # fmt: skip
                self.assertIn(needle, notice)

    def test_sdl_version_matches_the_build(self) -> None:
        self.assertEqual(build_notice.SDL3_VERSION, android.SDL3_VERSION)

    def test_glew_version_matches_the_build(self) -> None:
        cmake = (xlib_path.REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(f"/glew-{build_notice.GLEW_VERSION}.tgz", cmake)

    def test_stb_versions_match_the_build(self) -> None:
        cmake = (xlib_path.REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(f"/stb_truetype-{build_notice.STB_TRUETYPE_VERSION}-src", cmake)
        self.assertIn(f"/stb_image-{build_notice.STB_IMAGE_VERSION}-src", cmake)

    def test_nanosvg_commit_matches_the_build(self) -> None:
        cmake = (xlib_path.REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn(f"set(SPECTRAE_NANOSVG_COMMIT {build_notice.NANOSVG_COMMIT}", cmake)
        self.assertIn(f"/nanosvg-{build_notice.NANOSVG_COMMIT}-src", cmake)


class WorkflowTest(unittest.TestCase):
    def test_dist_presets_exist_for_packaging(self) -> None:
        data = json.loads((xlib_path.REPO_ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
        for kind in ("configurePresets", "buildPresets"):
            names = {item["name"] for item in data[kind]}
            self.assertLessEqual(set(release_package.PRESETS.values()), names, kind)

    @unittest.skipIf(yaml is None, "PyYAML not installed")
    def test_release_workflow(self) -> None:
        workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
        triggers = workflow[True]  # YAML 1.1 reads the `on` key as a boolean.
        self.assertEqual(triggers["push"]["tags"], ["v*"])
        inputs = triggers["workflow_dispatch"]["inputs"]
        self.assertTrue(inputs["dry_run"]["default"])
        self.assertIn("tag", inputs)
        self.assertEqual(workflow["permissions"], {"contents": "read"})
        jobs = workflow["jobs"]
        writers = [name for name, job in jobs.items() if job.get("permissions")]
        self.assertEqual(writers, ["publish"])
        self.assertIn("needs.plan.outputs.publish == 'true'", jobs["publish"]["if"])
        self.assertIn("github.event_name != 'pull_request'", jobs["publish"]["if"])
        self.assertEqual(
            set(jobs["publish"]["needs"]), {"plan", "bundle"}
        )
        # Secrets reach only the Android packaging step, and never a pull_request run.
        steps = [step for job in jobs.values() for step in job.get("steps", [])]
        with_secrets = [step for step in steps if "secrets." in json.dumps(step)]
        self.assertEqual(len(with_secrets), 1)
        for value in with_secrets[0]["env"].values():
            if "secrets." in value:
                self.assertIn("github.event_name != 'pull_request'", value)


if __name__ == "__main__":
    unittest.main()
