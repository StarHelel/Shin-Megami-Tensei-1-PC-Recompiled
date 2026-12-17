#!/usr/bin/env python3
"""Convert an ESRGAN 4x model (.pth, old "model.N" layout, 64 features, 23 RRDB blocks) into the ncnn files
realesrgan-ncnn-vulkan loads, without PyTorch (T081).

    python esrgan_ncnn.py <model.pth> <out_dir> <name>    ->  <out_dir>/<name>.param + <name>.bin

The players' PCs only have realesrgan-ncnn-vulkan (any Vulkan GPU), and Kongo never redistributes third-party
weights (tools/deps_dev.json), so the installer downloads each model from its author's link and converts it here.
`esrgan_x4.param` is the network (made once by pnnx from these models; every model of this architecture has the same
graph) and `esrgan_x4.order` lists the 351 convolutions in the order ncnn reads their weights. The .bin is, for each
convolution: fp16 tag 0x01306B47 + weights as fp16 (padded to 4 bytes), then the bias as fp32. Checked 2026-12-14 on
4x-Rebout and 4x-SGI: same layout as pnnx's own .bin (only ~0.07% of the fp16 values, all near zero, round
differently) and the upscaled sprites match the PyTorch model within 0.4/255 mean difference.

The .pth is read with a restricted unpickler: only an OrderedDict of float tensors is accepted, nothing else is
constructed, so a model file cannot run code. Supports the legacy (non-zip) and zip PyTorch formats.
"""
import collections
import io
import os
import pickle
import struct
import sys
import array
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
PARAM = os.path.join(HERE, "esrgan_x4.param")
ORDER = os.path.join(HERE, "esrgan_x4.order")
LEGACY_MAGIC = 0x1950A86A20F9469CFC6C
DTYPES = {"FloatStorage": "f", "HalfStorage": "e"}  # struct codes


class _Storage:
    def __init__(self, dtype, key, numel):
        self.dtype, self.key, self.numel = dtype, key, numel
        self.data = None


class _Tensor:
    def __init__(self, storage, offset, size, stride):
        self.storage, self.offset, self.size, self.stride = storage, offset, tuple(size), tuple(stride)

    def values(self):
        """The tensor's elements, flat, as floats (state-dict tensors are contiguous)."""
        n = 1
        for d in self.size:
            n *= d
        expect, step = [], 1
        for d in reversed(self.size):
            expect.insert(0, step)
            step *= d
        if n > 1 and self.stride != tuple(expect):
            raise ValueError("tensor não contíguo")
        return self.storage.data[self.offset:self.offset + n]


def _rebuild_tensor(storage, offset, size, stride, *_):
    return _Tensor(storage, offset, size, stride)


class _Unpickler(pickle.Unpickler):
    def __init__(self, f, storages):
        super().__init__(f)
        self.storages = storages

    def find_class(self, module, name):
        if (module, name) == ("collections", "OrderedDict"):
            return collections.OrderedDict
        if (module, name) in (("torch._utils", "_rebuild_tensor_v2"), ("torch._utils", "_rebuild_tensor")):
            return _rebuild_tensor
        if module == "torch" and name in DTYPES:
            return name
        raise pickle.UnpicklingError(f"modelo recusado: {module}.{name} não é um tensor")

    def persistent_load(self, pid):
        if pid[0] != "storage":
            raise pickle.UnpicklingError("modelo recusado: referência desconhecida")
        kind, key, numel = pid[1], str(pid[2]), pid[4]
        if kind not in DTYPES:
            raise pickle.UnpicklingError(f"modelo recusado: tipo {kind}")
        if key not in self.storages:
            self.storages[key] = _Storage(DTYPES[kind], key, numel)
        return self.storages[key]


def _floats(raw, code):
    if code == "f":
        a = array.array("f")
        a.frombytes(raw)
        if sys.byteorder != "little":
            a.byteswap()
        return a
    return array.array("f", struct.unpack(f"<{len(raw) // 2}e", raw))


def load_state_dict(path):
    """{name: flat float array} from a .pth file."""
    storages = {}
    if zipfile.is_zipfile(path):
        with zipfile.ZipFile(path) as z:
            pkl = next(n for n in z.namelist() if n.endswith("data.pkl"))
            prefix = pkl[:-len("data.pkl")]
            sd = _Unpickler(io.BytesIO(z.read(pkl)), storages).load()
            for s in storages.values():
                s.data = _floats(z.read(f"{prefix}data/{s.key}"), s.dtype)
    else:
        with open(path, "rb") as f:
            if pickle.load(f) != LEGACY_MAGIC:
                raise ValueError("não é um modelo PyTorch")
            pickle.load(f)                      # protocol version
            _Unpickler(f, {}).load()            # sys info (plain dict)
            sd = _Unpickler(f, storages).load()
            keys = pickle.load(f)
            for k in keys:
                s = storages[str(k)]
                (numel,) = struct.unpack("<q", f.read(8))
                s.data = _floats(f.read(numel * struct.calcsize(s.dtype)), s.dtype)
    for k in ("params_ema", "params"):
        if isinstance(sd, dict) and k in sd:
            sd = sd[k]
    return {k: v.values() for k, v in sd.items()}


def convert(pth, out_dir, name):
    sd = load_state_dict(pth)
    with open(ORDER, encoding="ascii") as f:
        order = [l.split()[0] for l in f if l.strip()]
    convs = [l.split() for l in open(PARAM, encoding="ascii") if l.startswith("Convolution")]
    if len(convs) != len(order):
        raise ValueError("esrgan_x4.param e esrgan_x4.order não combinam")
    out = bytearray()
    for c, mod in zip(convs, order):
        p = dict(x.split("=", 1) for x in c[6:] if "=" in x)
        w, b = sd.get(mod + ".weight"), sd.get(mod + ".bias")
        if w is None or b is None or len(w) != int(p["6"]) or len(b) != int(p["0"]):
            raise ValueError(f"o modelo não tem a arquitetura esperada ({mod})")
        out += struct.pack("<I", 0x01306B47) + struct.pack(f"<{len(w)}e", *w)
        out += b"\0" * (-len(out) % 4)
        out += struct.pack(f"<{len(b)}f", *b)
    os.makedirs(out_dir, exist_ok=True)
    with open(os.path.join(out_dir, name + ".bin"), "wb") as f:
        f.write(out)
    with open(PARAM, "rb") as src, open(os.path.join(out_dir, name + ".param"), "wb") as dst:
        dst.write(src.read())


if __name__ == "__main__":
    if len(sys.argv) != 4:
        print(__doc__)
        sys.exit(2)
    convert(*sys.argv[1:])
    print(f"ok: {sys.argv[3]}")
