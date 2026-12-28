"""Tests for ./x commits and the pinned clang-format download."""

from __future__ import annotations

import hashlib
import io
import os
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

from xlib_path import REPO_ROOT  # noqa: F401  (puts tools/ on the path)

from xlib import clang_format, commits


class ProblemsTest(unittest.TestCase):
    def test_accepts_valid_subjects(self) -> None:
        for subject in (
            "docs: a",
            "feat(ui)!: drop the old sheet",
            "docs: " + "a" * 66,  # 72 characters.
            "Merge branch 'master' into topic",
            'Revert "feat(ui): Something long"',
        ):
            self.assertEqual(commits.problems("commit", subject), [], subject)

    def test_rejects_invalid_subjects(self) -> None:
        for subject in (
            "",
            "Add a thing",
            "feat: Add a thing",
            "feat: add a thing.",
            "feat(adapters): add a thing",
            "feat:add a thing",
            "docs: " + "a" * 67,
            "docs: add a thing\nwithout a blank line " + "a" * 40,
        ):
            self.assertEqual(len(commits.problems("commit", subject)), 1, subject)

    def test_rejects_ai_co_authors_only(self) -> None:
        body = "docs: add a thing\n\nCo-authored-by: {} <a@example.com>"
        self.assertEqual(len(commits.problems("commit", body.format("Codex"))), 1)
        self.assertEqual(commits.problems("commit", body.format("Ada")), [])

    def test_message_file_ignores_comments_and_the_verbose_diff(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "COMMIT_EDITMSG"
            path.write_text(
                "\n# A comment\ndocs: add a thing\n\n"
                "# ------------------------ >8 ------------------------\n"
                "+Co-Authored-By: Claude <a@example.com>\n",
                encoding="utf-8",
            )
            self.assertEqual(commits.file_problems(path), [])
            path.write_text("# Only a comment\n", encoding="utf-8")
            self.assertEqual(commits.file_problems(path), [])


class ClangFormatTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        for patch in (
            mock.patch.dict(os.environ, {"SPECTRAE_DEPS_CACHE": tmp.name}),
            mock.patch.object(clang_format.platform, "system", return_value="Linux"),
            mock.patch.object(clang_format.platform, "machine", return_value="x86_64"),
        ):
            patch.start()
            self.addCleanup(patch.stop)
        wheel = io.BytesIO()
        with zipfile.ZipFile(wheel, "w") as archive:
            archive.writestr("clang_format/data/bin/clang-format", b"binary")
        self.wheel = wheel.getvalue()

    def find(self, sha256: str) -> str | None:
        wheels = {("Linux", "x86_64"): ("https://example.com/w.whl", sha256)}
        with (
            mock.patch.object(clang_format, "WHEELS", wheels),
            mock.patch.object(
                clang_format.urllib.request, "urlopen", return_value=io.BytesIO(self.wheel)
            ) as urlopen,
        ):
            found = clang_format.find()
            if found:
                self.assertEqual(clang_format.find(), found)  # From the cache.
                urlopen.assert_called_once()
        return found

    def test_downloads_once_and_verifies(self) -> None:
        found = self.find(hashlib.sha256(self.wheel).hexdigest())
        self.assertEqual(found, str(clang_format.cached_path()))
        self.assertEqual(clang_format.cached_path().read_bytes(), b"binary")

    def test_rejects_a_wrong_checksum(self) -> None:
        self.assertIsNone(self.find("0" * 64))
        self.assertFalse(clang_format.cached_path().exists())


if __name__ == "__main__":
    unittest.main()
