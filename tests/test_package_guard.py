"""Unit tests for tools/package_guard.py (Constitution art. I.5), without game data."""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import package_guard  # noqa: E402


def touch(p):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, "wb").close()


class GuardTest(unittest.TestCase):
    def test_clean_package(self):
        with tempfile.TemporaryDirectory() as d:
            touch(os.path.join(d, "SMT1.exe"))
            touch(os.path.join(d, "tools", "install_run.ps1"))
            touch(os.path.join(d, "tools", "disc", "xdelta.py"))  # source folders named like data folders
            touch(os.path.join(d, "tools", "textures", "make_pack.py"))
            self.assertEqual(package_guard.scan(d), [])

    def test_refuses_derived(self):
        with tempfile.TemporaryDirectory() as d:
            touch(os.path.join(d, "disc", "smt1_en.bin"))
            touch(os.path.join(d, "port", "Kongo", "generated", "SLPS_031.70_full_00.c"))
            touch(os.path.join(d, "x", "OP01.STR"))
            touch(os.path.join(d, "x", "SLPS_031.70_dispatch.c"))
            touch(os.path.join(d, "tools", "disc", "smt1_en.bin"))  # a derived file inside tools/ is still refused
            bad = package_guard.scan(d)
            self.assertEqual(len(bad), 5)


if __name__ == "__main__":
    unittest.main()
