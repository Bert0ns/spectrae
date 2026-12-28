"""Unit tests for ./x lint-deps module boundary checks."""

from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

import xlib_path  # noqa: F401 (puts tools/ on sys.path)

from xlib import lint_deps


class LintDepsTest(unittest.TestCase):
    def _write(self, root: Path, rel: str, content: str) -> None:
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")

    def test_allows_valid_layer_dependencies(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write(root, "core/clock.hpp", "#pragma once\n")
            self._write(root, "ports/engine.hpp", '#include "core/clock.hpp"\n')
            self._write(
                root,
                "app/session.cpp",
                '#include "core/clock.hpp"\n#include "ports/engine.hpp"\n',
            )
            self._write(
                root,
                "adapters/engine_projectm/projectm_engine.cpp",
                '#include "ports/engine.hpp"\n#include <projectM-4/projectM.h>\n',
            )
            self._write(
                root,
                "ui/overlay.cpp",
                '#include "core/clock.hpp"\n#include "ports/engine.hpp"\n',
            )
            self._write(
                root,
                "tools/gallery/main.cpp",
                '#include "ui/layout.hpp"\n#include "adapters/render_gl/image_buffer.hpp"\n',
            )
            self._write(
                root,
                "hosts/desktop/main.cpp",
                '#include "adapters/engine_projectm/projectm_engine.hpp"\n#include "ui/overlay.hpp"\n',
            )
            self.assertEqual(lint_deps.scan_dependencies(root), [])

    def test_skips_build_and_gradle_cache_dirs(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            bad = '#include "adapters/render_gl/image_buffer.hpp"\n'
            for cache in (".cxx", ".gradle", ".kotlin", "build"):
                self._write(root, f"ui/{cache}/generated.cpp", bad)
                self._write(
                    root,
                    f"hosts/android/app/{cache}/x/generated.cpp",
                    "#include <projectM-4/projectM.h>\n",
                )
            self.assertEqual(lint_deps.scan_dependencies(root), [])
            self._write(root, "ui/src/bad.cpp", bad)
            self.assertEqual(len(lint_deps.scan_dependencies(root)), 1)

    def test_rejects_ui_depending_on_adapters(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write(
                root,
                "ui/bad.cpp",
                '#include "adapters/render_gl/image_buffer.hpp"\n',
            )
            violations = lint_deps.scan_dependencies(root)
            self.assertEqual(len(violations), 1)
            self.assertEqual(violations[0]["rule"], "module-boundary")

    def test_rejects_ui_depending_on_app(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write(root, "ui/bad.cpp", '#include "app/session.hpp"\n')
            violations = lint_deps.scan_dependencies(root)
            self.assertEqual(len(violations), 1)
            self.assertEqual(violations[0]["rule"], "module-boundary")

    def test_rejects_core_depending_on_ports_or_app(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write(root, "core/bad.cpp", '#include "ports/engine.hpp"\n')
            violations = lint_deps.scan_dependencies(root)
            self.assertEqual(len(violations), 1)
            self.assertEqual(violations[0]["rule"], "module-boundary")

    def test_rejects_cross_adapter_includes(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write(
                root,
                "adapters/engine_native/bad.cpp",
                '#include "adapters/engine_projectm/projectm_engine.hpp"\n',
            )
            violations = lint_deps.scan_dependencies(root)
            self.assertEqual(len(violations), 1)
            self.assertEqual(violations[0]["rule"], "no-cross-adapter")

    def _rules(self, files: dict[str, str]) -> list[str]:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            for rel, content in files.items():
                self._write(root, rel, content)
            return [v["rule"] for v in lint_deps.scan_dependencies(root)]

    def test_allows_shell_dependencies_and_hosts_using_shell(self) -> None:
        self.assertEqual(
            self._rules(
                {
                    "shell/src/a.cpp": '#include "core/a.hpp"\n#include "ports/a.hpp"\n'
                    '#include "app/a.hpp"\n#include "ui/a.hpp"\n'
                    '#include "adapters/preset_manifest/a.hpp"\n#include "spectrae_gl/gl.hpp"\n',
                    "shell/CMakeLists.txt": "target_link_libraries(spectrae_shell PUBLIC "
                    "spectrae_core spectrae_ui spectrae_adapter_preset_manifest)\n"
                    "target_link_libraries(spectrae_shell_gl PRIVATE spectrae_shell spectrae_gl_api)\n",
                    "hosts/android/src/a.cpp": '#include "shell/a.hpp"\n#include "hosts/android/b.hpp"\n',
                    "hosts/android/CMakeLists.txt": "target_link_libraries(spectrae_android PRIVATE "
                    "spectrae_android_lib spectrae_shell_gl spectrae_audio_android)\n",
                    "hosts/desktop/src/a.cpp": '#include "shell/a.hpp"\n#include "hosts/desktop/b.hpp"\n',
                }
            ),
            [],
        )

    def test_rejects_hosts_using_each_other(self) -> None:
        for host, other in (("android", "desktop"), ("desktop", "android")):
            with self.subTest(host=host):
                self.assertEqual(
                    self._rules({f"hosts/{host}/src/a.cpp": f'#include "hosts/{other}/b.hpp"\n'}),
                    ["no-cross-host"],
                )
                self.assertEqual(
                    self._rules(
                        {
                            f"hosts/{host}/CMakeLists.txt": f"target_link_libraries(spectrae_{host} "
                            f"PRIVATE spectrae_{other}_lib)\n"
                        }
                    ),
                    ["cmake-boundary"],
                )

    def test_rejects_shell_outside_the_hosts(self) -> None:
        for module in ("core", "ports", "app", "adapters", "ui", "tools"):
            with self.subTest(module=module):
                self.assertCountEqual(
                    self._rules(
                        {
                            f"{module}/x/a.cpp": '#include "shell/controller.hpp"\n',
                            f"{module}/x/CMakeLists.txt": "target_link_libraries(spectrae_x "
                            "PRIVATE spectrae_shell)\n",
                        }
                    ),
                    ["cmake-boundary", "module-boundary"],
                )

    def test_rejects_shell_using_hosts_or_other_adapters(self) -> None:
        self.assertEqual(
            self._rules(
                {
                    "shell/src/a.cpp": '#include "hosts/desktop/desktop_cli.hpp"\n'
                    '#include "adapters/settings_json/settings_json_store.hpp"\n'
                }
            ),
            ["module-boundary", "shell-adapter"],
        )
        for target in ("desktop_lib", "adapter_settings_json", "audio_pulse", "media_windows"):
            with self.subTest(target=target):
                self.assertEqual(
                    self._rules(
                        {
                            "shell/CMakeLists.txt": "target_link_libraries(spectrae_shell "
                            f"PRIVATE spectrae_{target})\n"
                        }
                    ),
                    ["cmake-boundary"],
                )

    def test_rejects_projectm_headers_outside_engine_projectm(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write(root, "app/leak.cpp", "#include <projectM-4/projectM.h>\n")
            self._write(root, "hosts/desktop/leak.cpp", '#include "projectM-4/projectM.h"\n')
            violations = lint_deps.scan_dependencies(root)
            self.assertEqual(len(violations), 2)
            self.assertTrue(all(v["rule"] == "projectm-isolation" for v in violations))

    def test_rejects_cmake_boundary_and_projectm_link_violations(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write(
                root,
                "app/CMakeLists.txt",
                "target_link_libraries(spectrae_app PRIVATE spectrae_ui projectM)\n",
            )
            violations = lint_deps.scan_dependencies(root)
            rules = {v["rule"] for v in violations}
            self.assertIn("projectm-isolation", rules)
            self.assertIn("cmake-boundary", rules)

    def test_rejects_wasapi_and_miniaudio_leaks_and_allows_pimpl_src(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            self._write(
                root,
                "adapters/audio_wasapi/include/adapters/audio_wasapi/wasapi_audio_source.hpp",
                '#pragma once\n#include "ports/i_audio_source.hpp"\n',
            )
            self._write(
                root,
                "adapters/audio_wasapi/src/wasapi_audio_source.cpp",
                '#include "adapters/audio_wasapi/wasapi_audio_source.hpp"\n'
                '#include "core/audio_ring_buffer.hpp"\n'
                "#include <miniaudio.h>\n",
            )
            self.assertEqual(lint_deps.scan_dependencies(root), [])

            self._write(root, "app/leak_wasapi.cpp", "#include <miniaudio.h>\n")
            self._write(root, "hosts/desktop/leak_wasapi.cpp", "#include <audioclient.h>\n")
            self._write(
                root,
                "adapters/audio_wasapi/include/adapters/audio_wasapi/bad_pub.hpp",
                "#include <windows.h>\n#include <miniaudio.h>\n",
            )
            self._write(
                root,
                "app/CMakeLists.txt",
                "target_link_libraries(spectrae_app PRIVATE miniaudio)\n",
            )
            violations = lint_deps.scan_dependencies(root)
            self.assertEqual(len(violations), 5)
            self.assertTrue(all(v["rule"] == "wasapi-isolation" for v in violations))


if __name__ == "__main__":
    unittest.main()
