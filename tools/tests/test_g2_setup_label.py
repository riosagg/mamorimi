"""Check the legacy label CLI with dummy keys and temporary destinations."""

from pathlib import Path
import shutil
import stat
import subprocess
import sys
from tempfile import TemporaryDirectory
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "g2-setup-label.py"


class G2SetupLabelTest(unittest.TestCase):
    def setUp(self):
        temporary = TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.root = Path(temporary.name)
        self.repo = self.root / "repo"
        self.repo.mkdir()
        (self.repo / ".git").mkdir()
        (self.repo / ".git" / "HEAD").write_text("ref: refs/heads/main\n", encoding="utf-8")
        (self.repo / "docs").mkdir()
        (self.repo / "secrets").mkdir()

    def generate(self, output, key=None):
        if key is None:
            key = self.root / "missing-key.bin"
        return subprocess.run([sys.executable, str(SCRIPT), "--key-file", str(key),
                               "--out", str(output)], cwd=self.repo, capture_output=True,
                              text=True, check=False)

    def test_rejects_public_destinations_before_reading_the_key(self):
        for directory in ("docs", "secrets-copy", "secrets/../docs"):
            with self.subTest(directory=directory):
                output = Path(directory) / "setup-label.html"
                result = self.generate(output)
                self.assertEqual(result.returncode, 2)
                self.assertIn("secrets/ の外", result.stderr)
                self.assertNotIn("missing-key", result.stderr)
                self.assertFalse((self.repo / output).exists())

    def test_rejects_link_pointing_back_into_public_tree(self):
        (self.repo / "secrets" / "redirect").symlink_to(self.repo / "docs", target_is_directory=True)
        result = self.generate("secrets/redirect/setup-label.html")
        self.assertEqual(result.returncode, 2)
        self.assertIn("secrets/ の外", result.stderr)
        self.assertFalse((self.repo / "docs" / "setup-label.html").exists())

    def test_worktree_git_file_is_recognized(self):
        marker = self.repo / ".git"
        (marker / "HEAD").unlink()
        marker.rmdir()
        marker.write_text("gitdir: ./worktree-data\n", encoding="utf-8")
        self.assertIn("secrets/ の外", self.generate("docs/setup-label.html").stderr)

    @unittest.skipUnless(shutil.which("qrencode"), "qrencode is needed to generate a label")
    def test_writes_private_file_inside_secrets_or_outside_git(self):
        dummy_key = self.root / "test-key.bin"
        dummy_key.write_bytes(bytes(range(32)))
        for output in (self.repo / "secrets" / "setup-label.html",
                       self.root / "setup-label.html"):
            with self.subTest(output=output.name):
                result = self.generate(output, dummy_key)
                self.assertEqual(result.returncode, 0, result.stderr)
                page = output.read_bytes()
                self.assertEqual(page.count(b"data:image/png;base64,"), 2)
                self.assertEqual(stat.S_IMODE(output.stat().st_mode), 0o600)
                self.assertNotEqual(self.generate(output, dummy_key).returncode, 0)
                self.assertEqual(output.read_bytes(), page)


if __name__ == "__main__":
    unittest.main()
