#!/usr/bin/env python3
"""Builds a reproducible curated MilkDrop preset pack from a triage manifest.

Reads a schema-v1 manifest produced by `./x triage`, selects verified `tv-safe`
presets from `assets/presets.zip`, bundles any textures they sample from
`assets/textures.zip`, and emits a self-contained pack directory:

  <out>/
    manifest.json      PresetManifestRepository v1 manifest (tv-safe only)
    pack_files.txt     Sorted relative paths of every file to extract
    pack_version.txt   Deterministic content-hash version stamp (v1-<sha256[:16]>)
    presets/*.milk     Selected .milk files with portable ASCII filenames
    textures/*         Textures referenced by the selected presets (if any)
    thumbnails/*.jpg   One 400x225 picture per preset, rendered by spectrae_thumbnails, plus
                     spectrum_bars.jpg for the visual that the app draws itself

Rebuild the committed pack with:

  ./x build && ./x triage --limit 300 --seed 38 --flashes && python3 tools/pack/build_pack.py
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import unicodedata
import zipfile
from collections.abc import Callable
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "tools"))

from xlib import build, procutil  # noqa: E402

MAX_THUMBNAIL_BYTES = 40 * 1024
MAX_THUMBNAILS_TOTAL_BYTES = 1536 * 1024

# Visuals the app draws itself. They have no preset file, but their picture ships with the pack.
BUILT_IN_THUMBNAILS = ("spectrum_bars",)

# Renders PACK_DIR/presets/*.milk and BUILT_IN_THUMBNAILS; returns the JPEG bytes by file stem.
ThumbnailRenderer = Callable[[Path], dict[str, bytes]]

# The printable part of UNICODE_RANGES in tools/fonts/build_fonts.py.
FONT_RANGES = (
    (0x20, 0x7E),
    (0xA1, 0x17F),
    (0x2010, 0x2015),
    (0x2018, 0x201E),
    (0x2020, 0x2022),
    (0x2026, 0x2026),
    (0x2030, 0x2030),
    (0x2032, 0x2033),
    (0x2039, 0x203A),
    (0x2044, 0x2044),
    (0x20AC, 0x20AC),
    (0x2122, 0x2122),
    (0x2212, 0x2212),
)

SAMPLER_RE = re.compile(r"\bsampler_(?:(?:fw|fc|pw|pc)_)?([a-z0-9_]+)\b", re.IGNORECASE)
BUILTIN_SAMPLERS = {
    "main",
    "blur1",
    "blur2",
    "blur3",
    "noise_lq",
    "noise_lq_lite",
    "noise_mq",
    "noise_hq",
    "noisevol_lq",
    "noisevol_hq",
    "rand00",
    "rand01",
    "rand02",
    "rand03",
}
RAND_SAMPLERS = {"rand00", "rand01", "rand02", "rand03"}


def sanitize_filename(stem: str, max_len: int = 64) -> str:
    """Produces a portable ASCII filename stem for Android assets and filesystems."""
    cleaned = re.sub(r"[^A-Za-z0-9._-]+", "_", stem).strip("._-")
    if not cleaned:
        cleaned = "preset"
    return cleaned[:max_len].rstrip("._-") or "preset"


def stable_preset_stem(name: str, content: bytes, max_name_len: int = 55) -> str:
    """Deterministic, position-independent stem derived from preset name and content hash."""
    base = sanitize_filename(name, max_len=max_name_len)
    digest = hashlib.sha256(content).hexdigest()[:8]
    return f"{base}_{digest}"


def clean_display_name(name: str) -> str:
    """The full title: control characters dropped, letters the UI font lacks and runs of spaces
    collapsed to one space."""
    kept: list[str] = []
    for ch in unicodedata.normalize("NFC", name):
        if unicodedata.category(ch) in ("Cc", "Cf") and not ch.isspace():
            continue
        kept.append(ch if any(lo <= ord(ch) <= hi for lo, hi in FONT_RANGES) else " ")
    return re.sub(r" +", " ", "".join(kept)).strip() or "Untitled Preset"


def preset_author(display_name: str) -> str:
    """The part before the first " - ", or "" when the name does not credit anyone."""
    author, separator, _title = display_name.removeprefix("$$$ ").partition(" - ")
    return author.replace("_", " ").strip() if separator else ""


def extract_sampler_references(milk_text: str) -> tuple[set[str], bool]:
    """Returns (custom_texture_stems_lower, uses_random_texture)."""
    custom: set[str] = set()
    uses_rand = False
    for match in SAMPLER_RE.finditer(milk_text):
        token = match.group(1).lower()
        if token in RAND_SAMPLERS:
            uses_rand = True
        elif token not in BUILTIN_SAMPLERS:
            custom.add(token)
    return custom, uses_rand


def is_transition_preset(rel_path: str) -> bool:
    parts = [p.strip().lower() for p in rel_path.replace("\\", "/").split("/")]
    return any(p.startswith("!") or "transition" in p for p in parts[:-1])


def preset_bucket(rel_path: str) -> str:
    """Coarse category/author bucket to keep the starter pack visually diverse."""
    parts = rel_path.replace("\\", "/").split("/")
    if len(parts) >= 3:
        return f"{parts[1]}/{parts[2]}".lower()
    if len(parts) == 2:
        return parts[0].lower()
    stem = Path(rel_path).stem
    return stem.split("-", 1)[0].strip().lower()


def select_curated_presets(
    manifest: dict[str, Any],
    available_milk_paths: set[str],
    *,
    count: int = 32,
    min_luminance: float = 0.05,
    max_luminance: float = 0.85,
    min_motion: float = 0.005,
    max_per_bucket: int = 3,
) -> list[dict[str, Any]]:
    """Deterministically picks up to `count` verified tv-safe presets."""
    candidates: list[dict[str, Any]] = []
    for entry in manifest.get("presets", []):
        if entry.get("tier") != "tv-safe":
            continue
        if entry.get("reason"):
            continue
        rel_path = str(entry.get("path", "")).replace("\\", "/")
        if not rel_path or rel_path not in available_milk_paths:
            continue
        if is_transition_preset(rel_path):
            continue
        lum = float(entry.get("mean_luminance", 0.0))
        motion = float(entry.get("avg_motion", 0.0))
        if not (min_luminance <= lum <= max_luminance) or motion < min_motion:
            continue
        candidates.append(entry)

    # Prefer responsive motion with well-balanced brightness and low-to-moderate complexity.
    def rank_key(entry: dict[str, Any]) -> tuple[float, int, str]:
        motion = float(entry.get("avg_motion", 0.0))
        lum = float(entry.get("mean_luminance", 0.0))
        complexity = int(entry.get("complexity_score", 0))
        lum_penalty = abs(lum - 0.28)
        score = motion * 4.0 - lum_penalty * 0.15 - complexity * 0.0005
        return (-score, complexity, str(entry.get("path", "")))

    candidates.sort(key=rank_key)

    selected: list[dict[str, Any]] = []
    bucket_counts: dict[str, int] = {}
    overflow: list[dict[str, Any]] = []
    for entry in candidates:
        if len(selected) >= count:
            break
        bucket = preset_bucket(str(entry["path"]))
        if bucket_counts.get(bucket, 0) < max_per_bucket:
            bucket_counts[bucket] = bucket_counts.get(bucket, 0) + 1
            selected.append(entry)
        else:
            overflow.append(entry)

    for entry in overflow:
        if len(selected) >= count:
            break
        selected.append(entry)

    selected.sort(key=lambda e: str(e.get("path", "")))
    return selected


def compute_pack_version(files: dict[str, bytes]) -> str:
    """Deterministic content hash covering every relative file path and payload."""
    hasher = hashlib.sha256()
    for rel_path in sorted(files):
        hasher.update(rel_path.encode("utf-8"))
        hasher.update(b"\0")
        hasher.update(files[rel_path])
        hasher.update(b"\0")
    return f"v1-{hasher.hexdigest()[:16]}"


def thumbnail_renderer(binary: Path) -> ThumbnailRenderer:
    """Renders with the spectrae_thumbnails binary on llvmpipe, passing its warnings through."""

    def render(pack_dir: Path) -> dict[str, bytes]:
        with tempfile.TemporaryDirectory() as tmp:
            proc = subprocess.run(
                [*procutil.throttle_prefix(), str(binary), str(pack_dir), tmp],
                env=procutil.headless_gl_env(),
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                encoding="utf-8",
                errors="replace",
                check=False,
            )
            if proc.returncode != 0:
                raise RuntimeError(f"{binary.name} failed (rc={proc.returncode}):\n{proc.stdout}")
            for line in proc.stdout.splitlines():
                if line.startswith("warning:"):
                    print(line)
            return {path.stem: path.read_bytes() for path in Path(tmp).glob("*.jpg")}

    return render


def render_pack_thumbnails(
    pack_files: dict[str, bytes], render: ThumbnailRenderer
) -> dict[str, bytes]:
    """Renders the pack's own presets and textures, so every picture shows what ships."""
    with tempfile.TemporaryDirectory() as tmp:
        write_files(Path(tmp), pack_files)
        rendered = render(Path(tmp))
    stems = [Path(rel).stem for rel in sorted(pack_files) if rel.startswith("presets/")]
    stems.extend(BUILT_IN_THUMBNAILS)
    missing = [stem for stem in stems if not rendered.get(stem)]
    if missing:
        raise RuntimeError(f"no thumbnail rendered for: {', '.join(missing)}")
    thumbnails = {f"thumbnails/{stem}.jpg": rendered[stem] for stem in stems}
    too_big = [rel for rel, data in thumbnails.items() if len(data) > MAX_THUMBNAIL_BYTES]
    if too_big:
        raise RuntimeError(f"thumbnails over {MAX_THUMBNAIL_BYTES} bytes: {', '.join(too_big)}")
    total = sum(len(data) for data in thumbnails.values())
    if total > MAX_THUMBNAILS_TOTAL_BYTES:
        raise RuntimeError(f"thumbnails take {total} bytes, over {MAX_THUMBNAILS_TOTAL_BYTES}")
    return thumbnails


def write_files(root: Path, files: dict[str, bytes]) -> None:
    for rel_path, data in sorted(files.items()):
        dest = root / rel_path
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_bytes(data)


def build_pack(
    manifest_path: Path,
    presets_zip: Path,
    textures_zip: Path | None,
    out_dir: Path,
    *,
    count: int = 32,
    min_luminance: float = 0.05,
    max_luminance: float = 0.85,
    min_motion: float = 0.005,
    render_thumbnails: ThumbnailRenderer | None = None,
) -> dict[str, Any]:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("version") != 1:
        raise ValueError(f"unsupported manifest version: {manifest.get('version')!r}")

    with zipfile.ZipFile(presets_zip) as pz:
        available_milk = {
            info.filename.replace("\\", "/")
            for info in pz.infolist()
            if not info.is_dir() and info.filename.lower().endswith(".milk")
        }
        selected = select_curated_presets(
            manifest,
            available_milk,
            count=count,
            min_luminance=min_luminance,
            max_luminance=max_luminance,
            min_motion=min_motion,
        )
        if not selected:
            raise RuntimeError("no eligible tv-safe presets found in triage manifest")

        pack_files: dict[str, bytes] = {}
        manifest_presets: list[dict[str, Any]] = []
        referenced_textures: set[str] = set()
        uses_rand_texture = False

        for entry in selected:
            src_path = str(entry["path"]).replace("\\", "/")
            raw_bytes = pz.read(src_path)
            text = raw_bytes.decode("latin-1", errors="replace")
            custom_tex, uses_rand = extract_sampler_references(text)
            referenced_textures.update(custom_tex)
            uses_rand_texture = uses_rand_texture or uses_rand

            orig_name = str(entry.get("name") or Path(src_path).stem)
            file_stem = stable_preset_stem(orig_name, raw_bytes)
            rel_preset_path = f"presets/{file_stem}.milk"
            if rel_preset_path in pack_files:
                file_stem = stable_preset_stem(
                    orig_name, src_path.encode("utf-8") + b"\0" + raw_bytes
                )
                rel_preset_path = f"presets/{file_stem}.milk"
            pack_files[rel_preset_path] = raw_bytes
            display_name = clean_display_name(orig_name)
            item = {
                "id": f"presets/{file_stem}",
                "name": display_name,
                "author": preset_author(display_name),
                "path": rel_preset_path,
                "tier": "tv-safe",
                "complexity_score": int(entry.get("complexity_score", 0)),
                "mean_luminance": round(float(entry.get("mean_luminance", 0.0)), 6),
                "avg_motion": round(float(entry.get("avg_motion", 0.0)), 6),
                "reason": "",
            }
            if entry.get("flashes_per_second") is not None:
                item["flashes_per_second"] = int(entry["flashes_per_second"])
            manifest_presets.append(item)
        manifest_presets.sort(key=lambda item: item["id"])

    bundled_textures: list[str] = []
    if textures_zip is not None and textures_zip.is_file() and (
        referenced_textures or uses_rand_texture
    ):
        with zipfile.ZipFile(textures_zip) as tz:
            tex_entries = [info for info in tz.infolist() if not info.is_dir()]
            by_stem: dict[str, zipfile.ZipInfo] = {}
            for info in sorted(tex_entries, key=lambda i: i.filename):
                stem = Path(info.filename).stem.lower()
                by_stem.setdefault(stem, info)

            chosen: dict[str, zipfile.ZipInfo] = {}
            for stem in sorted(referenced_textures):
                if stem in by_stem:
                    chosen[by_stem[stem].filename] = by_stem[stem]
            if uses_rand_texture and not chosen:
                # Provide two small deterministic textures so sampler_rand* never samples empty.
                smallest = sorted(tex_entries, key=lambda i: (i.file_size, i.filename))[:2]
                for info in smallest:
                    chosen[info.filename] = info

            for filename in sorted(chosen):
                info = chosen[filename]
                base = Path(info.filename).name
                rel_tex_path = f"textures/{base}"
                pack_files[rel_tex_path] = tz.read(info.filename)
                bundled_textures.append(rel_tex_path)

    thumbnails: dict[str, bytes] = {}
    if render_thumbnails is not None:
        thumbnails = render_pack_thumbnails(pack_files, render_thumbnails)
        pack_files.update(thumbnails)
        for item in manifest_presets:
            item["thumbnail"] = f"thumbnails/{Path(item['path']).stem}.jpg"

    pack_manifest = {
        "version": 1,
        "generated_by": "spectrae_pack",
        "counts": {
            "tv_safe": len(manifest_presets),
            "desktop_only": 0,
            "blocked": 0,
        },
        "presets": manifest_presets,
    }
    pack_files["manifest.json"] = (json.dumps(pack_manifest, indent=2) + "\n").encode("utf-8")

    version = compute_pack_version(pack_files)
    file_list_bytes = ("\n".join(sorted(pack_files)) + "\n").encode("utf-8")
    version_bytes = (version + "\n").encode("utf-8")

    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    write_files(out_dir, pack_files)
    (out_dir / "pack_files.txt").write_bytes(file_list_bytes)
    (out_dir / "pack_version.txt").write_bytes(version_bytes)

    total_bytes = sum(len(data) for data in pack_files.values()) + len(file_list_bytes) + len(
        version_bytes
    )
    return {
        "version": version,
        "preset_count": len(manifest_presets),
        "texture_count": len(bundled_textures),
        "thumbnail_count": len(thumbnails),
        "unmeasured_flashes": sum("flashes_per_second" not in p for p in manifest_presets),
        "total_bytes": total_bytes,
        "out_dir": str(out_dir),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Build curated Android MilkDrop preset pack from triage manifest"
    )
    parser.add_argument(
        "--manifest",
        type=Path,
        default=REPO_ROOT / "out" / "triage" / "manifest.json",
        help="Input triage manifest.json (default: out/triage/manifest.json)",
    )
    parser.add_argument(
        "--presets-zip",
        type=Path,
        default=REPO_ROOT / "assets" / "presets.zip",
        help="Source presets archive (default: assets/presets.zip)",
    )
    parser.add_argument(
        "--textures-zip",
        type=Path,
        default=REPO_ROOT / "assets" / "textures.zip",
        help="Source textures archive (default: assets/textures.zip)",
    )
    parser.add_argument(
        "--out-dir",
        type=Path,
        default=REPO_ROOT / "hosts" / "android" / "app" / "src" / "main" / "assets" / "presets",
        help="Destination pack directory",
    )
    parser.add_argument("--count", type=int, default=32, help="Number of tv-safe presets to bundle")
    parser.add_argument(
        "--thumbnails-bin",
        type=Path,
        help="spectrae_thumbnails binary (default: the one `./x build` makes)",
    )
    args = parser.parse_args(argv)

    thumbnails_bin = args.thumbnails_bin
    if thumbnails_bin is None:
        build_dir, config = build.load_preset_info(build.default_preset())
        thumbnails_bin = build.find_tool_binary(build_dir, config, "spectrae_thumbnails")
    if thumbnails_bin is None or not thumbnails_bin.is_file():
        parser.error("spectrae_thumbnails not found; run ./x build (Linux, with libprojectM)")

    summary = build_pack(
        args.manifest,
        args.presets_zip,
        args.textures_zip if args.textures_zip.is_file() else None,
        args.out_dir,
        count=args.count,
        render_thumbnails=thumbnail_renderer(thumbnails_bin.resolve()),
    )
    if summary["unmeasured_flashes"]:
        print(
            f"warning: {summary['unmeasured_flashes']} presets have no flashes_per_second, so the "
            "app treats them as flashing; run ./x triage with --flashes"
        )
    print(
        f"pack: ok ({summary['preset_count']} presets, {summary['texture_count']} textures, "
        f"{summary['thumbnail_count']} thumbnails, "
        f"{summary['total_bytes'] / 1024:.1f} KiB, version={summary['version']})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
