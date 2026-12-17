"""HD pack download (tools/get_pack.py): resume, checksum, safe unpacking, swap. No network, no game data."""
import hashlib
import io
import os
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import get_pack  # noqa: E402


def make_zip(names):
    b = io.BytesIO()
    with zipfile.ZipFile(b, "w") as z:
        for n in names:
            z.writestr(n, n.encode() * 50)
    return b.getvalue()


class Reply(io.BytesIO):
    def __init__(self, data, status=200, ctype="application/octet-stream"):
        super().__init__(data)
        self.status, self.headers = status, {"Content-Type": ctype}


def server(data, cut=0, ctype="application/octet-stream", log=None):
    """An opener serving data with ranges; the first answer stops after `cut` bytes when cut is set."""
    state = {"cut": cut}

    def opener(req, timeout=0):
        r = req.get_header("Range")
        if log is not None:
            log.append(r)
        start = int(r[6:-1]) if r else 0
        body = data[start:]
        if state["cut"]:
            body, state["cut"] = body[:state["cut"]], 0
        return Reply(body, 206 if r else 200, ctype)
    return opener


class GetPack(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = self.tmp.name
        self.out = sys.stdout
        sys.stdout = io.StringIO()
        self.addCleanup(setattr, sys, "stdout", self.out)

    def pack(self, data, files=2):
        return {"id": "t", "name": "T", "url": "http://x", "size": len(data), "files": files, "dir": "textures/G",
                "zip_root": "textures/G", "sha256": hashlib.sha256(data).hexdigest().upper()}

    def test_install_resumes_replaces_and_is_idempotent(self):
        data = make_zip(["textures/G/a.json", "textures/G/r/b.png"])
        old = os.path.join(self.root, "textures", "G", "r")
        os.makedirs(old)
        open(os.path.join(old, "old.png"), "w").close()
        log = []
        p = self.pack(data)
        get_pack.install(self.root, p, server(data, cut=40, log=log), wait=0)
        self.assertEqual(log, [None, "bytes=40-"])
        self.assertEqual(os.listdir(old), ["b.png"])
        self.assertTrue(get_pack.installed(self.root, p))
        self.assertEqual(os.listdir(os.path.join(self.root, "build")), [])
        get_pack.install(self.root, p, None)  # already there: no request

    def refuse(self, pack, opener):
        keep = os.path.join(self.root, "textures", "G", "keep.txt")
        os.makedirs(os.path.dirname(keep))
        open(keep, "w").close()
        with self.assertRaises(get_pack.PackError):
            get_pack.install(self.root, pack, opener, wait=0)
        self.assertTrue(os.path.exists(keep))

    def test_wrong_checksum(self):
        data = make_zip(["textures/G/a", "textures/G/b"])
        self.refuse(dict(self.pack(data), sha256="0" * 64), server(data))

    def test_web_page_instead_of_file(self):
        data = make_zip(["textures/G/a", "textures/G/b"])
        self.refuse(self.pack(data), server(b"<html>quota", ctype="text/html; charset=utf-8"))

    def test_path_outside_the_pack(self):
        for bad in ("textures/G/../../x", "other/x", "textures/G/C:x"):
            data = make_zip(["textures/G/a", bad])
            with self.assertRaises(get_pack.PackError):
                get_pack.install(self.root, self.pack(data), server(data), wait=0)
            self.assertFalse(get_pack.installed(self.root, self.pack(data)))

    def test_pack_without_link_is_skipped(self):
        get_pack.install(self.root, {"id": "fmv", "name": "F", "url": None}, None)


if __name__ == "__main__":
    unittest.main()
