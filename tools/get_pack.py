#!/usr/bin/env python3
"""Download and install the HD packs (4K textures, 4K movies) named in tools/deps.json, "packs".

    python get_pack.py <kongo root> [--only ID]

Each pack is one .zip on the maintainer's Google Drive, pinned by size and SHA-256. A pack without a link yet
("url": null) is skipped. The download resumes where it stopped (build/<id>.zip.part); nothing is unpacked before the
checksum matches; the old pack is replaced only after the new one is completely unpacked. The installed pack's
SHA-256 stays in <dir>/kongo_pack.sha256, so running again does nothing until deps.json names another pack.
Exit 0 = every pack in place; 1 = one could not be installed (what was there before is untouched).
"""
import argparse
import hashlib
import json
import os
import shutil
import sys
import time
import urllib.error
import urllib.request
import zipfile

MARK = "kongo_pack.sha256"
BLOCK = 1 << 20
RETRIES = 5


class PackError(Exception):
    pass


def installed(root, pack):
    try:
        with open(os.path.join(root, pack["dir"], MARK), encoding="ascii") as f:
            return f.read().strip().lower() == pack["sha256"].lower()
    except OSError:
        return False


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(BLOCK), b""):
            h.update(b)
    return h.hexdigest()


def fetch(url, part, size, opener=urllib.request.urlopen):
    """Download url into part, continuing a partial file. The server must answer with the file, not a web page."""
    have = os.path.getsize(part) if os.path.exists(part) else 0
    if have > size:
        os.remove(part)
        have = 0
    if have == size:
        return
    req = urllib.request.Request(url, headers={"Range": f"bytes={have}-"} if have else {})
    with opener(req, timeout=60) as r:
        if r.headers.get("Content-Type", "").startswith("text/html"):
            raise PackError("o Google Drive não entregou o arquivo (limite de downloads do dia ou link sem acesso). "
                            "Tente de novo mais tarde.")
        if have and r.status != 206:  # the server ignored the range: start over
            have = 0
        step = max(1, size // 20)
        with open(part, "ab" if have else "wb") as f:
            for b in iter(lambda: r.read(BLOCK), b""):
                f.write(b)
                if (have + len(b)) // step != have // step:
                    print(f"  {100 * (have + len(b)) // size}% ({(have + len(b)) / 2**30:.2f} de {size / 2**30:.2f} GB)",
                          flush=True)
                have += len(b)
                if have > size:
                    break


def unpack(zip_path, pack, root):
    """Unpack into <dir>.new, then swap it in. Refuses any entry outside the pack's own folder."""
    prefix = pack["zip_root"].rstrip("/") + "/"
    dst = os.path.join(root, *pack["dir"].split("/"))
    new, old = dst + ".new", dst + ".old"
    shutil.rmtree(new, ignore_errors=True)
    with zipfile.ZipFile(zip_path) as z:
        entries = [i for i in z.infolist() if not i.is_dir()]
        if len(entries) != pack["files"]:
            raise PackError(f"o pacote tem {len(entries)} arquivos; esperado {pack['files']}")
        for i in entries:
            rel = i.filename[len(prefix):]
            if not i.filename.startswith(prefix) or ":" in rel or "\\" in rel or ".." in rel.split("/"):
                raise PackError(f"caminho inesperado no pacote: {i.filename}")
            out = os.path.join(new, *rel.split("/"))
            os.makedirs(os.path.dirname(out), exist_ok=True)
            with z.open(i) as src, open(out, "wb") as f:  # (zipfile checks each file's CRC)
                shutil.copyfileobj(src, f, BLOCK)
    with open(os.path.join(new, MARK), "w", encoding="ascii") as f:
        f.write(pack["sha256"].lower() + "\n")
    if os.path.isdir(dst):
        shutil.rmtree(old, ignore_errors=True)
        os.replace(dst, old)
    try:
        os.replace(new, dst)
    except OSError:
        if os.path.isdir(old):
            os.replace(old, dst)
        raise
    shutil.rmtree(old, ignore_errors=True)


def install(root, pack, opener=urllib.request.urlopen, wait=10):
    if not pack.get("url"):
        print(f"pulado: {pack['name']} (ainda sem link)", flush=True)
        return
    if installed(root, pack):
        print(f"ok: {pack['name']}", flush=True)
        return
    os.makedirs(os.path.join(root, "build"), exist_ok=True)
    part = os.path.join(root, "build", pack["id"] + ".zip.part")
    print(f"download: {pack['name']} ({pack['size'] / 2**30:.2f} GB)", flush=True)
    for attempt in range(1, RETRIES + 1):
        try:
            fetch(pack["url"], part, pack["size"], opener)
            if os.path.getsize(part) >= pack["size"]:
                break
            why = "a conexão caiu"
        except urllib.error.HTTPError as e:
            if e.code < 500 and e.code not in (408, 429):
                raise PackError(f"o Google Drive recusou o download (erro {e.code})")
            why = f"erro {e.code}"
        except OSError as e:
            why = str(e)
        if attempt == RETRIES:
            raise PackError(f"o download parou ({why}). Rode de novo: ele continua de onde parou.")
        print(f"  {why}; tentando de novo", flush=True)
        time.sleep(wait)
    print("conferindo o arquivo (SHA-256)...", flush=True)
    if sha256(part) != pack["sha256"].lower():
        os.remove(part)
        raise PackError("o arquivo baixado não confere (SHA-256 diferente do esperado)")
    print("extraindo...", flush=True)
    unpack(part, pack, root)
    os.remove(part)
    print(f"ok: {pack['name']} instalado ({pack['files']} arquivos)", flush=True)


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("root")
    ap.add_argument("--only", help="one pack id")
    a = ap.parse_args(argv[1:])
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    here = os.path.dirname(os.path.abspath(__file__))
    with open(os.path.join(here, "deps.json"), encoding="utf-8") as f:
        packs = json.load(f)["packs"]
    rc = 0
    for p in packs:
        if a.only and p["id"] != a.only:
            continue
        try:
            install(os.path.abspath(a.root), p)
        except (PackError, OSError, zipfile.BadZipFile) as e:
            print(f"ERRO: {p['name']}: {e}", flush=True)
            rc = 1
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
