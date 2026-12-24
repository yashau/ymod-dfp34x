#!/usr/bin/env python3
"""A small synthetic firmware bank: squashfs 4.0 with LZMA, as stock and odi
images are (docs/firmware-mod.md), for tests/banks.sh and fuzz/corpus/image.

usage: mkbank.py <out> [name=value ...]

  size=<bytes>       pad with 0xff to the partition's size (default: none)
  manifest=<file>    /etc/odi/manifest (none: no /etc/odi)
  odidir=1           an /etc/odi without a manifest
  version=<text>     /etc/version
  fill=<n>           n more files in /etc before those (40; with some
                     hundreds, listings and inodes span metadata blocks)
  raw=1              store every block as it is
  nofrag=1           the files in blocks of their own
  ext=1              extended directory and file inodes
  noend=1            LZMA blocks without an end mark (liblzma, and so
                     mksquashfs, writes one; the format does not ask for it)
  slack=1            a byte too many in every LZMA block (broken)
  comp=<n>           the compressor id in the superblock (2: LZMA)
"""
import lzma
import random
import struct
import sys

BS = 131072
opt = dict(a.split("=", 1) for a in sys.argv[2:])
raw = "raw" in opt


def literals(data):
    """data as LZMA literals only and no end mark, lc=3 lp=0 pb=2."""
    probs = {}
    low, rng, cache, pending, out = 0, 0xFFFFFFFF, 0, 1, bytearray()

    def shift():
        nonlocal low, cache, pending
        if low < 0xFF000000 or low > 0xFFFFFFFF:
            while pending:
                out.append(cache + (low >> 32) & 0xFF)
                cache = 0xFF
                pending -= 1
            cache = low >> 24 & 0xFF
        pending += 1
        low = (low & 0x00FFFFFF) << 8

    def bit(key, b):
        nonlocal low, rng
        p = probs.get(key, 1024)
        bound = (rng >> 11) * p
        if b:
            low += bound
            rng -= bound
            probs[key] = p - (p >> 5)
        else:
            rng = bound
            probs[key] = p + ((2048 - p) >> 5)
        while rng < 1 << 24:
            rng = rng << 8 & 0xFFFFFFFF
            shift()

    prev = 0
    for i, c in enumerate(data):
        bit(("match", i & 3), 0)
        m = 1
        for k in range(7, -1, -1):
            b = c >> k & 1
            bit((prev >> 5, m), b)
            m = m << 1 | b
        prev = c
    for _ in range(5):
        shift()
    return b"\x5d" + struct.pack("<IQ", BS, len(data)) + bytes(out)


def pack(data):
    """data as squashfs stores it (a .lzma stream with its size in the
    header, or as it is when that is no longer), and whether it is packed."""
    if "noend" in opt:
        s = literals(data)
    else:
        s = lzma.compress(data, format=lzma.FORMAT_ALONE, filters=[{"id": lzma.FILTER_LZMA1, "dict_size": BS}])
        s = s[:5] + struct.pack("<Q", len(data)) + s[13:]
    s += bytes("slack" in opt)
    return (data, False) if raw or len(s) >= len(data) else (s, True)


def word(c, packed):
    """A data block's size word."""
    return struct.pack("<I", len(c) | (0 if packed else 0x1000000))


def table(data):
    """data as metadata blocks, and the position of each in them."""
    out, at = b"", []
    for i in range(0, len(data), 8192):
        at.append(len(out))
        c, packed = pack(data[i:i + 8192])
        out += struct.pack("<H", len(c) | (0 if packed else 0x8000)) + c
    return out, at


class Table:
    """Blocks are packed only once whole, so a reference is kept as a byte
    position and turned into (block, offset) from a first pass's layout."""

    def __init__(self, at):
        self.data, self.at = b"", at

    def ref(self, pos):
        return (self.at[pos // 8192] if pos // 8192 < len(self.at) else 0, pos % 8192)


files = {}
rnd = random.Random(1)
for k in range(int(opt.get("fill", 40))):
    files["a%04d.%08x" % (k, rnd.getrandbits(32))] = b"%x\n" % rnd.getrandbits(256)
odi = {}
if "manifest" in opt:
    odi["manifest"] = open(opt["manifest"], "rb").read()
version = opt["version"].encode() if "version" in opt else None


def build(iat, dat):
    """One pass over the layout: the tables' block positions of the last."""
    data, frag = b"", b""
    ino, dirs = Table(iat), Table(dat)
    num = [0]

    def inode(kind, body):
        num[0] += 1
        pos = len(ino.data)
        ino.data += struct.pack("<HHHHII", kind, 0o755, 0, 0, 1, num[0]) + body
        return pos, num[0], kind

    def file(content):
        nonlocal data, frag
        if "nofrag" in opt and content:
            c, packed = pack(content)
            start, fr, off = 96 + len(data), 0xFFFFFFFF, 0
            tail = word(c, packed)
            data += c
        else:
            start, fr, off, tail = 0, 0 if content else 0xFFFFFFFF, len(frag), b""
            frag += content
        if "ext" in opt:
            return inode(9, struct.pack("<QQQIIII", start, len(content), 0, 1, fr, off, 0xFFFFFFFF) + tail)
        return inode(2, struct.pack("<IIII", start, fr, off, len(content)) + tail)

    def directory(entries):
        at = len(dirs.data)
        names = sorted(entries)
        while names:
            blk = ino.ref(entries[names[0]][0])[0]
            run = [n for n in names[:256] if ino.ref(entries[n][0])[0] == blk]
            names = names[len(run):]
            base = entries[run[0]][1]
            dirs.data += struct.pack("<III", len(run) - 1, blk, base)
            for n in run:
                pos, num_, kind = entries[n]
                dirs.data += struct.pack("<HhHH", ino.ref(pos)[1], num_ - base, (kind - 1) % 7 + 1, len(n) - 1) + n.encode()
        blk, off = dirs.ref(at)
        size = len(dirs.data) - at + 3
        if "ext" in opt:
            return inode(8, struct.pack("<IIIIHHI", 2, size, blk, 1, 0, off, 0xFFFFFFFF))
        return inode(1, struct.pack("<IIHHI", blk, 2, size, off, 1))

    etc = {n: file(c) for n, c in files.items()}
    if odi or "odidir" in opt:
        etc["odi"] = directory({n: file(c) for n, c in odi.items()})
    if version is not None:
        etc["version"] = file(version)
    root = directory({"bin": directory({}), "etc": directory(etc), "sys": directory({})})
    return data, frag, ino, dirs, root, num[0]


iat, dat = [], []
for _ in range(8):  # until the layout is the one it was built from
    data, frag, ino, dirs, root, count = build(iat, dat)
    itab, i2 = table(ino.data)
    dtab, d2 = table(dirs.data)
    if (i2, d2) == (iat, dat):
        break
    iat, dat = i2, d2
else:
    sys.exit("mkbank: the layout does not settle")

img = bytearray(96) + data
ftab = 0xFFFFFFFFFFFFFFFF
fent = b""
if frag:
    c, packed = pack(frag)
    fent = struct.pack("<Q", len(img)) + word(c, packed) + bytes(4)
    img += c
it = len(img)
img += itab
dt = len(img)
img += dtab
if fent:
    m, _ = table(fent)
    pos = len(img)
    img += m
    ftab = len(img)
    img += struct.pack("<Q", pos)
m, _ = table(struct.pack("<I", 0))
pos = len(img)
img += m
idt = len(img)
img += struct.pack("<Q", pos)
blk, off = ino.ref(root[0])
img[:96] = struct.pack("<5I6H8Q", 0x73717368, count, 1, BS, 1 if frag else 0, int(opt.get("comp", 2)), 17, 0xC0, 1, 4, 0,
                       blk << 16 | off, len(img), idt, 0xFFFFFFFFFFFFFFFF, it, dt, ftab, 0xFFFFFFFFFFFFFFFF)
img += b"\xff" * (int(opt.get("size", 0)) - len(img))
open(sys.argv[1], "wb").write(img)
