"""Unit tests for tools/pack/build_pack.py."""

from __future__ import annotations

import importlib.util
import json
import tempfile
import unittest
import zipfile
from pathlib import Path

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

            first = PACK.build_pack(manifest_path, presets_zip, textures_zip, out_dir, count=10)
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
            ids_before = {p["name"]: p["id"] for p in out_manifest["presets"]}
            for p in out_manifest["presets"]:
                self.assertTrue((out_dir / p["path"]).is_file())
                # IDs must never carry positional numeric prefixes like "presets/01_...".
                self.assertNotRegex(p["id"], r"^presets/\d+_")

            # Re-running with a stale file removes it and yields the exact same version hash.
            (out_dir / "stale.txt").write_text("stale", encoding="utf-8")
            second = PACK.build_pack(manifest_path, presets_zip, textures_zip, out_dir, count=10)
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
            PACK.build_pack(manifest_path, presets_zip, textures_zip, out_dir, count=10)
            updated_manifest = json.loads((out_dir / "manifest.json").read_text(encoding="utf-8"))
            ids_after = {p["name"]: p["id"] for p in updated_manifest["presets"]}
            for name, preset_id in ids_before.items():
                self.assertEqual(ids_after[name], preset_id)


if __name__ == "__main__":
    unittest.main()
