"""`./x lint-deps`: module include and CMake link boundaries."""

from __future__ import annotations

import argparse
import os
import re
from pathlib import Path
from typing import Any

from xlib import common

# Allowed internal module dependencies (enforced by `./x lint-deps`).
ALLOWED_DEPS: dict[str, set[str]] = {
    "core": set(),
    "ports": {"core"},
    "app": {"core", "ports"},
    "adapters": {"core", "ports"},
    "ui": {"core", "ports"},
    "shell": {"core", "ports", "app", "adapters", "ui"},
    "tools": {"core", "ports", "app", "adapters", "ui"},
    "hosts": {"core", "ports", "app", "adapters", "ui", "shell"},
}
# The only adapters `shell/` may include and link, so that hosts keep choosing the backends.
SHELL_ADAPTERS = {"preset_manifest"}
SHELL_ADAPTER_TARGETS = {"adapter_preset_manifest", "gl_api"}
# Modules whose first subdirectories never include each other, and the rule that says so.
ISOLATED_PARTS = {"adapters": ("no-cross-adapter", "adapter"), "hosts": ("no-cross-host", "host")}
# Module of a CMake target, by the first word after `spectrae_`, where the two names differ.
TARGET_MODULES = {
    "adapter": "adapters",
    "audio": "adapters",
    "media": "adapters",
    "gl": "adapters",
    "desktop": "hosts",
    "android": "hosts",
}
TRACKED_MODULES = set(ALLOWED_DEPS.keys())
CPP_EXTENSIONS = {".h", ".hh", ".hpp", ".hxx", ".c", ".cc", ".cpp", ".cxx", ".mm"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[">]')
PROJECTM_RE = re.compile(r"(^|/|\\)projectM(-4)?(/|\\|$)|^projectm\.h$", re.IGNORECASE)
PULSE_RE = re.compile(r"(^|/|\\)pulse(/|\\)", re.IGNORECASE)
WASAPI_RE = re.compile(
    r"(^|/|\\)(miniaudio\.h|audioclient\.h|mmdeviceapi\.h)$|(^|/|\\)miniaudio(/|\\)",
    re.IGNORECASE,
)
WASAPI_PUBLIC_HEADER_RE = re.compile(
    r"(^|/|\\)(miniaudio\.h|windows\.h|audioclient\.h|mmdeviceapi\.h)$|(^|/|\\)miniaudio(/|\\)",
    re.IGNORECASE,
)
TARGET_LINK_RE = re.compile(r"target_link_libraries\s*\(([^)]*)\)", re.DOTALL | re.IGNORECASE)
CMAKE_TARGET_TOKEN_RE = re.compile(r"\bspectrae_([a-z0-9_]+)\b")


def classify_module(rel_path: Path) -> tuple[str | None, str | None]:
    parts = rel_path.parts
    if not parts:
        return None, None
    top = parts[0]
    if top not in TRACKED_MODULES:
        return None, None
    sub = parts[1] if top == "adapters" and len(parts) > 1 else None
    return top, sub


def walk_module_files(top: Path) -> list[Path]:
    """Files under `top`, sorted, skipping build outputs and Gradle/NDK caches."""
    files: list[Path] = []
    for dirpath, dirnames, filenames in os.walk(top):
        dirnames[:] = [d for d in dirnames if d not in common.EXCLUDED_DIRS]
        files += [Path(dirpath) / name for name in filenames]
    return sorted(files)


def scan_dependencies(root: Path) -> list[dict[str, Any]]:
    violations: list[dict[str, Any]] = []

    for mod in sorted(TRACKED_MODULES):
        mod_dir = root / mod
        if not mod_dir.is_dir():
            continue

        for file_path in walk_module_files(mod_dir):
            rel = file_path.relative_to(root)
            src_mod, src_adapter = classify_module(rel)
            if src_mod is None:
                continue

            if file_path.suffix.lower() in CPP_EXTENSIONS:
                try:
                    lines = file_path.read_text(encoding="utf-8", errors="replace").splitlines()
                except OSError:
                    continue
                for lineno, line in enumerate(lines, start=1):
                    match = INCLUDE_RE.match(line)
                    if not match:
                        continue
                    inc = match.group(1).replace("\\", "/")

                    # Strict libprojectM isolation outside adapters/engine_projectm.
                    if PROJECTM_RE.search(inc) and not (
                        src_mod == "adapters" and src_adapter == "engine_projectm"
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "projectm-isolation",
                                "message": f"projectM header '{inc}' is forbidden outside adapters/engine_projectm",
                            }
                        )
                        continue

                    # Strict libpulse isolation outside adapters/audio_pulse.
                    if PULSE_RE.search(inc) and not (
                        src_mod == "adapters" and src_adapter == "audio_pulse"
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "pulse-isolation",
                                "message": f"PulseAudio header '{inc}' is forbidden outside adapters/audio_pulse",
                            }
                        )
                        continue

                    # Strict miniaudio / WASAPI isolation outside adapters/audio_wasapi and
                    # in public headers under adapters/audio_wasapi/include/.
                    in_wasapi_adapter = src_mod == "adapters" and src_adapter == "audio_wasapi"
                    in_wasapi_public_include = (
                        in_wasapi_adapter and len(rel.parts) > 2 and rel.parts[2] == "include"
                    )
                    if in_wasapi_public_include and WASAPI_PUBLIC_HEADER_RE.search(inc):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "wasapi-isolation",
                                "message": f"WASAPI/miniaudio header '{inc}' is forbidden in public headers under adapters/audio_wasapi/include",
                            }
                        )
                        continue
                    if not in_wasapi_adapter and WASAPI_RE.search(inc):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "wasapi-isolation",
                                "message": f"WASAPI/miniaudio header '{inc}' is forbidden outside adapters/audio_wasapi",
                            }
                        )
                        continue

                    inc_parts = Path(inc).parts
                    if not inc_parts:
                        continue
                    dst_mod = inc_parts[0]
                    if dst_mod not in TRACKED_MODULES:
                        continue

                    if dst_mod == src_mod:
                        if (
                            src_mod in ISOLATED_PARTS
                            and len(inc_parts) > 1
                            and inc_parts[1] != rel.parts[1]
                        ):
                            rule, kind = ISOLATED_PARTS[src_mod]
                            violations.append(
                                {
                                    "file": rel.as_posix(),
                                    "line": lineno,
                                    "rule": rule,
                                    "message": f"{kind} '{rel.parts[1]}' cannot include '{inc}'",
                                }
                            )
                        continue

                    if dst_mod not in ALLOWED_DEPS[src_mod]:
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "module-boundary",
                                "message": f"module '{src_mod}' cannot include '{inc}' (allowed: {sorted(ALLOWED_DEPS[src_mod])})",
                            }
                        )
                    elif (
                        src_mod == "shell"
                        and dst_mod == "adapters"
                        and (len(inc_parts) < 2 or inc_parts[1] not in SHELL_ADAPTERS)
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": lineno,
                                "rule": "shell-adapter",
                                "message": f"shell cannot include '{inc}' (allowed adapters: {sorted(SHELL_ADAPTERS)})",
                            }
                        )

            elif file_path.name == "CMakeLists.txt":
                text = file_path.read_text(encoding="utf-8", errors="replace")
                for block in TARGET_LINK_RE.finditer(text):
                    body = block.group(1)
                    if re.search(r"\bprojectM\b", body, re.IGNORECASE) and not (
                        src_mod == "adapters" and src_adapter == "engine_projectm"
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": text[: block.start()].count("\n") + 1,
                                "rule": "projectm-isolation",
                                "message": "linking projectM is forbidden outside adapters/engine_projectm",
                            }
                        )
                    if re.search(
                        r"\b(pulse(-simple)?|SPECTRAE_PULSE_SIMPLE)\b", body, re.IGNORECASE
                    ) and not (src_mod == "adapters" and src_adapter == "audio_pulse"):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": text[: block.start()].count("\n") + 1,
                                "rule": "pulse-isolation",
                                "message": "linking libpulse is forbidden outside adapters/audio_pulse",
                            }
                        )
                    if re.search(r"\bminiaudio\b", body, re.IGNORECASE) and not (
                        src_mod == "adapters" and src_adapter == "audio_wasapi"
                    ):
                        violations.append(
                            {
                                "file": rel.as_posix(),
                                "line": text[: block.start()].count("\n") + 1,
                                "rule": "wasapi-isolation",
                                "message": "linking miniaudio is forbidden outside adapters/audio_wasapi",
                            }
                        )
                    tokens = CMAKE_TARGET_TOKEN_RE.findall(body)
                    for idx, tok in enumerate(tokens):
                        # First token in target_link_libraries is the target itself.
                        if idx == 0:
                            continue
                        prefix = tok.split("_", 1)[0]
                        dst_mod = TARGET_MODULES.get(prefix, prefix)
                        if dst_mod not in TRACKED_MODULES:
                            continue
                        if dst_mod == src_mod:
                            forbidden = src_mod == "hosts" and prefix != rel.parts[1]
                        elif src_mod == "shell" and dst_mod == "adapters":
                            forbidden = tok not in SHELL_ADAPTER_TARGETS
                        else:
                            forbidden = dst_mod not in ALLOWED_DEPS[src_mod]
                        if forbidden:
                            violations.append(
                                {
                                    "file": rel.as_posix(),
                                    "line": text[: block.start()].count("\n") + 1,
                                    "rule": "cmake-boundary",
                                    "message": f"module '{src_mod}' cannot link 'spectrae_{tok}'",
                                }
                            )

    return violations


def cmd_lint_deps(args: argparse.Namespace) -> int:
    root = Path(args.root).resolve() if args.root else common.REPO_ROOT
    violations = scan_dependencies(root)
    status = "ok" if not violations else "fail"
    report_path = common.write_json(
        "lint-deps",
        {
            "command": "lint-deps",
            "status": status,
            "root": str(root),
            "violation_count": len(violations),
            "violations": violations,
        },
    )
    lines = [
        f"lint-deps: {status} ({len(violations)} violations)",
        f"report: {report_path.relative_to(common.REPO_ROOT)}",
    ]
    for v in violations[:7]:
        lines.append(f"{v['file']}:{v['line']} [{v['rule']}] {v['message']}")
    common.emit_summary(lines)
    return 0 if not violations else 1
