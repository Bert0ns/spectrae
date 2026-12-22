"""cmake/BuildVersion.cmake: the version of source, tagged, and exported trees."""

from __future__ import annotations

import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
FILES = ("cmake/BuildVersion.cmake", "cmake/archive_version.txt", ".gitattributes")


@unittest.skipUnless(shutil.which("cmake") and shutil.which("git"), "needs cmake and git")
class BuildVersionTest(unittest.TestCase):
    def setUp(self) -> None:
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name) / "tree"
        for name in FILES:
            (self.root / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(REPO_ROOT / name, self.root / name)

    def git(self, *args: str) -> str:
        env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
        command = ["git", "-c", "user.name=t", "-c", "user.email=t@example.com", *args]
        done = subprocess.run(
            command, cwd=self.root, env=env, capture_output=True, text=True, check=True
        )
        return done.stdout.strip()

    def version(self, root: Path | None = None, *defines: str) -> str:
        script = (root or self.root) / "cmake" / "BuildVersion.cmake"
        done = subprocess.run(
            ["cmake", *defines, "-P", str(script)], capture_output=True, text=True, check=True
        )
        return done.stdout.strip()

    def commit(self, message: str) -> str:
        self.git("add", "-A")
        self.git("commit", "-q", "--allow-empty", "-m", message)
        return self.git("rev-parse", "--short", "HEAD")

    def test_a_checkout_names_its_tag_commit_and_changes(self) -> None:
        self.git("init", "-q")
        first = self.commit("one")
        self.assertEqual(self.version(), f"dev ({first})")
        self.git("tag", "v0.3.0-rc.1")
        self.assertEqual(self.version(), "0.3.0-rc.1")
        second = self.commit("two")
        self.assertEqual(self.version(), f"0.3.0-rc.1-dev ({second})")
        with (self.root / ".gitattributes").open("a", encoding="utf-8") as file:
            file.write("# changed\n")
        self.assertEqual(self.version(), f"0.3.0-rc.1-dev ({second}, modified)")
        self.assertEqual(self.version(None, "-DRELEASE_VERSION=0.4.0"), "0.4.0")

    def test_an_exported_tree_knows_its_commit(self) -> None:
        self.git("init", "-q")
        self.commit("one")
        self.git("tag", "v0.3.0")
        for expected in ("0.3.0", "0.3.0-dev ({})"):
            exported = self.root.parent / f"export{len(expected)}"
            exported.mkdir()
            self.git("archive", "-o", str(self.root.parent / "tree.tar"), "HEAD")
            shutil.unpack_archive(self.root.parent / "tree.tar", exported)
            head = self.git("rev-parse", "--short", "HEAD")
            self.assertEqual(self.version(exported), expected.format(head))
            self.commit("two")

    def test_a_copy_without_git_is_unknown_even_inside_another_repository(self) -> None:
        self.assertEqual(self.version(), "unknown")
        subprocess.run(["git", "init", "-q", str(self.root.parent)], check=True)
        self.assertEqual(self.version(), "unknown")

    def test_the_source_file_is_written_only_when_the_version_changes(self) -> None:
        output = self.root / "version.cpp"
        self.version(None, "-DRELEASE_VERSION=1.0.0", f"-DOUTPUT={output}")
        self.assertIn('return "1.0.0";', output.read_text(encoding="utf-8"))
        os.utime(output, (1, 1))
        self.version(None, "-DRELEASE_VERSION=1.0.0", f"-DOUTPUT={output}")
        self.assertEqual(output.stat().st_mtime, 1)
        self.version(None, "-DRELEASE_VERSION=1.0.1", f"-DOUTPUT={output}")
        self.assertIn('return "1.0.1";', output.read_text(encoding="utf-8"))


if __name__ == "__main__":
    unittest.main()
