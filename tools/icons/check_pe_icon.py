#!/usr/bin/env python3
"""Verifies that a Windows PE executable embeds the expected RT_GROUP_ICON resource."""

from __future__ import annotations

import argparse
import struct
import sys
from pathlib import Path

RT_ICON = 3
RT_GROUP_ICON = 14
EXPECTED_GROUP_ID = 1
EXPECTED_SIZES = (16, 24, 32, 48, 64, 128, 256)
DATA_DIRECTORY_RESOURCE_INDEX = 2


def _read_u16(data: bytes, offset: int) -> int:
    if offset < 0 or offset + 2 > len(data):
        raise ValueError(f"truncated PE at offset {offset:#x}")
    return struct.unpack_from("<H", data, offset)[0]


def _read_u32(data: bytes, offset: int) -> int:
    if offset < 0 or offset + 4 > len(data):
        raise ValueError(f"truncated PE at offset {offset:#x}")
    return struct.unpack_from("<I", data, offset)[0]


def _parse_resource_table(data: bytes) -> tuple[int, list[tuple[int, int, int]]]:
    if len(data) < 0x40 or data[:2] != b"MZ":
        raise ValueError("not a PE executable (missing MZ signature)")
    pe_offset = _read_u32(data, 0x3C)
    if pe_offset + 24 > len(data) or data[pe_offset : pe_offset + 4] != b"PE\x00\x00":
        raise ValueError("not a PE executable (missing PE signature)")

    coff_offset = pe_offset + 4
    num_sections = _read_u16(data, coff_offset + 2)
    opt_header_size = _read_u16(data, coff_offset + 16)
    opt_offset = coff_offset + 20
    if opt_header_size < 0x60 or opt_offset + opt_header_size > len(data):
        raise ValueError("invalid PE optional header")

    magic = _read_u16(data, opt_offset)
    if magic == 0x10B:  # PE32
        num_rva_offset = opt_offset + 92
        data_dir_offset = opt_offset + 96
    elif magic == 0x20B:  # PE32+
        num_rva_offset = opt_offset + 108
        data_dir_offset = opt_offset + 112
    else:
        raise ValueError(f"unsupported PE optional header magic {magic:#x}")

    num_rva = _read_u32(data, num_rva_offset)
    if num_rva <= DATA_DIRECTORY_RESOURCE_INDEX:
        raise ValueError("PE has no resource data directory")
    res_dir_rva = _read_u32(data, data_dir_offset + DATA_DIRECTORY_RESOURCE_INDEX * 8)
    res_dir_size = _read_u32(data, data_dir_offset + DATA_DIRECTORY_RESOURCE_INDEX * 8 + 4)
    if res_dir_rva == 0 or res_dir_size == 0:
        raise ValueError("PE has an empty resource section")

    sections: list[tuple[int, int, int]] = []
    sec_offset = opt_offset + opt_header_size
    for i in range(num_sections):
        entry = sec_offset + i * 40
        virtual_size = _read_u32(data, entry + 8)
        virtual_addr = _read_u32(data, entry + 12)
        raw_size = _read_u32(data, entry + 16)
        raw_ptr = _read_u32(data, entry + 20)
        span = max(virtual_size, raw_size)
        sections.append((virtual_addr, span, raw_ptr))
    return res_dir_rva, sections


def _rva_to_offset(rva: int, sections: list[tuple[int, int, int]]) -> int:
    for virtual_addr, span, raw_ptr in sections:
        if virtual_addr <= rva < virtual_addr + span:
            return raw_ptr + (rva - virtual_addr)
    raise ValueError(f"RVA {rva:#x} does not map to any PE section")


def _iter_dir_entries(data: bytes, rsrc_base: int, dir_rel: int) -> list[tuple[int | str, bool, int]]:
    offset = rsrc_base + dir_rel
    named_count = _read_u16(data, offset + 12)
    id_count = _read_u16(data, offset + 14)
    entries: list[tuple[int | str, bool, int]] = []
    pos = offset + 16
    for idx in range(named_count + id_count):
        name_or_id = _read_u32(data, pos + idx * 8)
        target = _read_u32(data, pos + idx * 8 + 4)
        is_dir = bool(target & 0x80000000)
        rel = target & 0x7FFFFFFF
        if name_or_id & 0x80000000:
            str_off = rsrc_base + (name_or_id & 0x7FFFFFFF)
            length = _read_u16(data, str_off)
            key: int | str = data[str_off + 2 : str_off + 2 + length * 2].decode("utf-16-le", errors="replace")
        else:
            key = name_or_id
        entries.append((key, is_dir, rel))
    return entries


def _resource_payload(data: bytes, rsrc_base: int, sections: list[tuple[int, int, int]], data_rel: int) -> bytes:
    entry = rsrc_base + data_rel
    data_rva = _read_u32(data, entry)
    data_size = _read_u32(data, entry + 4)
    payload_off = _rva_to_offset(data_rva, sections)
    if payload_off + data_size > len(data):
        raise ValueError(f"resource payload out of bounds at {payload_off:#x} (size {data_size})")
    return data[payload_off : payload_off + data_size]


def inspect_pe_icons(data: bytes) -> dict[int, list[tuple[int, int]]]:
    """Returns {group_id: [(size_px, rt_icon_id), ...]} for every valid RT_GROUP_ICON in a PE."""
    res_dir_rva, sections = _parse_resource_table(data)
    rsrc_base = _rva_to_offset(res_dir_rva, sections)

    icon_ids: set[int] = set()
    group_entries: dict[int, bytes] = {}
    for res_type, is_dir, type_rel in _iter_dir_entries(data, rsrc_base, 0):
        if not is_dir or res_type not in (RT_ICON, RT_GROUP_ICON):
            continue
        for res_id, id_is_dir, id_rel in _iter_dir_entries(data, rsrc_base, type_rel):
            if not id_is_dir or not isinstance(res_id, int):
                continue
            langs = _iter_dir_entries(data, rsrc_base, id_rel)
            if not langs:
                continue
            _lang, lang_is_dir, lang_rel = langs[0]
            if lang_is_dir:
                continue
            if res_type == RT_ICON:
                payload = _resource_payload(data, rsrc_base, sections, lang_rel)
                if payload:
                    icon_ids.add(res_id)
            else:
                group_entries[res_id] = _resource_payload(data, rsrc_base, sections, lang_rel)

    result: dict[int, list[tuple[int, int]]] = {}
    for group_id, payload in group_entries.items():
        if len(payload) < 6:
            raise ValueError(f"RT_GROUP_ICON {group_id} header truncated")
        reserved, icon_type, count = struct.unpack_from("<HHH", payload, 0)
        if reserved != 0 or icon_type != 1:
            raise ValueError(f"RT_GROUP_ICON {group_id} has invalid header ({reserved}, {icon_type})")
        if len(payload) < 6 + count * 14:
            raise ValueError(f"RT_GROUP_ICON {group_id} entries truncated")
        frames: list[tuple[int, int]] = []
        for idx in range(count):
            width, height, _colors, _res, _planes, _bpp, _bytes, icon_id = struct.unpack_from(
                "<BBBBHHIH", payload, 6 + idx * 14
            )
            w = 256 if width == 0 else width
            h = 256 if height == 0 else height
            if w != h:
                raise ValueError(f"RT_GROUP_ICON {group_id} frame {idx} is non-square ({w}x{h})")
            if icon_id not in icon_ids:
                raise ValueError(f"RT_GROUP_ICON {group_id} references missing RT_ICON {icon_id}")
            frames.append((w, icon_id))
        result[group_id] = frames
    return result


def verify_pe_icon(
    exe_path: Path,
    *,
    group_id: int = EXPECTED_GROUP_ID,
    expected_sizes: tuple[int, ...] = EXPECTED_SIZES,
) -> list[int]:
    data = exe_path.read_bytes()
    groups = inspect_pe_icons(data)
    if group_id not in groups:
        found = sorted(groups)
        raise ValueError(f"{exe_path} is missing RT_GROUP_ICON {group_id} (found: {found})")
    sizes = sorted(size for size, _icon_id in groups[group_id])
    missing = sorted(set(expected_sizes) - set(sizes))
    if missing:
        raise ValueError(f"{exe_path} RT_GROUP_ICON {group_id} missing sizes {missing} (found: {sizes})")
    return sizes


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("exe", type=Path, help="Path to the built Windows executable")
    args = parser.parse_args()
    try:
        sizes = verify_pe_icon(args.exe)
    except (OSError, ValueError) as exc:
        print(f"icon-check: fail ({exc})", file=sys.stderr)
        return 1
    print(f"icon-check: ok (RT_GROUP_ICON {EXPECTED_GROUP_ID}, sizes={sizes}) {args.exe}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
