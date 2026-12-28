"""Tests for ./x setup and the git hooks it installs."""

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

from xlib import android, clang_format, common, setup

HOOKS = Path("tools/githooks")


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
            mock.patch.object(clang_format, "find", return_value="clang-format"),
        ):
            patch.start()
            self.addCleanup(patch.stop)
        self.init(self.repo)
        shutil.copytree(REPO_ROOT / HOOKS, self.repo / HOOKS)
        self.targets = [self.repo / ".git" / "hooks" / name for name in setup.HOOKS]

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

    def add_checks(self) -> None:
        """Commits the code behind ./x, as a branch that has the checks."""
        shutil.copy(REPO_ROOT / "x", self.repo / "x")
        shutil.copy(REPO_ROOT / ".clang-format", self.repo / ".clang-format")
        shutil.copytree(
            REPO_ROOT / "tools" / "xlib",
            self.repo / "tools" / "xlib",
            ignore=shutil.ignore_patterns("__pycache__"),
        )
        self.git(self.repo, "add", "-A")
        self.git(self.repo, "commit", "-q", "-m", "chore: add the checks")

    def try_commit(self, cwd: Path, *args: str) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            ["git", "commit", "--allow-empty", *args],
            cwd=cwd,
            capture_output=True,
            text=True,
            check=False,
        )

    def states(self) -> set[str]:
        return {setup.hook_state(name) for name in setup.HOOKS}

    def test_installs_updates_and_is_idempotent(self) -> None:
        self.assertEqual(self.states(), {"missing"})
        self.assertEqual(self.run_setup(), 0)
        self.assertEqual(self.states(), {"ok"})
        for target in self.targets:
            self.assertTrue(os.access(target, os.X_OK))
        self.assertEqual(self.run_setup(), 0)

        self.targets[0].write_bytes(setup.HOOK_MARKER + b" old version\n")
        self.assertEqual(setup.hook_state(setup.HOOKS[0]), "outdated")
        self.assertEqual(self.run_setup(), 0)
        self.assertEqual(self.states(), {"ok"})

    def test_keeps_a_hook_it_does_not_own_and_installs_the_others(self) -> None:
        self.targets[1].parent.mkdir(exist_ok=True)
        self.targets[1].write_text("#!/bin/sh\necho mine\n", encoding="utf-8")
        self.assertEqual(self.run_setup(), 1)
        self.assertIn("echo mine", self.targets[1].read_text(encoding="utf-8"))
        self.assertEqual(setup.hook_state(setup.HOOKS[0]), "ok")
        self.assertEqual(setup.hook_state(setup.HOOKS[2]), "ok")

    def test_commit_msg_hook_works_in_a_new_worktree(self) -> None:
        self.assertEqual(self.run_setup(), 0)
        self.add_checks()
        worktree = self.tmp / "worktree"
        self.git(self.repo, "worktree", "add", "-q", "-b", "topic", str(worktree))

        for bad in (
            "Add a thing",
            "docs: " + "a" * 67,
            "docs: add a thing\n\nCo-Authored-By: Claude <noreply@anthropic.com>",
        ):
            proc = self.try_commit(worktree, "-m", bad)
            self.assertNotEqual(proc.returncode, 0, bad)
            self.assertIn("commits: fail", proc.stdout + proc.stderr)
        proc = self.try_commit(worktree, "-m", "docs: add a thing")
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_hooks_let_a_branch_without_the_checks_commit(self) -> None:
        self.assertEqual(self.run_setup(), 0)
        proc = self.try_commit(self.repo, "-m", "Anything")
        self.assertEqual(proc.returncode, 0, proc.stderr)

    @unittest.skipUnless(clang_format.cached_path().is_file(), "clang-format is not downloaded")
    def test_pre_commit_hook_checks_the_staged_content(self) -> None:
        cache = android.deps_cache_dir()
        self.assertEqual(self.run_setup(), 0)
        self.add_checks()
        source = self.repo / "core" / "a b.cpp"
        source.parent.mkdir()
        with mock.patch.dict(os.environ, {"SPECTRAE_DEPS_CACHE": str(cache)}):
            source.write_text("int  x=1;\n", encoding="utf-8")
            self.git(self.repo, "add", "-A")
            source.write_text("int x = 1;\n", encoding="utf-8")  # Fixed on disk, not staged.
            proc = self.try_commit(self.repo, "-m", "fix(core): add x")
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn("core/a b.cpp", proc.stdout + proc.stderr)

            self.git(self.repo, "add", "-A")
            proc = self.try_commit(self.repo, "-m", "fix(core): add x")
            self.assertEqual(proc.returncode, 0, proc.stderr)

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
