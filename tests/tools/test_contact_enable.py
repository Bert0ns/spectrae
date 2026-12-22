"""contact/enable.py, on a copy of the files it changes."""

from __future__ import annotations

import datetime
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

from xlib_path import REPO_ROOT

sys.path.insert(0, str(REPO_ROOT / "contact"))
import enable  # noqa: E402

FILES = ["site/contact/index.html", "site/privacy/index.html", "README.md", "assets/NOTICE.md", *enable.NOTICE_FILES]
ENDPOINT = "https://spectrae-contact.example.workers.dev"
ENABLED = 'data-endpoint="https://'


class ContactEnableTest(unittest.TestCase):
    def setUp(self) -> None:
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name)
        for path in FILES:
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(REPO_ROOT / path, self.root / path)

    def read(self, path: str) -> str:
        return (self.root / path).read_text(encoding="utf-8")

    def snapshot(self) -> list[str]:
        return [self.read(path) for path in FILES]

    def assert_refused(self, endpoint: str) -> None:
        before = self.snapshot()
        with self.assertRaises(ValueError):
            enable.enable(endpoint, self.root)
        self.assertEqual(self.snapshot(), before)

    @unittest.skipIf(ENABLED in (REPO_ROOT / "site/contact/index.html").read_text(encoding="utf-8"), "already enabled")
    def test_turns_the_form_on_everywhere_at_once(self) -> None:
        enable.enable(ENDPOINT, self.root, datetime.date(2030, 1, 5))
        self.assertIn(f'data-endpoint="{ENDPOINT}"', self.read("site/contact/index.html"))
        policy = self.read("site/privacy/index.html")
        self.assertIn("Last updated: 5 January 2030", policy)
        self.assertNotIn("no analytics or forms", policy)
        for word in ("The contact form", "Cloudflare", "Resend", "30 days"):
            self.assertIn(word, policy)
        for path in ("README.md", "assets/NOTICE.md", *enable.NOTICE_FILES):
            self.assertIn(enable.FORM_URL, self.read(path), path)
            self.assertIn(enable.ISSUES_URL, self.read(path), path)
        self.assert_refused(ENDPOINT)  # A second run.

    def test_takes_only_a_plain_https_address(self) -> None:
        for endpoint in ("http://x.example", 'https://x.example"><script>', "https://user@x.example", ""):
            self.assert_refused(endpoint)

    def test_changes_nothing_when_one_file_is_not_as_expected(self) -> None:
        (self.root / enable.NOTICE_FILES[-1]).write_text("edited\n", encoding="utf-8")
        self.assert_refused(ENDPOINT)


if __name__ == "__main__":
    unittest.main()
