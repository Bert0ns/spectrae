"""Unit tests for tools/pack/build_pack.py."""

from __future__ import annotations

import contextlib
import importlib.util
import io
import json
import os
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[2]


def load_build_pack():
    script = REPO_ROOT / "tools" / "pack" / "build_pack.py"
    spec = importlib.util.spec_from_file_location("spectrae_build_pack", script)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


PACK = load_build_pack()


class BuildPackTest(unittest.TestCase):
    def test_extract_sampler_references_filters_builtins(self) -> None:
        milk = """
        warp_1=`vec3 a = tex2D(sampler_main, uv).rgb;
        warp_2=`vec3 b = tex2D(sampler_blur1, uv).rgb;
        warp_3=`vec3 c = tex2D(sampler_fw_clouds, uv).rgb;
        comp_1=`vec3 d = tex2D(sampler_pc_fire_alpha, uv).rgb;
        comp_2=`vec3 e = tex2D(sampler_noise_lq, uv).rgb;
        comp_3=`vec3 f = tex2D(sampler_rand00, uv).rgb;
        """
        custom, uses_rand = PACK.extract_sampler_references(milk)
        self.assertEqual(custom, {"clouds", "fire_alpha"})
        self.assertTrue(uses_rand)

    def test_build_pack_selects_tv_safe_presets_and_required_textures(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            presets_zip = root / "presets.zip"
            textures_zip = root / "textures.zip"
            manifest_path = root / "manifest.json"
            out_dir = root / "out_pack"

            with zipfile.ZipFile(presets_zip, "w") as pz:
                pz.writestr(
                    "pack/cat/good_one.milk",
                    "[preset00]\nwarp_1=`tex2D(sampler_fw_clouds, uv);\n",
                )
                pz.writestr("pack/cat/good_two.milk", "[preset00]\nfDecay=0.98\n")
                pz.writestr("pack/! Transition/skip_me.milk", "[preset00]\n")
                pz.writestr("pack/cat/heavy.milk", "[preset00]\n")
                pz.writestr("pack/cat/dark.milk", "[preset00]\n")

            with zipfile.ZipFile(textures_zip, "w") as tz:
                tz.writestr("textures/textures/clouds.jpg", b"CLOUDS-BYTES")
                tz.writestr("textures/textures/unused.jpg", b"UNUSED-BYTES")

            manifest = {
                "version": 1,
                "generated_by": "spectrae_triage",
                "counts": {"tv_safe": 4, "desktop_only": 1, "blocked": 0},
                "presets": [
                    {
                        "id": "pack/cat/good_one",
                        "name": "Good One",
                        "path": "pack/cat/good_one.milk",
                        "tier": "tv-safe",
                        "complexity_score": 25,
                        "mean_luminance": 0.25,
                        "avg_motion": 0.04,
                        "flashes_per_second": 5,
                        "reason": "",
                    },
                    {
                        "id": "pack/cat/good_two",
                        "name": "Good Two",
                        "path": "pack/cat/good_two.milk",
                        "tier": "tv-safe",
                        "complexity_score": 10,
                        "mean_luminance": 0.30,
                        "avg_motion": 0.03,
                        "reason": "",
                    },
                    {
                        "id": "pack/! Transition/skip_me",
                        "name": "Transition",
                        "path": "pack/! Transition/skip_me.milk",
                        "tier": "tv-safe",
                        "complexity_score": 5,
                        "mean_luminance": 0.20,
                        "avg_motion": 0.05,
                        "reason": "",
                    },
                    {
                        "id": "pack/cat/heavy",
                        "name": "Heavy",
                        "path": "pack/cat/heavy.milk",
                        "tier": "desktop-only",
                        "complexity_score": 200,
                        "mean_luminance": 0.30,
                        "avg_motion": 0.05,
                        "reason": "",
                    },
                    {
                        "id": "pack/cat/dark",
                        "name": "Too Dark",
                        "path": "pack/cat/dark.milk",
                        "tier": "tv-safe",
                        "complexity_score": 5,
                        "mean_luminance": 0.01,
                        "avg_motion": 0.05,
                        "reason": "",
                    },
                ],
            }
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")

            listed = ["pack/cat/good_one.milk", "pack/cat/good_two.milk"]

            def build_listed() -> dict:
                return PACK.build_pack(
                    manifest_path, presets_zip, textures_zip, out_dir, listed=listed
                )

            first = build_listed()
            self.assertEqual(first["preset_count"], 2)
            self.assertEqual(first["texture_count"], 1)
            self.assertTrue((out_dir / "textures" / "clouds.jpg").is_file())
            self.assertFalse((out_dir / "textures" / "unused.jpg").exists())
            self.assertTrue((out_dir / "pack_version.txt").is_file())
            self.assertTrue((out_dir / "pack_files.txt").is_file())

            out_manifest = json.loads((out_dir / "manifest.json").read_text(encoding="utf-8"))
            self.assertEqual(out_manifest["version"], 1)
            self.assertEqual(out_manifest["counts"]["tv_safe"], 2)
            self.assertEqual(len(out_manifest["presets"]), 2)
            # Passed through when triage measured it, left out otherwise.
            flashes = {p["name"]: p.get("flashes_per_second") for p in out_manifest["presets"]}
            self.assertEqual(flashes, {"Good One": 5, "Good Two": None})
            self.assertNotIn(
                "flashes_per_second",
                next(p for p in out_manifest["presets"] if p["name"] == "Good Two"),
            )
            self.assertEqual(first["unmeasured_flashes"], 1)
            ids_before = {p["name"]: p["id"] for p in out_manifest["presets"]}
            for p in out_manifest["presets"]:
                self.assertTrue((out_dir / p["path"]).is_file())
                # IDs must never carry positional numeric prefixes like "presets/01_...".
                self.assertNotRegex(p["id"], r"^presets/\d+_")

            # Re-running with a stale file removes it and yields the exact same version hash.
            (out_dir / "stale.txt").write_text("stale", encoding="utf-8")
            second = build_listed()
            self.assertEqual(first["version"], second["version"])
            self.assertFalse((out_dir / "stale.txt").exists())

            # Inserting an earlier-sorting preset must not shift existing preset IDs.
            with zipfile.ZipFile(presets_zip, "a") as pz:
                pz.writestr("pack/cat/aaa_first.milk", "[preset00]\nfDecay=0.97\n")
            manifest["presets"].insert(
                0,
                {
                    "id": "pack/cat/aaa_first",
                    "name": "AAA First",
                    "path": "pack/cat/aaa_first.milk",
                    "tier": "tv-safe",
                    "complexity_score": 8,
                    "mean_luminance": 0.28,
                    "avg_motion": 0.04,
                    "reason": "",
                },
            )
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            listed.append("pack/cat/aaa_first.milk")
            build_listed()
            updated_manifest = json.loads((out_dir / "manifest.json").read_text(encoding="utf-8"))
            ids_after = {p["name"]: p["id"] for p in updated_manifest["presets"]}
            for name, preset_id in ids_before.items():
                self.assertEqual(ids_after[name], preset_id)

    def test_a_listed_preset_must_be_in_the_archive_and_tv_safe(self) -> None:
        entries = [
            {"path": "a.milk", "tier": "tv-safe", "reason": ""},
            {"path": "b.milk", "tier": "desktop-only", "reason": ""},
        ]
        manifest = {"version": 1, "presets": entries}
        available = {"a.milk", "b.milk", "c.milk"}
        self.assertEqual(
            PACK.select_listed_presets(manifest, ["a.milk"], available), [entries[0]]
        )
        for listed, problem in (
            (["b.milk"], "not tv-safe"),
            (["c.milk"], "not triaged"),
            (["d.milk"], "not in the archive"),
            (["a.milk", "a.milk"], "listed twice"),
            ([], "empty"),
        ):
            with self.assertRaisesRegex(RuntimeError, problem):
                PACK.select_listed_presets(manifest, listed, available)

    def test_preset_list_skips_comments_and_blank_lines(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "list.txt"
            path.write_text("# pack\n\nx/# 1 - a.milk\n", encoding="utf-8")
            self.assertEqual(PACK.read_preset_list(path), ["x/# 1 - a.milk"])

    def test_display_name_keeps_the_full_title(self) -> None:
        long_name = "AdamFX 2 Geiss - Mash-Up Sphere Xibit Graffiti Warp me Oval Interpolation"
        self.assertEqual(PACK.clean_display_name(long_name), long_name)
        self.assertEqual(PACK.clean_display_name("  a \t b\n\nc  "), "a b c")
        self.assertEqual(PACK.clean_display_name("be\x07ll\x9f"), "bell")
        self.assertEqual(
            PACK.clean_display_name("Bj\u00f6rk \u2013 \u0141\u00f3d\u017a"),
            "Bj\u00f6rk \u2013 \u0141\u00f3d\u017a",
        )
        # Decomposed letters are composed; letters outside the UI font become a space.
        self.assertEqual(PACK.clean_display_name("Bjo\u0308rk"), "Bj\u00f6rk")
        self.assertEqual(PACK.clean_display_name("Geiss \u97f3\u697d mix"), "Geiss mix")
        self.assertEqual(PACK.clean_display_name("\u97f3\u697d"), "Untitled Preset")

    def test_preset_author_is_the_part_before_the_first_dash(self) -> None:
        self.assertEqual(PACK.preset_author("suksma - Geiss - Cosmic Dust 2"), "suksma")
        self.assertEqual(PACK.preset_author("$$$ Royal - Mashup (13)"), "Royal")
        self.assertEqual(PACK.preset_author("amandio_c - secret garden"), "amandio c")
        self.assertEqual(PACK.preset_author("Mig_Oscilloscope008"), "Mig")
        self.assertEqual(PACK.preset_author("Northern Lights Bud"), "")

    def test_exclude_takes_a_path_a_file_name_or_a_shown_name(self) -> None:
        listed = ["x/a  b.milk", "x/c.milk", "y/d.milk"]
        self.assertEqual(PACK.exclude_presets(listed, ["a b"]), listed[1:])
        self.assertEqual(PACK.exclude_presets(listed, ["x/c.milk", "d"]), listed[:1])
        with self.assertRaisesRegex(RuntimeError, "not in the preset list: e"):
            PACK.exclude_presets(listed, ["e"])


class PackThumbnailTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.out_dir = self.root / "pack"
        self.names = ["Geiss - One", "Two"]
        self.owned_dir = self.root / "visuals"
        self.owned_dir.mkdir()
        self.owned: list[str] = []

    def build(self, render) -> dict:
        presets_zip = self.root / "presets.zip"
        manifest_path = self.root / "manifest.json"
        with zipfile.ZipFile(presets_zip, "w") as pz:
            for name in self.names:
                pz.writestr(f"pack/cat/{name}.milk", f"[preset00]\n// {name}\n")
        entries = [
            {
                "name": name,
                "path": f"pack/cat/{name}.milk",
                "tier": "tv-safe",
                "mean_luminance": 0.3,
                "avg_motion": 0.05,
            }
            for name in self.names
        ]
        for name in self.owned:
            path = self.owned_dir / f"{name}.milk"
            path.write_text(f"[preset00]\n// {name}\n", encoding="utf-8")
            entries.append(entries[0] | {"name": name, "path": path.name, "flashes_per_second": 2})
        manifest_path.write_text(json.dumps({"version": 1, "presets": entries}), encoding="utf-8")
        return PACK.build_pack(
            manifest_path,
            presets_zip,
            None,
            self.out_dir,
            listed=[e["path"] for e in entries if "/" in e["path"]],
            owned_dir=self.owned_dir,
            render_thumbnails=render,
        )

    @staticmethod
    def fake_render(pack_dir: Path) -> dict[str, bytes]:
        rendered = {p.stem: b"JPEG" + p.read_bytes() for p in (pack_dir / "presets").glob("*.milk")}
        return rendered | {"spectrum_bars": b"JPEG bars"}

    def read_manifest(self) -> list[dict]:
        return json.loads((self.out_dir / "manifest.json").read_text(encoding="utf-8"))["presets"]

    def test_work_is_split_without_loss(self) -> None:
        files = {f"{i}.milk": b"%d" % i for i in range(7)}
        parts = PACK.split_work(files, 3)
        self.assertEqual([len(part) for part in parts], [3, 2, 2])
        self.assertEqual({k: v for part in parts for k, v in part.items()}, files)
        self.assertEqual(len(PACK.split_work(files, 99)), 7)

    @unittest.skipIf(os.name == "nt", "the fake tool is a script with a shebang")
    def test_parallel_triage_merges_every_part(self) -> None:
        tool = self.root / "triage.py"
        tool.write_text(
            "#!/usr/bin/env python3\n"
            "import json, pathlib, sys\n"
            "arg = lambda name: pathlib.Path(sys.argv[sys.argv.index(name) + 1])\n"
            "root = arg('--presets-dir')\n"
            "paths = sorted(p.relative_to(root).as_posix() for p in root.rglob('*.milk'))\n"
            "if 'bad.milk' in paths: sys.exit('broken')\n"
            "arg('--out').write_text(json.dumps({'presets': [{'path': p} for p in paths]}))\n",
            encoding="utf-8",
        )
        tool.chmod(0o755)
        out = self.root / "merged.json"
        sources = {f"cat/{i}.milk": b"x" for i in range(5)}
        PACK.triage_presets(tool, sources, None, out, jobs=2)
        merged = json.loads(out.read_text(encoding="utf-8"))
        self.assertEqual(merged["version"], 1)
        self.assertEqual({p["path"] for p in merged["presets"]}, set(sources))
        with self.assertRaisesRegex(RuntimeError, "broken"):
            PACK.triage_presets(tool, sources | {"bad.milk": b"x"}, None, out, jobs=2)

    def test_every_preset_gets_a_listed_thumbnail(self) -> None:
        summary = self.build(self.fake_render)
        self.assertEqual(summary["thumbnail_count"], 3)
        listed = (self.out_dir / "pack_files.txt").read_text(encoding="utf-8").splitlines()
        self.assertIn("thumbnails/spectrum_bars.jpg", listed)
        presets = self.read_manifest()
        self.assertEqual({p["name"]: p["author"] for p in presets}, {"Geiss - One": "Geiss", "Two": ""})
        for p in presets:
            self.assertEqual(p["thumbnail"], f"thumbnails/{Path(p['path']).stem}.jpg")
            self.assertIn(p["thumbnail"], listed)
            self.assertEqual(
                (self.out_dir / p["thumbnail"]).read_bytes(),
                b"JPEG" + (self.out_dir / p["path"]).read_bytes(),
            )

    def test_own_presets_join_the_listed_ones(self) -> None:
        self.build(self.fake_render)
        before = {p["id"]: p for p in self.read_manifest()}
        self.owned = ["Spectrae - Mine"]
        first = self.build(self.fake_render)
        self.assertEqual(self.build(self.fake_render), first)
        presets = {p["id"]: p for p in self.read_manifest()}
        (own_id,) = presets.keys() - before.keys()
        # The community entries, ids included, stay as they were.
        self.assertEqual({k: v for k, v in presets.items() if k != own_id}, before)
        self.assertTrue(all("license" not in p for p in before.values()))
        own = presets[own_id]
        self.assertEqual(
            (own["name"], own["author"], own["license"], own["flashes_per_second"]),
            ("Spectrae - Mine", "Spectrae", "AGPL-3.0-only", 2),
        )
        self.assertTrue((self.out_dir / own["thumbnail"]).is_file())

    def test_a_flash_override_only_raises_the_measured_value(self) -> None:
        self.owned = ["Spectrae - Mine"]
        self.build(self.fake_render)
        before = self.read_manifest()
        own = next(p for p in before if p["name"] == "Spectrae - Mine")
        self.assertEqual(own["flashes_per_second"], 2)
        for override, expected in ((4, 4), (1, 2)):
            with mock.patch.dict(PACK.MIN_FLASHES_PER_SECOND, {own["id"]: override}):
                self.build(self.fake_render)
            changed = own | {"flashes_per_second": expected}
            self.assertEqual(
                self.read_manifest(), [changed if p["id"] == own["id"] else p for p in before]
            )

    def test_exclude_reuses_the_committed_pack(self) -> None:
        self.owned = ["Spectrae - Mine"]
        self.build(self.fake_render)
        kept = self.read_manifest()
        kept = [p for p in kept if p["name"] != "Geiss - One"]
        list_file = self.root / "list.txt"
        list_file.write_text(
            "# pack\npack/cat/Geiss - One.milk\npack/cat/Two.milk\n", encoding="utf-8"
        )
        argv = ["--presets-zip", str(self.root / "presets.zip")]
        argv += ["--textures-zip", str(self.root / "none.zip")]
        argv += ["--out-dir", str(self.out_dir), "--list", str(list_file)]
        argv += ["--owned-dir", str(self.owned_dir)]
        with contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(PACK.main([*argv, "--exclude", "Geiss - One"]), 0)
        self.assertEqual(self.read_manifest(), kept)
        self.assertEqual(list_file.read_text(encoding="utf-8"), "# pack\npack/cat/Two.milk\n")
        self.assertEqual(
            {p.stem for p in (self.out_dir / "thumbnails").iterdir()},
            {*(Path(p["thumbnail"]).stem for p in kept), "spectrum_bars"},
        )

    def test_thumbnails_change_the_version_but_not_the_ids(self) -> None:
        first = self.build(self.fake_render)
        ids = [p["id"] for p in self.read_manifest()]
        self.assertEqual(self.build(self.fake_render)["version"], first["version"])
        other = self.build(lambda d: {k: v + b"!" for k, v in self.fake_render(d).items()})
        self.assertNotEqual(other["version"], first["version"])
        self.assertEqual([p["id"] for p in self.read_manifest()], ids)

    def test_a_removed_preset_loses_its_thumbnail(self) -> None:
        self.build(self.fake_render)
        self.names = ["Two"]
        self.build(self.fake_render)
        kept = {p.name for p in (self.out_dir / "thumbnails").iterdir()}
        self.assertEqual(
            kept, {Path(self.read_manifest()[0]["thumbnail"]).name, "spectrum_bars.jpg"}
        )

    def test_missing_or_oversized_thumbnails_fail_and_keep_the_old_pack(self) -> None:
        self.build(self.fake_render)
        before = (self.out_dir / "pack_version.txt").read_bytes()
        with self.assertRaisesRegex(RuntimeError, "no thumbnail rendered for: Geiss"):
            self.build(lambda d: {k: v for k, v in self.fake_render(d).items() if "Geiss" not in k})
        with self.assertRaisesRegex(RuntimeError, "no thumbnail rendered for: spectrum_bars"):
            self.build(
                lambda d: {k: v for k, v in self.fake_render(d).items() if k != "spectrum_bars"}
            )
        with self.assertRaisesRegex(RuntimeError, "thumbnails over"):
            self.build(lambda d: dict.fromkeys(self.fake_render(d), b"x" * (PACK.MAX_THUMBNAIL_BYTES + 1)))
        self.assertEqual((self.out_dir / "pack_version.txt").read_bytes(), before)


class CommittedPackTest(unittest.TestCase):
    """The pack in hosts/android/ as it ships."""

    def test_names_and_thumbnails(self) -> None:
        pack = REPO_ROOT / "hosts" / "android" / "app" / "src" / "main" / "assets" / "presets"
        presets = json.loads((pack / "manifest.json").read_text(encoding="utf-8"))["presets"]
        listed = (pack / "pack_files.txt").read_text(encoding="utf-8").splitlines()
        community = [p for p in presets if "license" not in p]
        self.assertEqual(len(community), len(PACK.read_preset_list(PACK.PRESET_LIST)))
        total = 0
        for p in presets:
            self.assertFalse(p["name"].endswith("..."), p["name"])
            self.assertIn("author", p)
            self.assertGreaterEqual(p["flashes_per_second"], 0, p["name"])
        thumbnails = [p["thumbnail"] for p in presets]
        thumbnails += [f"thumbnails/{stem}.jpg" for stem in PACK.BUILT_IN_THUMBNAILS]
        for thumbnail in thumbnails:
            self.assertIn(thumbnail, listed)
            data = (pack / thumbnail).read_bytes()
            self.assertEqual(jpeg_size(data), (400, 225), thumbnail)
            self.assertLessEqual(len(data), PACK.MAX_THUMBNAIL_BYTES)
            total += len(data)
        self.assertLessEqual(total, PACK.MAX_THUMBNAILS_TOTAL_BYTES)
        on_disk = [f"thumbnails/{p.name}" for p in (pack / "thumbnails").iterdir()]
        self.assertEqual(sorted(on_disk), sorted(thumbnails))
        version = (pack / "pack_version.txt").read_text(encoding="utf-8").strip()
        files = {rel: (pack / rel).read_bytes() for rel in listed}
        self.assertEqual(version, PACK.compute_pack_version(files))

    def test_flash_overrides_are_applied(self) -> None:
        pack = REPO_ROOT / "hosts" / "android" / "app" / "src" / "main" / "assets" / "presets"
        presets = json.loads((pack / "manifest.json").read_text(encoding="utf-8"))["presets"]
        flashes = {p["id"]: p["flashes_per_second"] for p in presets}
        for preset_id, least in PACK.MIN_FLASHES_PER_SECOND.items():
            # A missing id means the preset changed or left the pack: update or drop its override.
            self.assertIn(preset_id, flashes)
            self.assertGreaterEqual(flashes[preset_id], least)

    def test_every_own_preset_ships(self) -> None:
        pack = REPO_ROOT / "hosts" / "android" / "app" / "src" / "main" / "assets" / "presets"
        presets = json.loads((pack / "manifest.json").read_text(encoding="utf-8"))["presets"]
        own = {p["name"]: p for p in presets if p.get("license") == PACK.OWNED_LICENSE}
        titles = ("Event Horizon", "Lotus", "Northern Lake", "Silk Threads")
        self.assertEqual(set(own), {f"Spectrae - {title}" for title in titles})
        sources = PACK.read_owned(PACK.OWNED_DIR)
        self.assertEqual(set(sources), {f"{name}.milk" for name in own})
        for name, preset in own.items():
            self.assertEqual(preset["author"], "Spectrae")
            self.assertEqual((pack / preset["path"]).read_bytes(), sources[f"{name}.milk"], name)


def jpeg_size(data: bytes) -> tuple[int, int]:
    """Width and height from the baseline frame header."""
    at = 2
    while data[at + 1] != 0xC0:
        at += 2 + int.from_bytes(data[at + 2 : at + 4], "big")
    return (
        int.from_bytes(data[at + 7 : at + 9], "big"),
        int.from_bytes(data[at + 5 : at + 7], "big"),
    )


if __name__ == "__main__":
    unittest.main()
