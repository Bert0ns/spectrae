"""Tests for ./x commits and the pinned clang-format download."""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import http.client
import io
import os
import subprocess
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

from xlib_path import REPO_ROOT  # noqa: F401  (puts tools/ on the path)

from xlib import clang_format, commits, common, format_check


class ProblemsTest(unittest.TestCase):
    def test_accepts_valid_subjects(self) -> None:
        for subject in (
            "docs: a",
            "feat(ui)!: drop the old sheet",
            "refactor(shell): split the controller",
            "docs: " + "a" * 66,  # 72 characters.
            "Merge branch 'master' into topic",
            'Revert "feat(ui): Something long"',
            'Reapply "feat(ui): Something long"',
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
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.dict(os.environ, {"GIT_EDITOR": "vi"}),
        ):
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

    def test_message_from_the_command_line_keeps_its_comments(self) -> None:
        with (
            tempfile.TemporaryDirectory() as tmp,
            mock.patch.dict(os.environ, {"GIT_EDITOR": ":"}),
        ):
            path = Path(tmp) / "COMMIT_EDITMSG"
            for message in (
                "#1 Bad",
                "docs: a\n\nx -- >8 --\n\nCo-Authored-By: Claude <a@example.com>",
            ):
                path.write_text(message, encoding="utf-8")
                self.assertEqual(len(commits.file_problems(path)), 1, message)

    def test_only_the_hook_accepts_autosquash_commits(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "COMMIT_EDITMSG"
            path.write_text("fixup! docs: add a thing\n", encoding="utf-8")
            self.assertEqual(commits.file_problems(path), [])
        self.assertEqual(len(commits.problems("commit", "fixup! docs: add a thing")), 1)


class CommandTest(unittest.TestCase):
    """What the commit-format job runs."""

    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.repo = Path(tmp.name)
        self.lines: list[str] = []
        env = {k: v for k, v in os.environ.items() if not k.startswith("GIT")}
        env |= {"GIT_CONFIG_GLOBAL": os.devnull, "GIT_CONFIG_NOSYSTEM": "1"}
        for role in ("AUTHOR", "COMMITTER"):
            env |= {f"GIT_{role}_NAME": "test", f"GIT_{role}_EMAIL": "test@example.com"}
        for patch in (
            mock.patch.dict(os.environ, env, clear=True),
            mock.patch.object(common, "REPO_ROOT", self.repo),
            mock.patch.object(common, "OUT_DIR", self.repo / "out"),
            mock.patch.object(common, "emit_summary", side_effect=self.lines.extend),
        ):
            patch.start()
            self.addCleanup(patch.stop)
        self.git("init", "-q", "-b", "master")
        self.commit("Bad, but before the range")

    def git(self, *args: str) -> None:
        subprocess.run(["git", *args], cwd=self.repo, check=True, capture_output=True)

    def commit(self, message: str) -> None:
        self.git("commit", "-q", "--allow-empty", "-m", message)

    def run_commits(self, **given: str) -> int:
        self.lines.clear()
        args = {"title": None, "range": None, "message_file": None} | given
        return commits.cmd_commits(argparse.Namespace(**args))

    def test_range_checks_every_commit_in_it(self) -> None:
        self.git("tag", "base")
        self.commit("docs: add a thing\n\nWhy.")
        self.git("switch", "-q", "-c", "side", "base")
        self.commit("fix(core): keep the caf\u00e9")
        self.git("switch", "-q", "master")
        self.git("merge", "-q", "--no-ff", "--no-edit", "side")
        self.assertEqual(self.run_commits(range="base..HEAD"), 0, self.lines)

        self.commit("Bad")
        self.commit("docs: b\n\nCo-Authored-By: Gemini <a@example.com>")
        os.environ["GITHUB_ACTIONS"] = "true"
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(self.run_commits(range="base..HEAD"), 1)
        self.assertEqual(out.getvalue().count("::error::commit "), 2)

    def test_says_how_many_problems_it_left_out(self) -> None:
        self.git("tag", "base")
        for _ in range(12):
            self.commit("Bad")
        self.assertEqual(self.run_commits(range="base..HEAD"), 1)
        self.assertEqual(len(self.lines), 10)
        self.assertIn("4 more", self.lines[-1])

        os.environ["GITHUB_ACTIONS"] = "true"
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(self.run_commits(range="base..HEAD"), 1)
        self.assertEqual(out.getvalue().count("::error::commit "), 12)

    def test_unknown_range_fails(self) -> None:
        self.assertEqual(self.run_commits(range="nope..HEAD"), 1)

    def test_title(self) -> None:
        self.assertEqual(self.run_commits(title="docs: add a thing"), 0)
        self.assertEqual(self.run_commits(title=""), 1)
        self.assertEqual(self.run_commits(title="--help"), 1)

    def test_being_offline_does_not_stop_a_commit(self) -> None:
        (self.repo / "core").mkdir()
        (self.repo / "core" / "a.cpp").write_text("int  x;\n", encoding="utf-8")
        self.git("add", "core")
        with mock.patch.object(clang_format, "find", return_value=None):
            rc, payload, _lines = format_check.run_staged()
        self.assertEqual((rc, payload["status"]), (0, "skipped"))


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

    def test_a_broken_download_gives_none(self) -> None:
        for error in (OSError("offline"), http.client.IncompleteRead(b"")):
            with mock.patch.object(clang_format.urllib.request, "urlopen", side_effect=error):
                self.assertIsNone(clang_format.find())

    def test_rejects_a_wrong_checksum(self) -> None:
        self.assertIsNone(self.find("0" * 64))
        self.assertFalse(clang_format.cached_path().exists())


if __name__ == "__main__":
    unittest.main()
