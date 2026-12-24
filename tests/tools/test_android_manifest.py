"""Checks on the Android sources: only Spectrae may start it on the microphone (#178), and its strings are translated."""

from __future__ import annotations

import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

MAIN = Path(__file__).resolve().parents[2] / "hosts/android/app/src/main"
ANDROID = "{http://schemas.android.com/apk/res/android}"
PACKAGE = "io.github.bert0ns.spectrae"
ALIAS = ".MicrophoneShortcut"


class AndroidManifestTest(unittest.TestCase):
    def test_the_microphone_alias_is_closed_to_other_apps(self) -> None:
        application = ET.parse(MAIN / "AndroidManifest.xml").getroot().find("application")
        assert application is not None
        aliases = [a for a in application.findall("activity-alias") if a.get(f"{ANDROID}name") == ALIAS]
        self.assertEqual(len(aliases), 1)
        self.assertEqual(aliases[0].get(f"{ANDROID}exported"), "false")
        self.assertEqual(aliases[0].get(f"{ANDROID}targetActivity"), ".SpectraeActivity")
        self.assertEqual(list(aliases[0].iter("intent-filter")), [])

    def test_the_microphone_shortcut_goes_through_the_alias(self) -> None:
        shortcuts = ET.parse(MAIN / "res/xml/shortcuts.xml").getroot()
        targets = {
            s.get(f"{ANDROID}shortcutId"): s.find("intent").get(f"{ANDROID}targetClass") for s in shortcuts
        }
        self.assertEqual(targets["microphone"], PACKAGE + ALIAS)
        # An extra would not select the microphone, so none may rely on it.
        self.assertNotIn("mic", [extra.get(f"{ANDROID}value") for extra in shortcuts.iter("extra")])
        kotlin = (MAIN / "kotlin/io/github/bert0ns/spectrae/SpectraeActivity.kt").read_text(encoding="utf-8")
        self.assertIn(f'MICROPHONE_ALIAS = "{PACKAGE}{ALIAS}"', kotlin)
        # The extra is read in one place, which refuses the microphone from it.
        self.assertEqual(kotlin.count("getStringExtra(EXTRA_AUDIO)"), 1)

    def test_every_string_is_also_in_italian(self) -> None:
        def names(folder: str) -> set[str | None]:
            strings = ET.parse(MAIN / "res" / folder / "strings.xml").getroot().findall("string")
            return {s.get("name") for s in strings if s.get("translatable") != "false"}

        self.assertEqual(names("values"), names("values-it"))


if __name__ == "__main__":
    unittest.main()
