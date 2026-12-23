#!/usr/bin/env python3
"""Generates the third-party NOTICE.txt shipped with each release package.

The APK copy (hosts/android/app/src/main/assets/licenses/NOTICE.txt) is committed; run this script
after changing a bundled component or the preset pack. `./x release package` generates the desktop
copies. License texts in tools/pack/licenses/ are verbatim upstream copies.
"""

from __future__ import annotations

import json
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
LICENSE_DIR = Path(__file__).resolve().parent / "licenses"
ASSETS_DIR = REPO_ROOT / "hosts" / "android" / "app" / "src" / "main" / "assets"
PACK_DIR = ASSETS_DIR / "presets"
FONT_LICENSE = REPO_ROOT / "assets" / "fonts" / "OFL.txt"
ANDROID_NOTICE = ASSETS_DIR / "licenses" / "NOTICE.txt"

PROJECTM_VERSION = "4.1.8"
SDL3_VERSION = "3.2.30"
GLEW_VERSION = "2.2.0"
STB_TRUETYPE_VERSION = "1.28"
STB_IMAGE_VERSION = "2.32"
STB_IMAGE_WRITE_VERSION = "1.18"
MINIZ_VERSION = "3.0.2"
NANOSVG_COMMIT = "239e102"
PLATFORMS = ("linux", "windows", "android")

# The `license` that build_pack.py gives Spectrae's own presets in the pack manifest. A community
# preset has no such field.
OWNED_LICENSE = "AGPL-3.0-only"


def _text(name: str) -> str:
    return (LICENSE_DIR / name).read_text(encoding="utf-8").rstrip("\n")


def _mit(*copyright_lines: str) -> str:
    return "\n".join(["The MIT License (MIT)", "", *copyright_lines, "", _text("mit-permission.txt")])


def _section(title: str, *blocks: str) -> str:
    return "\n\n".join([f"{title}\n{'-' * len(title)}", *blocks])


def _projectm_sections(platform_name: str) -> list[str]:
    library = {
        "linux": "lib/libprojectM-4.so.4",
        "windows": "projectM-4.dll",
        "android": "lib/arm64-v8a/libprojectM-4.so",
    }[platform_name]
    licenses = "assets/licenses" if platform_name == "android" else "licenses"
    sections = [
        _section(
            f"libprojectM v{PROJECTM_VERSION} (LGPL-2.1)",
            f"""Shipped as a separate shared library: {library}
You may replace it with your own build of a compatible libprojectM.
Full license text: {licenses}/LGPL-2.1.txt
Copyright (C) projectM contributors.
Upstream source: https://github.com/projectM-visualizer/projectm (tag v{PROJECTM_VERSION})
Spectrae modifies it with third_party/patches/projectm-v4.1.8-deterministic-fbo.patch.
The exact patched source is published with each release as
spectrae-<version>-libprojectm-source.tar.gz at
https://github.com/Bert0ns/spectrae/releases""",
        ),
        _section(
            "MilkDrop 2 FFT code, part of libprojectM (BSD-3-Clause)",
            _text("bsd3-nullsoft.txt"),
        ),
        _section(
            "projectm-eval, part of libprojectM (MIT)",
            _mit("Copyright (c) 2023 The projectM Team"),
        ),
        _section(
            "hlslparser, part of libprojectM (MIT)",
            _mit("Copyright (c) 2013-2014 Unknown Worlds Entertainment, Inc."),
        ),
        _section(
            "GLM 0.9.9.0, part of libprojectM (MIT)",
            _mit("Copyright (c) 2005 - G-Truc Creation"),
        ),
        _section(
            "SOIL2 and stb_image, part of libprojectM",
            """SOIL2 and stb_image are in the public domain. SOIL2 by Jonathan Dummer and
Martin Lucas Golini; stb_image by Sean Barrett.
SOIL2's etc1_utils is Copyright 2009 Google Inc., licensed under the Apache License,
Version 2.0 (full text below).""",
        ),
    ]
    if platform_name == "windows":
        sections.append(
            _section(
                f"GLEW {GLEW_VERSION}, linked into projectM-4.dll (BSD-3-Clause and MIT)",
                "Upstream source: https://github.com/nigels-com/glew",
                _text("glew.txt"),
            )
        )
    return sections


def _sdl_sections(platform_name: str) -> list[str]:
    linking = (
        "Shipped as a separate shared library: lib/arm64-v8a/libSDL3.so"
        if platform_name == "android"
        else "Statically linked into spectrae_desktop."
    )
    return [
        _section(
            f"SDL3 v{SDL3_VERSION} (zlib)",
            f"{linking}\n"
            f"Upstream source: https://github.com/libsdl-org/SDL (tag release-{SDL3_VERSION})",
            _text("zlib-sdl3.txt"),
        ),
        _section("yuv2rgb, part of SDL3 (BSD-3-Clause)", _text("bsd3-yuv2rgb.txt")),
        _section("HIDAPI, part of SDL3 (BSD-3-Clause)", _text("bsd3-hidapi.txt")),
    ]


def _ui_sections() -> list[str]:
    return [
        _section(
            "Archivo fonts (OFL-1.1)",
            """Compiled into the Spectrae program as static subsets of the Archivo variable font, made by
tools/fonts/build_fonts.py in the Spectrae source.
Upstream source: https://github.com/Omnibus-Type/Archivo""",
            FONT_LICENSE.read_text(encoding="utf-8").strip(),
        ),
        _section(
            f"stb_truetype {STB_TRUETYPE_VERSION}, stb_image {STB_IMAGE_VERSION}, and stb_image_write {STB_IMAGE_WRITE_VERSION} (public domain or MIT)",
            "By Sean Barrett / RAD Game Tools, used as public domain. https://github.com/nothings/stb",
        ),
        _section(
            f"miniz {MINIZ_VERSION} (MIT)",
            f"""Compiled into the Spectrae program for preset ZIP import and export.
Upstream source: https://github.com/richgel999/miniz (tag {MINIZ_VERSION})""",
            _mit(
                "Copyright 2013-2014 RAD Game Tools and Valve Software",
                "Copyright 2010-2014 Rich Geldreich and Tenacious Software LLC",
            ),
        ),
        _section(
            "nanosvg (zlib)",
            f"""Compiled into the Spectrae program.
Upstream source: https://github.com/memononen/nanosvg (commit {NANOSVG_COMMIT})""",
            _text("zlib-nanosvg.txt"),
        ),
    ]


def _preset_credits(presets: list[dict]) -> list[str]:
    """One list item per preset, sorted by author, the uncredited ones last."""
    credits = []
    for preset in presets:
        name = preset["name"].removeprefix("$$$ ")
        _prefix, separator, rest = name.partition(" - ")
        credits.append((preset["author"] or "unknown", rest if separator else name))
    credits.sort(key=lambda c: (c[0] == "unknown", c[0].casefold(), c[1].casefold()))
    return [f"- {author}: {title}" for author, title in credits]


def _own_preset_section(platform_name: str, presets: list[dict]) -> str:
    root = "assets/presets/" if platform_name == "android" else "presets/"
    return _section(
        "Spectrae's own MilkDrop presets",
        f"""{len(presets)} of the MilkDrop (.milk) presets in {root} were written for Spectrae. They are
part of it and under the same license, AGPL-3.0-only:""",
        "\n".join(_preset_credits(presets)),
    )


def _community_preset_section(platform_name: str, pack_dir: Path, presets: list[dict]) -> str:
    textures = sorted(p.name for p in (pack_dir / "textures").glob("*") if p.is_file())
    root = "assets/presets/" if platform_name == "android" else "presets/"
    return _section(
        "Community MilkDrop presets and textures",
        f"""{len(presets)} MilkDrop (.milk) presets and {len(textures)} texture files
({', '.join(textures)}) in {root}, made by the community and taken from the
projectM collections presets-cream-of-the-crop and presets-milkdrop-texture-pack:
https://github.com/projectM-visualizer""",
        """No license is confirmed for these presets and textures. Spectrae's AGPL-3.0-only license
does not cover them, and their authors may hold the copyright. Spectrae includes them on the
assumption that presets shared freely for two decades are in the public domain.""",
        """If you made one of them and want it removed, name it in a message:
https://bert0ns.github.io/spectrae/contact/
or in a public issue:
https://github.com/Bert0ns/spectrae/issues""",
        """Preset credits, as author: title, taken from the preset names ("unknown" if the name
credits nobody). The authors of the textures are unknown.""",
        "\n".join(_preset_credits(presets)),
    )


def build_notice(platform_name: str, *, with_projectm: bool = True, pack_dir: Path = PACK_DIR) -> str:
    """The NOTICE text for one package; `with_projectm` is False when no libprojectM ships."""
    if platform_name not in PLATFORMS:
        raise ValueError(f"unknown platform: {platform_name}")
    licenses = "assets/licenses" if platform_name == "android" else "licenses"
    presets = json.loads((pack_dir / "manifest.json").read_text(encoding="utf-8"))["presets"]
    owned = [preset for preset in presets if preset.get("license") == OWNED_LICENSE]
    community = [preset for preset in presets if preset not in owned]
    sections = [
        f"""Spectrae
========

Copyright (C) 2026 Davide Bertoni
License: GNU Affero General Public License, Version 3 only (AGPL-3.0-only)
Full license text: {licenses}/{'AGPL-3.0.txt' if platform_name == 'android' else 'LICENSE'}
Source: https://github.com/Bert0ns/spectrae (release tags match release versions)"""
    ]
    if owned:
        sections.append(_own_preset_section(platform_name, owned))
    sections.append(
        """Third-party software notices
============================"""
    )
    if with_projectm:
        sections += _projectm_sections(platform_name)
    sections += _sdl_sections(platform_name)
    sections += _ui_sections()
    if platform_name == "windows":
        sections.append(
            _section(
                "miniaudio 0.11.21 (public domain or MIT-0)",
                "Copyright 2023 David Reid. https://github.com/mackron/miniaudio",
            )
        )
        sections.append(
            _section(
                "Microsoft Visual C++ runtime",
                """msvcp140*.dll, vcruntime140*.dll, concrt140.dll, and vccorlib140.dll are unmodified
Microsoft redistributable files, Copyright (C) Microsoft Corporation, shipped under the
Visual Studio license terms. They are system libraries, not part of Spectrae.""",
            )
        )
    if platform_name == "android":
        sections.append(
            _section(
                "Kotlin standard library (Apache-2.0)",
                "Copyright JetBrains s.r.o. and Kotlin contributors. Full license text below.",
            )
        )
    sections.append(_community_preset_section(platform_name, pack_dir, community))
    if with_projectm or platform_name == "android":
        sections.append(_section("Apache License, Version 2.0", _text("apache-2.0.txt")))
    return "\n\n\n".join(sections) + "\n"


def main() -> int:
    ANDROID_NOTICE.write_text(build_notice("android"), encoding="utf-8", newline="\n")
    print(f"notice: ok ({ANDROID_NOTICE.relative_to(REPO_ROOT)})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
