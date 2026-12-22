"""Tests for the Windows application icon and PE resource check."""

from __future__ import annotations

import importlib.util
import struct
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
ICO_PATH = REPO_ROOT / "hosts" / "desktop" / "resources" / "spectrae.ico"
RC_PATH = REPO_ROOT / "hosts" / "desktop" / "resources" / "spectrae.rc"
EXPECTED_SIZES = (16, 24, 32, 48, 64, 128, 256)
PNG_SIGNATURE = b"\x89PNG\r\n\x1a\n"


def _load_module(name: str, rel_path: str):
    path = REPO_ROOT / rel_path
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


CHECK_PE = _load_module("spectrae_check_pe_icon", "tools/icons/check_pe_icon.py")
BUILD_ICON = _load_module("spectrae_build_windows_icon", "tools/icons/build_windows_icon.py")


def _build_synthetic_pe32plus(sizes: tuple[int, ...], *, group_id: int = 1, drop_icon: bool = False) -> bytes:
    """Builds a minimal PE32+ executable with a .rsrc section containing RT_GROUP_ICON + RT_ICON."""
    rsrc_rva = 0x1000
    raw_ptr = 0x200

    # Layout inside .rsrc:
    #   root dir (16 + 2*8 = 32)
    #   RT_ICON type dir (16 + N*8)
    #   RT_GROUP_ICON type dir (16 + 1*8 = 24)
    #   N lang dirs for RT_ICON (16 + 8 = 24 each)
    #   1 lang dir for RT_GROUP_ICON (24)
    #   N data entries for RT_ICON (16 each)
    #   1 data entry for RT_GROUP_ICON (16)
    #   N icon payloads (4 bytes each)
    #   1 GRPICONDIR payload (6 + N*14)
    n = len(sizes)
    root_off = 0
    icon_type_off = root_off + 32
    group_type_off = icon_type_off + 16 + n * 8
    icon_lang_base = group_type_off + 24
    group_lang_off = icon_lang_base + n * 24
    icon_data_base = group_lang_off + 24
    group_data_off = icon_data_base + n * 16
    payload_base = group_data_off + 16
    icon_payload_off = payload_base
    group_payload_off = icon_payload_off + n * 4

    rsrc = bytearray()

    def dir_header(id_count: int) -> bytes:
        return struct.pack("<IIHHHH", 0, 0, 0, 0, 0, id_count)

    # Root directory (RT_ICON=3, RT_GROUP_ICON=14)
    rsrc += dir_header(2)
    rsrc += struct.pack("<II", 3, 0x80000000 | icon_type_off)
    rsrc += struct.pack("<II", 14, 0x80000000 | group_type_off)

    # RT_ICON type directory
    rsrc += dir_header(n)
    for i in range(n):
        rsrc += struct.pack("<II", i + 1, 0x80000000 | (icon_lang_base + i * 24))

    # RT_GROUP_ICON type directory
    rsrc += dir_header(1)
    rsrc += struct.pack("<II", group_id, 0x80000000 | group_lang_off)

    # Language directories
    for i in range(n):
        rsrc += dir_header(1)
        rsrc += struct.pack("<II", 0x0409, icon_data_base + i * 16)
    rsrc += dir_header(1)
    rsrc += struct.pack("<II", 0x0409, group_data_off)

    # Data entries
    for i in range(n):
        size_bytes = 0 if (drop_icon and i == 0) else 4
        rsrc += struct.pack("<IIII", rsrc_rva + icon_payload_off + i * 4, size_bytes, 0, 0)
    group_bytes = bytearray(struct.pack("<HHH", 0, 1, n))
    for i, s in enumerate(sizes):
        dim = 0 if s >= 256 else s
        group_bytes += struct.pack("<BBBBHHIH", dim, dim, 0, 0, 1, 32, 4, i + 1)
    rsrc += struct.pack("<IIII", rsrc_rva + group_payload_off, len(group_bytes), 0, 0)

    # Payloads
    for _ in range(n):
        rsrc += b"\x00\x00\x01\x00"
    rsrc += group_bytes

    # Minimal DOS + PE32+ headers.
    pe_off = 0x80
    dos = bytearray(pe_off)
    dos[0:2] = b"MZ"
    struct.pack_into("<I", dos, 0x3C, pe_off)

    opt_size = 0xF0
    coff = struct.pack("<HHIIIHH", 0x8664, 1, 0, 0, 0, opt_size, 0x22)
    opt = bytearray(opt_size)
    struct.pack_into("<H", opt, 0, 0x20B)  # PE32+
    struct.pack_into("<I", opt, 108, 16)  # NumberOfRvaAndSizes
    struct.pack_into("<II", opt, 112 + 2 * 8, rsrc_rva, len(rsrc))  # Resource directory

    section = struct.pack("<8sIIIIIIHHI", b".rsrc\x00\x00\x00", len(rsrc), rsrc_rva, len(rsrc), raw_ptr, 0, 0, 0, 0, 0x40000040)

    image = bytearray(raw_ptr)
    image[0 : len(dos)] = dos
    pos = pe_off
    image[pos : pos + 4] = b"PE\x00\x00"
    pos += 4
    image[pos : pos + len(coff)] = coff
    pos += len(coff)
    image[pos : pos + len(opt)] = opt
    pos += len(opt)
    image[pos : pos + len(section)] = section
    image += rsrc
    return bytes(image)


class WindowsIconTest(unittest.TestCase):
    def test_committed_ico_contains_all_expected_sizes(self) -> None:
        data = ICO_PATH.read_bytes()
        reserved, icon_type, count = struct.unpack_from("<HHH", data, 0)
        self.assertEqual((reserved, icon_type, count), (0, 1, len(EXPECTED_SIZES)))

        sizes: list[int] = []
        for i in range(count):
            w, h, _colors, _res, planes, bpp, size_bytes, offset = struct.unpack_from(
                "<BBBBHHII", data, 6 + i * 16
            )
            self.assertEqual((w, h, planes, bpp), (h, w, 1, 32))
            self.assertGreater(offset + size_bytes, offset)
            self.assertLessEqual(offset + size_bytes, len(data))
            dim = 256 if w == 0 else w
            sizes.append(dim)
            payload = data[offset : offset + size_bytes]
            if dim == 256:
                self.assertTrue(payload.startswith(PNG_SIGNATURE))
                pw, ph = struct.unpack_from(">II", payload, 16)
                self.assertEqual((pw, ph), (256, 256))
            else:
                bi_size, bi_w, bi_h, bi_planes, bi_bpp, bi_comp = struct.unpack_from("<IiiHHI", payload, 0)
                self.assertEqual((bi_size, bi_w, bi_h, bi_planes, bi_bpp, bi_comp), (40, dim, dim * 2, 1, 32, 0))
                # Verify a background pixel uses the Android launcher color (#110F15).
                bg_row = dim - 1 - max(1, dim // 8)
                bg_col = max(1, dim // 8)
                b, g, r, a = payload[40 + (bg_row * dim + bg_col) * 4 : 40 + (bg_row * dim + bg_col) * 4 + 4]
                self.assertEqual((r, g, b, a), (0x11, 0x0F, 0x15, 255))

        self.assertEqual(tuple(sorted(sizes)), EXPECTED_SIZES)

    def test_rc_references_committed_ico_as_id_1(self) -> None:
        text = RC_PATH.read_text(encoding="utf-8")
        self.assertIn('1 ICON "spectrae.ico"', text)

    def test_builder_reads_android_launcher_background(self) -> None:
        self.assertEqual(BUILD_ICON.read_background_color(BUILD_ICON.COLORS_XML).upper(), "#110F15")

    def test_check_pe_icon_accepts_complete_group(self) -> None:
        pe = _build_synthetic_pe32plus(EXPECTED_SIZES)
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "ok.exe"
            path.write_bytes(pe)
            self.assertEqual(CHECK_PE.verify_pe_icon(path), list(EXPECTED_SIZES))

    def test_check_pe_icon_rejects_missing_size_or_icon(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            missing_size = Path(tmp) / "missing_size.exe"
            missing_size.write_bytes(_build_synthetic_pe32plus(EXPECTED_SIZES[:-1]))
            with self.assertRaisesRegex(ValueError, "missing sizes"):
                CHECK_PE.verify_pe_icon(missing_size)

            wrong_id = Path(tmp) / "wrong_id.exe"
            wrong_id.write_bytes(_build_synthetic_pe32plus(EXPECTED_SIZES, group_id=2))
            with self.assertRaisesRegex(ValueError, "missing RT_GROUP_ICON 1"):
                CHECK_PE.verify_pe_icon(wrong_id)

            dangling = Path(tmp) / "dangling.exe"
            dangling.write_bytes(_build_synthetic_pe32plus(EXPECTED_SIZES, drop_icon=True))
            with self.assertRaisesRegex(ValueError, "missing RT_ICON"):
                CHECK_PE.verify_pe_icon(dangling)


if __name__ == "__main__":
    unittest.main()
