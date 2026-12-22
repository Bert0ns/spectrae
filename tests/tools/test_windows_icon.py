"""Tests for the committed Windows application icon."""

from __future__ import annotations

import struct
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
ICO_PATH = REPO_ROOT / "hosts" / "desktop" / "resources" / "spectrae.ico"
EXPECTED_SIZES = (16, 24, 32, 48, 64, 128, 256)


class WindowsIconTest(unittest.TestCase):
    def test_committed_ico_contains_expected_sizes(self) -> None:
        data = ICO_PATH.read_bytes()
        reserved, icon_type, count = struct.unpack_from("<HHH", data, 0)
        self.assertEqual((reserved, icon_type, count), (0, 1, len(EXPECTED_SIZES)))

        sizes: list[int] = []
        for i in range(count):
            w, h, _colors, _res, _planes, _bpp, size_bytes, offset = struct.unpack_from(
                "<BBBBHHII", data, 6 + i * 16
            )
            self.assertEqual(w, h)
            self.assertGreater(size_bytes, 0)
            self.assertLessEqual(offset + size_bytes, len(data))
            sizes.append(256 if w == 0 else w)

        self.assertEqual(tuple(sorted(sizes)), EXPECTED_SIZES)


if __name__ == "__main__":
    unittest.main()
