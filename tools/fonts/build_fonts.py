#!/usr/bin/env python3
"""Generates the static Archivo subsets in assets/fonts/ from the upstream variable font.

stb_truetype reads neither variable fonts nor hinting, so this cuts one static, unhinted instance
per weight and width, and keeps only the characters and the kerning the UI needs. Run it after
changing a constant below and commit the result; the build only embeds the committed files:

    uv run --no-project --with fonttools==4.69.1 python tools/fonts/build_fonts.py

The upstream license (OFL-1.1) declares no Reserved Font Name, so the instances keep the name.
"""

from __future__ import annotations

import argparse
import hashlib
import io
import sys
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
OUT_DIR = REPO_ROOT / "assets" / "fonts"

FONTTOOLS_VERSION = "4.69.1"
UPSTREAM_COMMIT = "56384eb502e39b51e8f286b4655f1414241b9e93"
UPSTREAM_URL = f"https://raw.githubusercontent.com/google/fonts/{UPSTREAM_COMMIT}/ofl/archivo"
FONT_FILE = "Archivo%5Bwdth,wght%5D.ttf"
FONT_SHA256 = "0e094a7d3c7c4c25cf1310c4b30014f1dae9332220b1c2c88f4fa996f0b05053"
LICENSE_FILE = "OFL.txt"
LICENSE_SHA256 = "108b4e57c9c796d3d38d0428ca7ee39de47ad93187302718d9b2d8864b9b716b"

# File stem: (weight, width in percent, style name).
INSTANCES = {
    "Archivo-Regular": (400, 100, "Regular"),
    "Archivo-SemiBold": (600, 100, "SemiBold"),
    "Archivo-Bold": (700, 100, "Bold"),
    "Archivo-WideBold": (700, 115, "Wide Bold"),
}

UNICODE_RANGES = (
    (0x0020, 0x007E),  # Basic Latin
    (0x00A0, 0x00FF),  # Latin-1 Supplement
    (0x0100, 0x017F),  # Latin Extended-A
    (0x2010, 0x2015),  # Hyphens and dashes
    (0x2018, 0x201E),  # Quotation marks
    (0x2020, 0x2022),  # Daggers and bullet
    (0x2026, 0x2026),  # Ellipsis
    (0x2030, 0x2030),  # Per mille
    (0x2032, 0x2033),  # Primes
    (0x2039, 0x203A),  # Single angle quotation marks
    (0x2044, 0x2044),  # Fraction slash
    (0x20AC, 0x20AC),  # Euro
    (0x2122, 0x2122),  # Trade mark
    (0x2212, 0x2212),  # Minus
)


def fetch(name: str, sha256: str) -> bytes:
    with urllib.request.urlopen(f"{UPSTREAM_URL}/{name}", timeout=60) as response:
        data = response.read()
    digest = hashlib.sha256(data).hexdigest()
    if digest != sha256:
        raise RuntimeError(f"{name}: expected sha256 {sha256}, got {digest}")
    return data


def build_instance(source: bytes, weight: int, width: int, style: str) -> bytes:
    from fontTools import subset
    from fontTools.ttLib import TTFont
    from fontTools.varLib import instancer

    font = TTFont(io.BytesIO(source), recalcTimestamp=False)
    font = instancer.instantiateVariableFont(font, {"wght": weight, "wdth": width})

    options = subset.Options()
    options.hinting = False
    options.layout_features = ["kern"]
    options.notdef_outline = True  # The box drawn for a missing glyph.
    options.name_IDs = [0, 1, 2, 4, 5, 6, 7, 13, 14]
    options.drop_tables += ["DSIG", "GDEF", "GSUB", "STAT", "gasp"]
    subsetter = subset.Subsetter(options)
    subsetter.populate(
        unicodes=[code for first, last in UNICODE_RANGES for code in range(first, last + 1)]
    )
    subsetter.subset(font)

    postscript = f"Archivo-{style.replace(' ', '')}"
    for name_id, value in ((1, f"Archivo {style}"), (2, "Regular"), (4, f"Archivo {style}"), (6, postscript)):  # fmt: skip
        font["name"].setName(value, name_id, 3, 1, 0x409)
    font["OS/2"].usWeightClass = weight

    out = io.BytesIO()
    font.save(out)
    return out.getvalue()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out-dir", type=Path, default=OUT_DIR)
    args = parser.parse_args()
    try:
        import fontTools
    except ImportError:
        print(f"fonts: fail (needs fonttools=={FONTTOOLS_VERSION}, see --help)", file=sys.stderr)
        return 1
    if fontTools.version != FONTTOOLS_VERSION:
        print(f"fonts: fail (fonttools {fontTools.version}, want {FONTTOOLS_VERSION})", file=sys.stderr)
        return 1

    source = fetch(FONT_FILE, FONT_SHA256)
    args.out_dir.mkdir(parents=True, exist_ok=True)
    (args.out_dir / LICENSE_FILE).write_bytes(fetch(LICENSE_FILE, LICENSE_SHA256))
    total = 0
    for stem, (weight, width, style) in INSTANCES.items():
        data = build_instance(source, weight, width, style)
        (args.out_dir / f"{stem}.ttf").write_bytes(data)
        total += len(data)
    print(f"fonts: ok ({len(INSTANCES)} files, {total} bytes in {args.out_dir})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
