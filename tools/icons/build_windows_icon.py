#!/usr/bin/env python3
"""Generates hosts/desktop/resources/spectrae.ico from the existing project icon.

Uses the exact drawing from assets/icons/spectrae_foreground.svg over the Android launcher
background color from hosts/android/app/src/main/res/values/colors.xml, scaled to fill the same
proportion of the tile as the Android adaptive icon fills its 66 dp safe zone.

Rasterizes with the pinned nanosvg and stb_image_write headers already cached in
SPECTRAE_DEPS_CACHE (zero extra dependencies, zero network access after a build/configure):

    python3 tools/icons/build_windows_icon.py
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path
from xml.etree import ElementTree as ET

REPO_ROOT = Path(__file__).resolve().parents[2]
FOREGROUND_SVG = REPO_ROOT / "assets" / "icons" / "spectrae_foreground.svg"
COLORS_XML = REPO_ROOT / "hosts" / "android" / "app" / "src" / "main" / "res" / "values" / "colors.xml"
LAUNCHER_FG_XML = (
    REPO_ROOT / "hosts" / "android" / "app" / "src" / "main" / "res" / "drawable" / "ic_launcher_foreground.xml"
)
DEFAULT_OUT = REPO_ROOT / "hosts" / "desktop" / "resources" / "spectrae.ico"
SIZES = (16, 24, 32, 48, 64, 128, 256)
PNG_MIN_SIZE = 256
# 108/66 * 0.7585 matches the Android adaptive icon's scale inside its 66 dp visible safe zone.
ADAPTIVE_VIEWPORT_DP = 108.0
ADAPTIVE_SAFE_DP = 66.0
TILE_CORNER_RADIUS = 96  # Out of 512 (~18.75%), standard rounded-square desktop icon silhouette.

RASTERIZER_C = r"""
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define NANOSVG_IMPLEMENTATION
#include <nanosvg.h>
#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvgrast.h>
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

int main(int argc, char** argv) {
  if (argc != 5) {
    fprintf(stderr, "usage: rasterize <in.svg> <size> <out.rgba> <out.png>\n");
    return 2;
  }
  const int size = atoi(argv[2]);
  if (size <= 0 || size > 1024) {
    fprintf(stderr, "invalid size: %s\n", argv[2]);
    return 2;
  }
  NSVGimage* svg = nsvgParseFromFile(argv[1], "px", 96.0f);
  if (!svg || !(svg->width > 0.0f) || !(svg->height > 0.0f)) {
    fprintf(stderr, "failed to parse SVG: %s\n", argv[1]);
    return 1;
  }
  NSVGrasterizer* rast = nsvgCreateRasterizer();
  if (!rast) {
    nsvgDelete(svg);
    return 1;
  }
  const size_t stride = (size_t)size * 4u;
  uint8_t* rgba = (uint8_t*)calloc((size_t)size, stride);
  if (!rgba) {
    nsvgDeleteRasterizer(rast);
    nsvgDelete(svg);
    return 1;
  }
  const float scale = (float)size / (svg->width > svg->height ? svg->width : svg->height);
  nsvgRasterize(rast, svg, 0.0f, 0.0f, scale, rgba, size, size, (int)stride);

  FILE* raw = fopen(argv[3], "wb");
  if (!raw || fwrite(rgba, 1, (size_t)size * stride, raw) != (size_t)size * stride) {
    fprintf(stderr, "failed to write RGBA: %s\n", argv[3]);
    if (raw) fclose(raw);
    free(rgba);
    nsvgDeleteRasterizer(rast);
    nsvgDelete(svg);
    return 1;
  }
  fclose(raw);

  if (!stbi_write_png(argv[4], size, size, 4, rgba, (int)stride)) {
    fprintf(stderr, "failed to write PNG: %s\n", argv[4]);
    free(rgba);
    nsvgDeleteRasterizer(rast);
    nsvgDelete(svg);
    return 1;
  }
  free(rgba);
  nsvgDeleteRasterizer(rast);
  nsvgDelete(svg);
  return 0;
}
"""


def default_deps_cache() -> Path:
    env = os.environ.get("SPECTRAE_DEPS_CACHE")
    if env:
        return Path(env)
    if os.name == "nt" and os.environ.get("LOCALAPPDATA"):
        return Path(os.environ["LOCALAPPDATA"]) / "spectrae-deps"
    return Path.home() / ".cache" / "spectrae-deps"


def find_header_dir(cache: Path, glob_pattern: str, label: str) -> Path:
    matches = sorted(p.parent for p in cache.glob(glob_pattern) if p.is_file())
    if not matches:
        raise FileNotFoundError(
            f"cannot find {label} under {cache} (pattern: {glob_pattern}); "
            "run ./x build or set SPECTRAE_DEPS_CACHE"
        )
    return matches[-1]


def find_c_compiler() -> list[str]:
    for candidate in ("cc", "gcc", "clang"):
        if shutil.which(candidate):
            return [candidate]
    raise FileNotFoundError("no C compiler found (install gcc or clang)")


def read_background_color(colors_xml: Path) -> str:
    root = ET.parse(colors_xml).getroot()
    for elem in root.findall("color"):
        if elem.attrib.get("name") == "ic_launcher_background" and elem.text:
            color = elem.text.strip()
            if not re.fullmatch(r"#[0-9A-Fa-f]{6}", color):
                raise ValueError(f"unexpected ic_launcher_background color: {color!r}")
            return color
    raise ValueError(f"ic_launcher_background not found in {colors_xml}")


def read_foreground_scale(launcher_fg_xml: Path) -> float:
    text = launcher_fg_xml.read_text(encoding="utf-8")
    match = re.search(r'android:scaleX="([0-9.]+)"', text)
    if not match:
        raise ValueError(f"android:scaleX not found in {launcher_fg_xml}")
    return float(match.group(1)) * (ADAPTIVE_VIEWPORT_DP / ADAPTIVE_SAFE_DP)


def build_composite_svg(foreground_svg: Path, bg_color: str, scale: float) -> str:
    text = foreground_svg.read_text(encoding="utf-8")
    match = re.search(r"<svg[^>]*>(.*)</svg>", text, re.DOTALL)
    if not match:
        raise ValueError(f"cannot extract SVG body from {foreground_svg}")
    body = match.group(1).strip()
    return (
        '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 512 512" width="512" height="512">\n'
        f'  <rect x="0" y="0" width="512" height="512" rx="{TILE_CORNER_RADIUS}" '
        f'ry="{TILE_CORNER_RADIUS}" fill="{bg_color}"/>\n'
        f'  <g transform="translate(256 256) scale({scale:.4f}) translate(-256 -256)">\n'
        f"    {body}\n"
        "  </g>\n"
        "</svg>\n"
    )


def rgba_to_ico_dib(rgba: bytes, size: int) -> bytes:
    """Encodes straight-alpha RGBA pixels as a 32-bit BGRA ICO DIB with 1-bpp AND mask."""
    expected = size * size * 4
    if len(rgba) != expected:
        raise ValueError(f"expected {expected} RGBA bytes for {size}x{size}, got {len(rgba)}")

    xor_rows = bytearray(expected)
    mask_stride = ((size + 31) // 32) * 4
    and_mask = bytearray(mask_stride * size)

    for y in range(size):
        src_y = size - 1 - y  # DIB rows are bottom-up.
        src_row = src_y * size * 4
        dst_row = y * size * 4
        mask_row = y * mask_stride
        for x in range(size):
            si = src_row + x * 4
            di = dst_row + x * 4
            r, g, b, a = rgba[si : si + 4]
            xor_rows[di : di + 4] = bytes((b, g, r, a))
            if a == 0:
                and_mask[mask_row + (x >> 3)] |= 0x80 >> (x & 7)

    # BITMAPINFOHEADER (40 bytes): biHeight is doubled to include the AND mask.
    header = struct.pack(
        "<IIIHHIIIIII",
        40,
        size,
        size * 2,
        1,
        32,
        0,
        len(xor_rows),
        0,
        0,
        0,
        0,
    )
    return header + bytes(xor_rows) + bytes(and_mask)


def pack_ico(entries: list[tuple[int, bytes]]) -> bytes:
    """Packs (size, payload) frames into a Windows .ico container."""
    header = struct.pack("<HHH", 0, 1, len(entries))
    offset = 6 + 16 * len(entries)
    directory = bytearray()
    payloads = bytearray()
    for size, data in entries:
        dim = 0 if size >= 256 else size
        directory += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(data), offset)
        payloads += data
        offset += len(data)
    return header + bytes(directory) + bytes(payloads)


def compile_rasterizer(deps_cache: Path, out_exe: Path) -> None:
    nanosvg_dir = find_header_dir(deps_cache, "nanosvg-*/src/nanosvg.h", "nanosvg.h")
    stb_write_dir = find_header_dir(deps_cache, "stb_image_write-*/stb_image_write.h", "stb_image_write.h")
    src = out_exe.with_suffix(".c")
    src.write_text(RASTERIZER_C, encoding="utf-8")
    cmd = [
        *find_c_compiler(),
        "-O2",
        f"-I{nanosvg_dir}",
        f"-I{stb_write_dir}",
        str(src),
        "-lm",
        "-o",
        str(out_exe),
    ]
    subprocess.run(cmd, check=True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, default=DEFAULT_OUT)
    parser.add_argument("--deps-cache", type=Path, default=default_deps_cache())
    parser.add_argument("--preview-dir", type=Path, default=None, help="Optional directory for per-size PNGs")
    args = parser.parse_args()

    bg_color = read_background_color(COLORS_XML)
    scale = read_foreground_scale(LAUNCHER_FG_XML)
    svg_text = build_composite_svg(FOREGROUND_SVG, bg_color, scale)

    with tempfile.TemporaryDirectory() as tmp:
        tmp_dir = Path(tmp)
        svg_path = tmp_dir / "spectrae_app_icon.svg"
        svg_path.write_text(svg_text, encoding="utf-8")
        rast_exe = tmp_dir / "rasterize"
        compile_rasterizer(args.deps_cache, rast_exe)

        entries: list[tuple[int, bytes]] = []
        if args.preview_dir is not None:
            args.preview_dir.mkdir(parents=True, exist_ok=True)
        for size in SIZES:
            rgba_path = tmp_dir / f"icon_{size}.rgba"
            png_path = tmp_dir / f"icon_{size}.png"
            subprocess.run([str(rast_exe), str(svg_path), str(size), str(rgba_path), str(png_path)], check=True)
            if args.preview_dir is not None:
                shutil.copy2(png_path, args.preview_dir / f"icon_{size}.png")
            if size >= PNG_MIN_SIZE:
                entries.append((size, png_path.read_bytes()))
            else:
                entries.append((size, rgba_to_ico_dib(rgba_path.read_bytes(), size)))

    ico_bytes = pack_ico(entries)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(ico_bytes)
    print(f"icon: ok ({len(SIZES)} sizes, {len(ico_bytes)} bytes, bg={bg_color}, scale={scale:.4f}) -> {args.out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
