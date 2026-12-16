"""Tests for the libprojectM checkout validation in cmake/SpectraeProjectM.cmake."""

from __future__ import annotations

import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
MODULE = REPO_ROOT / "cmake" / "SpectraeProjectM.cmake"


@unittest.skipIf(shutil.which("cmake") is None, "cmake not installed")
class ProjectMSourcesPresentTest(unittest.TestCase):
    def check(self, files: list[str]) -> str:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / "projectm"
            for rel in files:
                path = root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text("", encoding="utf-8")
            script = Path(tmp) / "probe.cmake"
            script.write_text(
                f'include("{MODULE.as_posix()}")\n'
                f'spectrae_projectm_sources_present("{root.as_posix()}" present)\n'
                'message("present=${present}")\n',
                encoding="utf-8",
            )
            proc = subprocess.run(
                ["cmake", "-P", str(script)],
                stdout=subprocess.PIPE,
                stderr=subprocess.STDOUT,
                text=True,
                check=True,
            )
            return proc.stdout.strip()

    def test_full_checkout_is_present(self) -> None:
        self.assertEqual(
            self.check(["CMakeLists.txt", "vendor/projectm-eval/CMakeLists.txt"]), "present=TRUE"
        )

    def test_missing_projectm_eval_submodule_is_rejected(self) -> None:
        self.assertEqual(self.check(["CMakeLists.txt"]), "present=FALSE")

    def test_empty_checkout_is_rejected(self) -> None:
        self.assertEqual(self.check(["vendor/projectm-eval/CMakeLists.txt"]), "present=FALSE")

    def test_patch_change_triggers_reconfigure(self) -> None:
        text = (REPO_ROOT / "adapters" / "engine_projectm" / "CMakeLists.txt").read_text(
            encoding="utf-8"
        )
        self.assertIn('CMAKE_CONFIGURE_DEPENDS "${_projectm_patch}"', text)

    def test_cached_build_shared_libs_is_hidden_from_dependencies(self) -> None:
        # libprojectM caches BUILD_SHARED_LIBS=ON; without this, a reconfigure builds Catch2.dll.
        text = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertIn("\nset(BUILD_SHARED_LIBS OFF)\n", text)
        self.assertLess(
            text.index("set(BUILD_SHARED_LIBS OFF)"), text.index("FetchContent_MakeAvailable(")
        )

    def test_debug_o2_leaves_debug_flags_and_sanitizers_alone(self) -> None:
        text = (REPO_ROOT / "adapters" / "engine_projectm" / "CMakeLists.txt").read_text(
            encoding="utf-8"
        )
        # Setting CMAKE_C_FLAGS_DEBUG before libprojectM enables C would drop its default -g.
        self.assertNotIn("CMAKE_C_FLAGS_DEBUG", text)
        self.assertNotIn("CMAKE_CXX_FLAGS_DEBUG", text)
        self.assertIn('NOT CMAKE_CXX_FLAGS MATCHES "-fsanitize"', text)
        self.assertIn('add_compile_options("$<$<CONFIG:Debug>:-O2>")', text)
        # Spectrae's adapter target must exist before -O2 is added, so it keeps -O0.
        self.assertLess(
            text.index("add_library(spectrae_adapter_engine_projectm"),
            text.index("add_compile_options("),
        )


if __name__ == "__main__":
    unittest.main()
