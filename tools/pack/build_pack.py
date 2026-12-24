#!/usr/bin/env python3
"""Builds a reproducible curated MilkDrop preset pack from a triage manifest.

Takes the community presets named in tools/pack/preset_list.txt from `assets/presets.zip` and every
one of Spectrae's own in `assets/visuals/`, triages them with `spectrae_triage --flashes` (or reads a
`./x triage` manifest given by --manifest), requires each one to be `tv-safe`, bundles any textures
they sample from `assets/textures.zip`, and emits a self-contained pack directory:

  <out>/
    manifest.json      PresetManifestRepository v1 manifest (tv-safe only)
    pack_files.txt     Sorted relative paths of every file to extract
    pack_version.txt   Deterministic content-hash version stamp (v1-<sha256[:16]>)
    presets/*.milk     Selected .milk files with portable ASCII filenames
    textures/*         Textures referenced by the selected presets (if any)
    thumbnails/*.jpg   One 400x225 picture per preset, rendered by spectrae_thumbnails, plus
                     spectrum_bars.jpg for the visual that the app draws itself

Rebuild the committed pack from scratch with:

  ./x build && python3 tools/pack/build_pack.py

To add a community preset, add it to preset_list.txt and run that; to add one of our own, put it in
assets/visuals/. To exclude a community preset (ADR-0007), run:

  python3 tools/pack/build_pack.py --exclude "<preset name>"

That drops it from preset_list.txt and reuses the measurements and pictures of the committed pack,
so it needs no build. Both commands also rewrite the APK's NOTICE.txt.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unicodedata
import zipfile
from collections.abc import Callable
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
from typing import Any

REPO_ROOT = Path(__file__).resolve().parents[2]
PRESET_LIST = Path(__file__).resolve().parent / "preset_list.txt"
# Presets written for Spectrae, all bundled. The pack manifest marks them with OWNED_LICENSE.
OWNED_DIR = REPO_ROOT / "assets" / "visuals"
sys.path.insert(0, str(REPO_ROOT / "tools"))
sys.path.insert(0, str(Path(__file__).resolve().parent))

import build_notice  # noqa: E402
from build_notice import OWNED_LICENSE  # noqa: E402
from xlib import build, procutil  # noqa: E402

# The same limit as kMaxBytes in tools/triage/thumbnails_main.cpp.
MAX_THUMBNAIL_BYTES = 24 * 1024
# JPEGs do not compress further, so this is what the pictures may add to the APK.
MAX_THUMBNAILS_TOTAL_BYTES = 8 * 1024 * 1024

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


# Names without " - " that still name their author. Add one only if the name or the file says who.
NAMED_AUTHORS = {
    "3Dragons&rovastar-mineexploded": "3Dragons & Rovastar",
    "Aderrasi-spirits": "Aderrasi",
    "Bmelgren&unchained(spacetimeblipknot)": "Bmelgren & Unchained",
    "EVET + Flexi -Hue Burster": "EVET + Flexi",
    "EoS+Phat Cool Bug v2 + (Krash's beat detection)": "EoS+Phat",
    "EoS+Phat Cool Bug_arm_Weird_Conjoined_Update_b": "EoS+Phat",
    "EoS+Phat Fractical_dancer_v2d": "EoS+Phat",
    "EoS+Phat last of it's kind_Just_for_when_computers_are_faster_v2": "EoS+Phat",
    "EoS+Phat trail_of_darkness": "EoS+Phat",
    "EoS_Phat technicolor E breather B": "EoS+Phat",
    "Idiot24-7-gohtsthirdeye": "Idiot24-7",
    "Mig_010": "Mig",
    "Mig_082_version2": "Mig",
    "Mig_Oscilloscope003_v2": "Mig",
    "Mig_Oscilloscope008": "Mig",
    "Phat+fiShbRaiN_Mandala_Bare_No_Border_mix": "Phat+fiShbRaiN",
    "Phat_Rovastar_EoS square_faces_v2": "Phat+Rovastar+EoS",
    "Phat_TanSpiral": "Phat",
    "Phat_Zylot_EoS square_faces_v2_alt_colours": "Phat+Zylot+EoS",
    "Rovastar-naturalfrequency --- Isosceles edit": "Rovastar",
    "Shifter-yak(yetanotherkaleidoscope)01": "Shifter",
    "Unchained-liquardoblitz [shifter's esc shader] --- Isosceles edit2": "Unchained",
    "phat_CloseIncouneters_update EoS tweak nz+": "phat + EoS",
    "pyrotica-warpcircle [finishing touches] --- Isosceles edit": "pyrotica",
}


# Flash counts, by preset id, for presets whose flashes triage undercounts. Triage plays one random
# seed at 60 fps; list a preset here when another seed or frame rate gave more, with the highest
# count seen. This only ever raises the measured value.
MIN_FLASHES_PER_SECOND = {
    # Triage counts 1, `./x framerate` counted 4 at 120 fps, and it varies a lot between seeds.
    "presets/EVET_Esotic_Krash_-_Rolly_Poly_6f5e40d5": 4,
}


def preset_author(display_name: str) -> str:
    """The part before the first " - ", else the one in NAMED_AUTHORS, else ""."""
    author, separator, _title = display_name.removeprefix("$$$ ").partition(" - ")
    if not separator:
        return NAMED_AUTHORS.get(display_name, "")
    return author.replace("_", " ").strip()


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


def read_preset_list(path: Path) -> list[str]:
    """Archive paths, one per line; blank lines and lines starting with # are skipped."""
    lines = path.read_text(encoding="utf-8").splitlines()
    return [line for line in lines if line.strip() and not line.startswith("#")]


def read_archive(presets_zip: Path, listed: list[str]) -> dict[str, bytes]:
    """The listed presets by archive path, without those that the archive lacks."""
    with zipfile.ZipFile(presets_zip) as pz:
        names = set(pz.namelist())
        return {path: pz.read(path) for path in listed if path in names}


def read_owned(owned_dir: Path) -> dict[str, bytes]:
    """Spectrae's own presets by file name, which is also their path in the triage manifest."""
    return {path.name: path.read_bytes() for path in sorted(owned_dir.glob("*.milk"))}


def remove_from_list(path: Path, kept: list[str]) -> None:
    """Drops the presets that are not in `kept`, leaving comments and order alone."""
    lines = path.read_text(encoding="utf-8").splitlines()
    dropped = set(read_preset_list(path)) - set(kept)
    text = "".join(f"{line}\n" for line in lines if line not in dropped)
    path.write_text(text, encoding="utf-8", newline="\n")


def select_listed_presets(
    manifest: dict[str, Any], listed: list[str], available_milk_paths: set[str]
) -> list[dict[str, Any]]:
    """The triage entries of the listed presets. Every one must exist and be tv-safe."""
    by_path = {str(e.get("path", "")): e for e in manifest.get("presets", [])}
    problems = []
    for path in listed:
        entry = by_path.get(path)
        if path not in available_milk_paths:
            problems.append(f"not in the archive: {path}")
        elif entry is None:
            problems.append(f"not triaged: {path}")
        elif entry.get("tier") != "tv-safe" or entry.get("reason"):
            problems.append(f"not tv-safe ({entry.get('tier')} {entry.get('reason')}): {path}")
    if len(set(listed)) != len(listed):
        problems.append("a preset is listed twice")
    if problems or not listed:
        raise RuntimeError("; ".join(problems) or "the preset list is empty")
    return [by_path[path] for path in sorted(listed)]


def exclude_presets(listed: list[str], names: list[str]) -> list[str]:
    """`listed` without the named presets. A name is an archive path, a file name without ".milk",
    or the name the app shows."""
    kept = listed
    for name in names:
        rest = [
            path
            for path in kept
            if name not in (path, Path(path).stem, clean_display_name(Path(path).stem))
        ]
        if len(rest) == len(kept):
            raise RuntimeError(f"not in the preset list: {name}")
        kept = rest
    return kept


def committed_measurements(pack_dir: Path, sources: dict[str, bytes]) -> dict[str, Any]:
    """A triage manifest of `sources`, read back from the pack in `pack_dir`."""
    manifest = json.loads((pack_dir / "manifest.json").read_text(encoding="utf-8"))
    by_id = {entry["id"]: entry for entry in manifest["presets"]}
    entries = []
    for path, content in sources.items():
        name = Path(path).stem
        entry = by_id.get(f"presets/{stable_preset_stem(name, content)}")
        if entry is None:
            raise RuntimeError(f"not in the committed pack, rebuild without --exclude: {path}")
        entries.append(entry | {"name": name, "path": path})
    return {"version": 1, "presets": entries}


def committed_thumbnails(pack_dir: Path) -> ThumbnailRenderer:
    """The pictures of the pack in `pack_dir`, in place of rendering them again."""

    def render(_selected: Path) -> dict[str, bytes]:
        return {path.stem: path.read_bytes() for path in (pack_dir / "thumbnails").glob("*.jpg")}

    return render


def compute_pack_version(files: dict[str, bytes]) -> str:
    """Deterministic content hash covering every relative file path and payload."""
    hasher = hashlib.sha256()
    for rel_path in sorted(files):
        hasher.update(rel_path.encode("utf-8"))
        hasher.update(b"\0")
        hasher.update(files[rel_path])
        hasher.update(b"\0")
    return f"v1-{hasher.hexdigest()[:16]}"


def split_work(files: dict[str, bytes], jobs: int) -> list[dict[str, bytes]]:
    """Up to `jobs` parts of `files`. Every preset is rendered alone, so parts change no result."""
    names = sorted(files)
    return [{name: files[name] for name in names[i::jobs]} for i in range(min(jobs, len(names)))]


def triage_presets(
    binary: Path, sources: dict[str, bytes], textures_zip: Path | None, out: Path, jobs: int = 1
) -> None:
    """Writes the triage manifest of `sources` alone, with flash measurement, to `out`."""
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(jobs) as pool:
        parts = split_work(sources, jobs)
        manifests = [Path(tmp) / f"{i}.json" for i in range(len(parts))]
        # list() re-raises what a part raised.
        list(pool.map(lambda job: triage_part(binary, job[0], textures_zip, job[1]),
                      zip(parts, manifests, strict=True)))
        presets = [
            entry
            for path in manifests
            for entry in json.loads(path.read_text(encoding="utf-8"))["presets"]
        ]
    out.write_text(json.dumps({"version": 1, "presets": presets}), encoding="utf-8")


def triage_part(
    binary: Path, sources: dict[str, bytes], textures_zip: Path | None, out: Path
) -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        write_files(root / "presets", sources)
        command = [*procutil.throttle_prefix(), str(binary), "--flashes", "--out", str(out)]
        command += ["--presets-dir", str(root / "presets")]
        if textures_zip is not None:
            with zipfile.ZipFile(textures_zip) as tz:
                tz.extractall(root / "textures")
            command += ["--textures-dir", str(root / "textures")]
        proc = subprocess.run(
            command,
            env=procutil.headless_gl_env(),
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
    if proc.returncode != 0:
        raise RuntimeError(f"{binary.name} failed (rc={proc.returncode}):\n{proc.stdout}")


def thumbnail_renderer(binary: Path, jobs: int = 1) -> ThumbnailRenderer:
    """Renders with the spectrae_thumbnails binary on llvmpipe, passing its warnings through."""

    def render(pack_dir: Path) -> dict[str, bytes]:
        presets = {path.name: path.read_bytes() for path in (pack_dir / "presets").iterdir()}
        with ThreadPoolExecutor(jobs) as pool:
            parts = pool.map(lambda part: render_part(pack_dir, part), split_work(presets, jobs))
            return {stem: jpeg for part in parts for stem, jpeg in part.items()}

    def render_part(pack_dir: Path, presets: dict[str, bytes]) -> dict[str, bytes]:
        with tempfile.TemporaryDirectory() as tmp, tempfile.TemporaryDirectory() as part_dir:
            write_files(Path(part_dir) / "presets", presets)
            if (pack_dir / "textures").is_dir():
                shutil.copytree(pack_dir / "textures", Path(part_dir) / "textures")
            proc = subprocess.run(
                [*procutil.throttle_prefix(), str(binary), part_dir, tmp],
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
    listed: list[str],
    owned_dir: Path | None = None,
    render_thumbnails: ThumbnailRenderer | None = None,
) -> dict[str, Any]:
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    if manifest.get("version") != 1:
        raise ValueError(f"unsupported manifest version: {manifest.get('version')!r}")

    owned = read_owned(owned_dir) if owned_dir else {}
    sources = read_archive(presets_zip, listed) | owned
    selected = select_listed_presets(manifest, [*listed, *owned], set(sources))

    pack_files: dict[str, bytes] = {}
    manifest_presets: list[dict[str, Any]] = []
    referenced_textures: set[str] = set()
    uses_rand_texture = False

    for entry in selected:
        src_path = str(entry["path"]).replace("\\", "/")
        raw_bytes = sources[src_path]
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
        if src_path in owned:
            item["license"] = OWNED_LICENSE
        if entry.get("flashes_per_second") is not None:
            item["flashes_per_second"] = max(
                int(entry["flashes_per_second"]), MIN_FLASHES_PER_SECOND.get(item["id"], 0)
            )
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
        help="Triage manifest.json that covers the list (default: triage the listed presets now)",
    )
    parser.add_argument(
        "--presets-zip",
        type=Path,
        default=REPO_ROOT / "assets" / "presets.zip",
        help="Source presets archive (default: assets/presets.zip)",
    )
    parser.add_argument(
        "--owned-dir",
        type=Path,
        default=OWNED_DIR,
        help="Spectrae's own presets, all bundled (default: assets/visuals)",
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
    parser.add_argument(
        "--list",
        type=Path,
        default=PRESET_LIST,
        help="Preset paths in the archive to bundle (default: tools/pack/preset_list.txt)",
    )
    parser.add_argument(
        "--thumbnails-bin",
        type=Path,
        help="spectrae_thumbnails binary (default: the one `./x build` makes)",
    )
    parser.add_argument(
        "--exclude",
        action="append",
        metavar="NAME",
        help="Drop a preset from the list and rebuild from the committed pack (repeatable)",
    )
    parser.add_argument(
        "--jobs",
        type=int,
        default=max(1, (os.cpu_count() or 2) // 2),
        help="Presets to measure and render at the same time (default: half the CPU cores)",
    )
    args = parser.parse_args(argv)
    if args.jobs < 1:
        parser.error("--jobs must be at least 1")

    def find_tool(name: str, given: Path | None = None) -> Path:
        build_dir, config = build.load_preset_info(build.default_preset())
        binary = given or build.find_tool_binary(build_dir, config, name)
        if binary is None or not binary.is_file():
            parser.error(f"{name} not found; run ./x build (Linux, with libprojectM)")
        return binary.resolve()

    if args.exclude and args.manifest:
        parser.error("--exclude reads the committed pack, not --manifest")
    textures_zip = args.textures_zip if args.textures_zip.is_file() else None
    listed = read_preset_list(args.list)

    if args.exclude:
        try:
            listed = exclude_presets(listed, args.exclude)
        except RuntimeError as exc:
            parser.error(str(exc))
        render = committed_thumbnails(args.out_dir)
    else:
        binary = find_tool("spectrae_thumbnails", args.thumbnails_bin)
        render = thumbnail_renderer(binary, args.jobs)

    with tempfile.TemporaryDirectory() as tmp:
        manifest_path = args.manifest
        if args.exclude:
            manifest_path = Path(tmp) / "manifest.json"
            sources = read_archive(args.presets_zip, listed) | read_owned(args.owned_dir)
            committed = committed_measurements(args.out_dir, sources)
            manifest_path.write_text(json.dumps(committed), encoding="utf-8")
        elif manifest_path is None:
            manifest_path = Path(tmp) / "manifest.json"
            sources = read_archive(args.presets_zip, listed) | read_owned(args.owned_dir)
            print(f"triaging {len(sources)} presets with flash measurement...", flush=True)
            binary = find_tool("spectrae_triage")
            triage_presets(binary, sources, textures_zip, manifest_path, args.jobs)
        summary = build_pack(
            manifest_path,
            args.presets_zip,
            textures_zip,
            args.out_dir,
            listed=listed,
            owned_dir=args.owned_dir,
            render_thumbnails=render,
        )
    if args.exclude:
        remove_from_list(args.list, listed)
    if args.out_dir.resolve() == build_notice.PACK_DIR:
        build_notice.main()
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
