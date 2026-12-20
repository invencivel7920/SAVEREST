#!/usr/bin/env python3
"""Gera imagens de teste do user.bin: FAT32 (nomes longos, cadeias nao contiguas) com saves
sinteticos em /save, em texto plano, cifrada com BIS key 3 (AES-XTS, tweak Nintendo) e dividida em partes."""
import os, random, struct, sys
from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

out = sys.argv[1]
os.makedirs(out + "/raw", exist_ok=True)
rng = random.Random(1234)

BPS, SPC, TOTAL, RSVD, NFAT = 512, 4, 80000, 32, 2
CB = BPS * SPC

class Fat32:
    def __init__(s):
        fatsz = 1
        while True:
            ncl = (TOTAL - RSVD - NFAT * fatsz) // SPC
            need = ((ncl + 2) * 4 + BPS - 1) // BPS
            if need <= fatsz: break
            fatsz = need
        s.fatsz, s.ncl = fatsz, ncl
        s.fat = [0] * (ncl + 2); s.fat[0] = 0x0FFFFFF8; s.fat[1] = 0x0FFFFFFF
        s.data = bytearray(ncl * CB)
        s.cur = 4            # cluster 2 = raiz (reservado), usamos so pares: cadeias nao contiguas
    def alloc(s):
        c = s.cur; s.cur += 2; assert c <= s.ncl + 1; return c
    def chain(s, payload, first=None):
        n = max(1, (len(payload) + CB - 1) // CB)
        cl = [first if (i == 0 and first) else s.alloc() for i in range(n)]
        for i, c in enumerate(cl):
            s.fat[c] = cl[i + 1] if i + 1 < n else 0x0FFFFFFF
            chunk = payload[i * CB:(i + 1) * CB]
            s.data[(c - 2) * CB:(c - 2) * CB + len(chunk)] = chunk
        return cl[0]
    def image(s, root_cluster_entries):
        s.chain(root_cluster_entries, first=2)
        bs = bytearray(BPS)
        bs[0:3] = b"\xEB\x58\x90"; bs[3:11] = b"MSWIN4.1"
        struct.pack_into("<HBHBHHBHHHII", bs, 11, BPS, SPC, RSVD, NFAT, 0, 0, 0xF8, 0, 32, 64, 0, TOTAL)
        struct.pack_into("<IHHIHH", bs, 36, s.fatsz, 0, 0, 2, 1, 6)
        bs[64] = 0x80; bs[66] = 0x29; struct.pack_into("<I", bs, 67, 0x12345678)
        bs[71:82] = b"NO NAME    "; bs[82:90] = b"FAT32   "; bs[510] = 0x55; bs[511] = 0xAA
        fat = b"".join(struct.pack("<I", v) for v in s.fat).ljust(s.fatsz * BPS, b"\0")
        img = (bytearray(bs).ljust(RSVD * BPS, b"\0") + fat + fat + s.data).ljust(TOTAL * BPS, b"\0")
        assert len(img) == TOTAL * BPS and len(img) % 0x4000 == 0, len(img)
        return bytes(img)

def lfn_chk(short):
    s = 0
    for c in short: s = (((s & 1) << 7) + (s >> 1) + c) & 0xFF
    return s

class Dir:
    def __init__(s, fs): s.fs, s.ent, s.n = fs, bytearray(), 0
    def add(s, name, attr, cluster, size):
        s.n += 1
        base = "".join(ch for ch in name.upper() if ch.isalnum())[:6]
        short = (base + "~" + str(s.n)).ljust(8)[:8].encode() + b"   "
        u = name.encode("utf-16le"); ch = [u[i:i + 2] for i in range(0, len(u), 2)]
        if len(ch) % 13: ch.append(b"\0\0")
        while len(ch) % 13: ch.append(b"\xff\xff")
        n = len(ch) // 13; offs = [1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30]
        for i in range(n, 0, -1):
            e = bytearray(32); e[0] = i | (0x40 if i == n else 0); e[11] = 0x0F; e[13] = lfn_chk(short)
            for k, o in enumerate(offs): e[o:o + 2] = ch[(i - 1) * 13 + k]
            s.ent += e
        e = bytearray(32); e[0:11] = short; e[11] = attr
        struct.pack_into("<H", e, 20, cluster >> 16); struct.pack_into("<H", e, 26, cluster & 0xFFFF)
        struct.pack_into("<I", e, 28, size); s.ent += e
    def raw(s, name11, attr, cluster):
        e = bytearray(32); e[0:11] = name11; e[11] = attr
        struct.pack_into("<H", e, 20, cluster >> 16); struct.pack_into("<H", e, 26, cluster & 0xFFFF); s.ent += e
    def finish(s): return bytes(s.ent) + b"\0" * 32

# ------------------------------------------------------------------ saves sinteticos
PROFILE = bytes([0x1a,0x2b,0x3c,0x4d,0,0,0,0,0xaa,0xbb,0xcc,0xdd,0x11,0x22,0x33,0x44])
def extra(app, uid, typ, owner, dsize, jsize, commit, sysid=0, index=0):
    e = bytearray(0x200)
    struct.pack_into("<Q", e, 0, app); e[8:24] = uid; struct.pack_into("<Q", e, 0x18, sysid)
    e[0x20] = typ; struct.pack_into("<H", e, 0x22, index)
    struct.pack_into("<QQ", e, 0x40, owner, 1700000000)
    struct.pack_into("<QQQ", e, 0x58, dsize, jsize, commit)
    return e
def header(extraA, extraB, layout=True):
    h = bytearray(0x4000); h[0x100:0x104] = b"DISF"
    if layout:
        for off, m in ((0x300, b"DPFS"), (0x344, b"IVFC"), (0x408, b"JNGL"), (0x608, b"SAVE"), (0x650, b"RMAP"), (0x690, b"RMAP")):
            h[off:off + 4] = m
    h[0x6D8:0x6D8 + 0x200] = extraA; h[0x8D8:0x8D8 + 0x200] = extraB
    return h
def save(ex_new, ex_old, payload, layout=True):
    h0 = header(ex_new, ex_old, layout)                     # cabecalho atual
    h1 = header(ex_old, ex_old, layout)                     # cabecalho antigo (rollback)
    return bytes(h0) + bytes(h1) + payload

T = 0x0100000000010000
SAVES = {   # id -> bytes
    0x8:  save(extra(T, PROFILE, 1, 0x0100000000019000, 0x3E00000, 0x180000, 10),
               extra(T, PROFILE, 1, 0x0100000000019000, 0x1000000, 0x100000, 9), rng.randbytes(0x23000)),
    0xA:  save(extra(0x0100000000020000, bytes(16), 3, 0x0100000000020000, 0x400000, 0x80000, 5),
               extra(0x0100000000020000, bytes(16), 3, 0x0100000000020000, 0x400000, 0x80000, 4), rng.randbytes(0x9000)),
    0xB:  save(extra(0x0100000000030000, PROFILE, 1, 0x0100000000030000, 0x1000000, 0x100000, 3),
               extra(0x0100000000030000, PROFILE, 1, 0x0100000000030000, 0x1000000, 0x100000, 2), rng.randbytes(0x15000)),
    0xC:  save(extra(0, bytes(16), 0, 0, 0x400000, 0x40000, 1, sysid=0x8000000000000120),
               extra(0, bytes(16), 0, 0, 0x400000, 0x40000, 0, sysid=0x8000000000000120), rng.randbytes(0x4000)),
    0xD:  rng.randbytes(0x9000),                                                   # lixo, sem DISF
    0xE:  save(extra(0x0100000000050000, PROFILE, 1, 0x0100000000050000, 0x400000, 0x80000, 2),
               extra(0x0100000000050000, PROFILE, 1, 0x0100000000050000, 0x400000, 0x80000, 1), rng.randbytes(0x6000), layout=False),
    0x10: save(extra(0x0100000000040000, PROFILE, 1, 0x0100000000040001, 0x800000, 0x80000, 7),
               extra(0x0100000000040000, PROFILE, 1, 0x0100000000040001, 0x800000, 0x80000, 6), rng.randbytes(0x11000)),
}

fs = Fat32()
savedir = Dir(fs); savedir.raw(b".          ", 0x10, 0); savedir.raw(b"..         ", 0x10, 2)
for sid, blob in SAVES.items():
    open(f"{out}/raw/{sid:016x}.bin", "wb").write(blob)
    savedir.add(f"{sid:016x}", 0x20, fs.chain(blob), len(blob))
savedir.add("readme.txt", 0x20, fs.chain(b"nao e save"), 10)
sub = Dir(fs); sub.raw(b".          ", 0x10, 0); sub.raw(b"..         ", 0x10, 2)
savedir.add("00000000000000ff", 0x10, fs.chain(sub.finish()), 0)                    # diretorio com nome de save
save_cl = fs.chain(savedir.finish())

contents = Dir(fs); contents.add("0123456789abcdef0123456789abcdef.nca", 0x20, fs.chain(rng.randbytes(50000)), 50000)
meta = Dir(fs)
root = Dir(fs)
root.add("Contents", 0x10, fs.chain(contents.finish()), 0)
root.add("saveMeta", 0x10, fs.chain(meta.finish()), 0)
root.add("save", 0x10, save_cl, 0)
img = fs.image(root.finish())

# ------------------------------------------------------------------ cifra BIS (AES-XTS, tweak big-endian, setor 0x4000)
keys = [rng.randbytes(32) for _ in range(4)]
wrong = [rng.randbytes(32) for _ in range(4)]
def encrypt(img, key):
    outb = bytearray()
    for i in range(len(img) // 0x4000):
        c = Cipher(algorithms.AES(key), modes.XTS(i.to_bytes(16, "big"))).encryptor()
        outb += c.update(img[i * 0x4000:(i + 1) * 0x4000]) + c.finalize()
    return bytes(outb)
def keyfile(path, ks):
    with open(path, "w") as f:
        f.write("; comentario\nbis_key_source_00 = " + "ab" * 32 + "\n")
        for i, k in enumerate(ks): f.write(f"bis_key_{i:02d} = {k.hex().upper()}\n")
        f.write("header_key = " + "cd" * 32 + "\n")
keyfile(out + "/prod.keys", keys); keyfile(out + "/prod_wrong.keys", wrong)
open(out + "/user_plain.bin", "wb").write(img)
enc = encrypt(img, keys[3])
open(out + "/user_enc.bin", "wb").write(enc)
cuts = [14_000_003, 14_000_003 + 14_000_001]
parts = [enc[:cuts[0]], enc[cuts[0]:cuts[1]], enc[cuts[1]:]]
for i, p in enumerate(parts): open(f"{out}/user_split.bin.{i:02d}", "wb").write(p)
print("fixture ok:", len(img), "bytes,", len(SAVES), "saves")
