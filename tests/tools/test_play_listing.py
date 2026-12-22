"""Tests for the Google Play listing in docs/play/."""

from __future__ import annotations

import json
import re
import struct
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PLAY = ROOT / "docs/play"
GRAPHICS = PLAY / "graphics"


def image_info(path: Path) -> tuple[str, int, int, int]:
    """Format, width, height, and channel count of a PNG (8-bit RGB or RGBA) or a JPEG."""
    data = path.read_bytes()
    if data.startswith(b"\x89PNG\r\n\x1a\n"):
        width, height, depth, color = struct.unpack(">IIBB", data[16:26])
        assert depth == 8 and color in (2, 6), f"not 24 or 32-bit: {path}"
        return "png", width, height, 3 if color == 2 else 4
    assert data.startswith(b"\xff\xd8"), f"neither PNG nor JPEG: {path}"
    offset = 2
    while offset < len(data):
        marker, length = struct.unpack(">xBH", data[offset : offset + 4])
        if marker in (0xC0, 0xC1, 0xC2):
            height, width, channels = struct.unpack(">HHB", data[offset + 5 : offset + 10])
            return "jpeg", width, height, channels
        offset += 2 + length
    raise AssertionError(f"no frame header: {path}")


def listing(name: str) -> str:
    return (PLAY / "listing/en-US" / f"{name}.txt").read_text(encoding="utf-8").rstrip("\n")


class PlayListingTest(unittest.TestCase):
    def test_texts_fit_their_limits(self) -> None:
        for name, limit in (("title", 30), ("short-description", 80), ("full-description", 4000)):
            with self.subTest(name=name):
                text = listing(name)
                self.assertGreater(len(text), 0)
                self.assertLessEqual(len(text), limit)
        for name in ("title", "short-description"):
            self.assertNotIn("\n", listing(name))

    def test_description_counts_the_bundled_presets(self) -> None:
        manifest = ROOT / "hosts/android/app/src/main/assets/presets/manifest.json"
        presets = json.loads(manifest.read_text(encoding="utf-8"))["presets"]
        own = sum("license" in preset for preset in presets)
        self.assertIn(
            f" {len(presets)} MilkDrop (.milk) visuals, {len(presets) - own} made by the community "
            f"and {own} by Spectrae",
            listing("full-description"),
        )

    def test_icon(self) -> None:
        icon = GRAPHICS / "icon.png"
        self.assertEqual(image_info(icon), ("png", 512, 512, 4))
        self.assertLessEqual(icon.stat().st_size, 1024 * 1024)

    def test_feature_graphic_has_no_alpha(self) -> None:
        self.assertEqual(image_info(GRAPHICS / "feature-graphic.jpg"), ("jpeg", 1024, 500, 3))

    def test_phone_screenshots(self) -> None:
        shots = sorted(GRAPHICS.glob("phone-*"))
        self.assertTrue(2 <= len(shots) <= 8, f"Play takes 2 to 8, not {len(shots)}")
        for shot in shots:
            with self.subTest(shot=shot.name):
                _, width, height, channels = image_info(shot)
                self.assertEqual(channels, 3)
                # 16:9 or 9:16 from 1080 px up also qualifies for Play's large formats.
                self.assertIn((width, height), ((1080, 1920), (1920, 1080)))
                self.assertLessEqual(shot.stat().st_size, 8 * 1024 * 1024)

    def test_no_email_address(self) -> None:
        # The public contact address is entered in Play Console only.
        for path in PLAY.rglob("*"):
            if path.suffix in (".md", ".txt"):
                with self.subTest(path=path.name):
                    text = path.read_text(encoding="utf-8")
                    self.assertNotRegex(text, re.compile(r"[\w.+-]+@[\w-]+\.\w+"))


if __name__ == "__main__":
    unittest.main()
