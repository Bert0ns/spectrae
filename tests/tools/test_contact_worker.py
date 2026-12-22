"""Runs the contact form's JavaScript tests (tests/contact/) with Node's own test runner."""

from __future__ import annotations

import os
import shutil
import subprocess
import unittest

from xlib_path import REPO_ROOT


class ContactWorkerTest(unittest.TestCase):
    def test_worker_and_page_script(self) -> None:
        node = shutil.which("node")
        if node is None:
            # CI runners have Node, so there it may not be skipped.
            self.assertNotIn("CI", os.environ, "node is missing")
            self.skipTest("node is not installed")
        tests = sorted(str(path) for path in (REPO_ROOT / "tests" / "contact").glob("*.test.mjs"))
        self.assertTrue(tests)
        proc = subprocess.run(
            [node, "--test", *tests], cwd=REPO_ROOT, capture_output=True, text=True, encoding="utf-8", timeout=300
        )
        self.assertEqual(proc.returncode, 0, proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
