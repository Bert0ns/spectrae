"""Tests for ./x setup and the post-checkout hook it installs."""

from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from xlib_path import REPO_ROOT

from xlib import common, setup

HOOK = Path("tools/githooks/post-checkout")


class SetupTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.tmp = Path(tmp.name)
        self.repo = self.tmp / "repo"
        # Isolated from the user's git config; local file submodules need the protocol override.
        env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        env |= {
            "GIT_CONFIG_GLOBAL": os.devnull,
            "GIT_CONFIG_NOSYSTEM": "1",
            "GIT_ALLOW_PROTOCOL": "file",
        }
        for role in ("AUTHOR", "COMMITTER"):
            env |= {f"GIT_{role}_NAME": "test", f"GIT_{role}_EMAIL": "test@example.com"}
        for patch in (
            mock.patch.dict(os.environ, env, clear=True),
            mock.patch.object(common, "REPO_ROOT", self.repo),
            mock.patch.object(common, "OUT_DIR", self.repo / "out"),
            mock.patch.object(common, "emit_summary"),
        ):
            patch.start()
            self.addCleanup(patch.stop)
        self.init(self.repo)
        (self.repo / HOOK).parent.mkdir(parents=True)
        shutil.copy(REPO_ROOT / HOOK, self.repo / HOOK)
        self.target = self.repo / ".git" / "hooks" / "post-checkout"

    def git(self, cwd: Path, *args: str) -> str:
        proc = subprocess.run(["git", *args], cwd=cwd, capture_output=True, text=True, check=False)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        return proc.stdout

    def init(self, path: Path) -> None:
        self.git(self.tmp, "init", "-q", "-b", "master", str(path))

    def commit(self, path: Path) -> None:
        self.git(path, "add", "-A")
        self.git(path, "commit", "-q", "-m", "test")

    def run_setup(self) -> int:
        return setup.cmd_setup(argparse.Namespace())

    def add_submodules(self) -> None:
        for name in ("projectm-eval", "projectm"):
            self.init(self.tmp / name)
            (self.tmp / name / "CMakeLists.txt").write_text(name, encoding="utf-8")
        self.commit(self.tmp / "projectm-eval")
        self.git(
            self.tmp / "projectm", "submodule", "add", "-q",
            str(self.tmp / "projectm-eval"), "vendor/projectm-eval",
        )
        self.commit(self.tmp / "projectm")
        self.git(
            self.repo, "submodule", "add", "-q", str(self.tmp / "projectm"), "third_party/projectm"
        )
        self.commit(self.repo)

    def test_installs_updates_and_is_idempotent(self) -> None:
        self.assertEqual(setup.hook_state(), "missing")
        self.assertEqual(self.run_setup(), 0)
        self.assertEqual(setup.hook_state(), "ok")
        self.assertTrue(os.access(self.target, os.X_OK))
        self.assertEqual(self.run_setup(), 0)

        self.target.write_bytes(setup.HOOK_MARKER + b" old version\n")
        self.assertEqual(setup.hook_state(), "outdated")
        self.assertEqual(self.run_setup(), 0)
        self.assertEqual(setup.hook_state(), "ok")

    def test_keeps_a_hook_it_does_not_own(self) -> None:
        self.target.parent.mkdir(exist_ok=True)
        self.target.write_text("#!/bin/sh\necho mine\n", encoding="utf-8")
        self.assertEqual(self.run_setup(), 1)
        self.assertIn("echo mine", self.target.read_text(encoding="utf-8"))

    def test_new_worktree_borrows_submodule_objects(self) -> None:
        self.add_submodules()
        self.git(self.repo, "submodule", "update", "--init", "--recursive")
        self.assertEqual(self.run_setup(), 0)

        worktree = self.tmp / "worktree"
        self.git(self.repo, "worktree", "add", "-q", "-b", "topic", str(worktree))

        projectm = worktree / "third_party" / "projectm"
        for module in (projectm, projectm / "vendor" / "projectm-eval"):
            self.assertTrue((module / "CMakeLists.txt").is_file())
            objects = self.git(
                module, "rev-parse", "--path-format=absolute", "--git-path", "objects"
            ).strip()
            self.assertTrue((Path(objects) / "info" / "alternates").is_file())
        status = self.git(worktree, "submodule", "status", "--recursive").splitlines()
        self.assertEqual([line[0] for line in status], [" ", " "])

    def test_hook_does_nothing_without_local_submodules(self) -> None:
        self.add_submodules()
        self.assertEqual(self.run_setup(), 0)  # The nested submodule was never initialized.

        worktree = self.tmp / "worktree"
        self.git(self.repo, "worktree", "add", "-q", "-b", "topic", str(worktree))

        self.assertEqual(list((worktree / "third_party" / "projectm").iterdir()), [])
        self.git(worktree, "submodule", "update", "--init", "--recursive")


if __name__ == "__main__":
    unittest.main()
