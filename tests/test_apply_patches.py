"""tools/upstream/apply_all.py: installing again over a patched PSXRecomp gives the same files (T085)."""
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools" / "upstream"))
import apply_all  # noqa: E402

# the second patch edits the line that the first one added, like patch_fmv_hd_4k over patch_d3d12_present
PATCH = """import pathlib, sys
f = pathlib.Path(sys.argv[1]) / "a.c"
s = f.read_bytes()
if {new!r} in s: sys.exit(0)
if s.count({old!r}) != 1: sys.exit("anchor not found")
f.write_bytes(s.replace({old!r}, {new!r}))
"""


class ApplyAll(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        d = pathlib.Path(self.tmp.name)
        self.fw, self.saved = d / "fw", d / "out" / "old.patch"
        self.fw.mkdir()
        (self.fw / "a.c").write_bytes(b"one;\n")
        for a in (["init", "-q"], ["config", "core.autocrlf", "false"], ["add", "."],
                  ["-c", "user.name=t", "-c", "user.email=t@example.invalid", "commit", "-q", "-m", "x"]):
            subprocess.run(["git", "-C", str(self.fw), *a], check=True)
        self.patches = [d / "p1.py", d / "p2.py"]
        self.patches[0].write_text(PATCH.format(old=b"one;\n", new=b"one;\ntwo;\n"))
        self.patches[1].write_text(PATCH.format(old=b"one;\ntwo;\n", new=b"one;\nthree;\ntwo;\n"))

    def run_all(self):
        return apply_all.apply_all(self.fw, self.patches, self.saved)

    def test_twice(self):
        self.assertEqual(self.run_all(), 0)
        a = self.fw / "a.c"
        text, date = a.read_bytes(), a.stat().st_mtime_ns
        self.assertEqual(text, b"one;\nthree;\ntwo;\n")
        self.assertEqual(self.run_all(), 0)
        self.assertEqual((a.read_bytes(), a.stat().st_mtime_ns), (text, date))
        self.assertFalse(self.saved.exists())

    def test_other_changes_are_saved(self):
        (self.fw / "a.c").write_bytes(b"one;\nmine;\n")
        self.assertEqual(self.run_all(), 0)
        self.assertEqual((self.fw / "a.c").read_bytes(), b"one;\nthree;\ntwo;\n")
        self.assertIn(b"+mine;", self.saved.read_bytes())

    def test_list_is_complete(self):
        files = {p.stem for p in (ROOT / "tools" / "upstream").glob("patch_*.py")}
        self.assertEqual(set(apply_all.PATCHES), files)
        self.assertEqual(len(apply_all.PATCHES), len(files))
        self.assertFalse(re.search(r"upstream\\patch_", (ROOT / "tools" / "install_run.ps1").read_text(encoding="utf-8-sig")))


if __name__ == "__main__":
    unittest.main()
