import importlib.util
import os
from pathlib import Path
import stat
import sys
import tempfile
import unittest

tools = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(tools))
spec = importlib.util.spec_from_file_location("capture", tools / "g0-capture.py")
capture = importlib.util.module_from_spec(spec)
spec.loader.exec_module(capture)


class CaptureFilesTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.csv = Path(temp.name) / "sample.csv"
        self.log = self.csv.with_suffix(".csv.g0.log")

    @unittest.skipUnless(os.name == "posix", "POSIX file modes")
    def test_capture_preserves_private_modes_and_separates_messages(self):
        self.csv.write_text("old contents")
        self.csv.chmod(0o644)
        mask = os.umask(0)
        try:
            with capture.open_capture_outputs(self.csv) as (output, diagnostics):
                self.assertTrue(capture.write_capture_line(",".join(["0"] * 15), output, diagnostics))
                self.assertFalse(capture.write_capture_line("# fixture", output, diagnostics))
        finally:
            os.umask(mask)
        self.assertEqual(self.csv.read_text().splitlines(), [capture.CAPTURE_HEADER, ",".join(["0"] * 15)])
        self.assertEqual(self.log.read_text(), "# fixture\n")
        for path in (self.csv, self.log):
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)

    def test_existing_diagnostics_prevent_a_second_capture(self):
        self.csv.write_text("original CSV")
        self.log.write_text("original log")
        with self.assertRaises(FileExistsError), capture.open_capture_outputs(self.csv):
            self.fail("existing capture was opened")
        self.assertEqual(self.csv.read_text(), "original CSV")
        self.assertEqual(self.log.read_text(), "original log")

    @unittest.skipUnless(os.name == "posix", "POSIX file links")
    def test_existing_links_never_modify_their_target(self):
        target = self.csv.parent / "fixture.txt"
        target.write_text("preserve me")
        target.chmod(0o644)
        for path in (self.log, self.csv):
            for link in (os.link, os.symlink):
                with self.subTest(path=path.name, link=link.__name__):
                    link(target, path)
                    with self.assertRaises(OSError), capture.open_capture_outputs(self.csv):
                        self.fail("linked output was opened")
                    self.assertEqual(target.read_text(), "preserve me")
                    self.assertEqual(stat.S_IMODE(target.stat().st_mode), 0o644)
                    path.unlink()
                    self.log.unlink(missing_ok=True)


if __name__ == "__main__":
    unittest.main()
