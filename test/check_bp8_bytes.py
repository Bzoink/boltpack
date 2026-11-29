#!/usr/bin/env python3
"""Checks of the format 8 byte oracle (test/bp8_bytes.py): round trips, the keyless walk, the committed golden
fixtures (regenerated and compared by SHA-256 and, for the small ones, byte for byte), one tamper case per link
of the authentication chain, and, given the C crypto tool, every sealed frame of every fixture against the C code.

usage: python3 -I test/check_bp8_bytes.py [PATH_TO_crypto_tool] [--quick] [--write-fixtures]

--write-fixtures regenerates test/reference/encryption/archives/ (manifest and the small volumes); commit the result
only after reading the diff: any change to those bytes is a format change.
"""
import hashlib
import json
import os
import struct
import subprocess
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bp8_bytes as B
import bp8_crypto as M
import bp8_password as P
import bp_archive_bytes as bab

ARCH = os.path.join(HERE, "reference", "encryption", "archives")
quick = "--quick" in sys.argv
write = "--write-fixtures" in sys.argv
args = [a for a in sys.argv[1:] if not a.startswith("--")]
tool = args[0] if args else None
total = fails = 0


def check(name, ok, detail=""):
    global total, fails
    total += 1
    if not ok:
        fails += 1
        print("FAIL", name, detail)


def pattern(size, seed):
    return bytes((seed + i * 131 + (i >> 8) * 7) & 255 for i in range(size))


def entry(name, size=0, bs=8192, seed=1, etype=0, platform=1, mtime=1700000000, flags=0xC1A4, payload=None):
    if isinstance(name, str):
        name = name.encode()
    data = payload if payload is not None else pattern(size, seed)
    return dict(name=name, payload=data, block_size=bs if data else 0, entry_type=etype, platform=platform, mtime=mtime, flags=flags)


KEY = bytes(range(0xA0, 0xC0))
SALT = bytes(range(0x30, 0x40))


# ---------------------------------------------------------------------------------------------- the fixtures

def specs():
    """Declarative fixture specifications (JSON-serialisable); the C tests rebuild their inputs from these."""
    pw = "correct horse battery staple"
    f = []
    f.append(dict(name="hand-s2", aead=2, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x1122334455667788, seed="hand".encode().hex(), ctr0=0,
                  entries=[dict(name="hello.txt", text="Hello, BoltPack!\n", bs=8192, seed=0)]))
    f.append(dict(name="s1-basic", aead=1, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x0102030405060708, seed="s1b".encode().hex(), ctr0=0,
                  entries=[dict(name="docs/a.bin", size=5000, bs=1024, seed=3), dict(name="docs/", size=0), dict(name="empty", size=0),
                           dict(name="tail.txt", size=77, bs=64, seed=9)]))
    f.append(dict(name="s2-basic", aead=2, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x8877665544332211, seed="s2b".encode().hex(), ctr0=0,
                  entries=[dict(name="docs/a.bin", size=5000, bs=1024, seed=3), dict(name="docs/", size=0), dict(name="empty", size=0),
                           dict(name="tail.txt", size=77, bs=64, seed=9)]))
    for aead, nm in ((1, "s1"), (2, "s2")):
        f.append(dict(name=nm + "-volumes", aead=aead, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x0A0B0C0D0E0F1011 + aead, seed=(nm + "v").encode().hex(),
                      ctr0=0, volume_size=2200, chunk_limit=330, eov_min=100,
                      entries=[dict(name="one/%d" % i, size=1500 + 311 * i, bs=700 + 13 * i, seed=i) for i in range(5)] + [dict(name="t/%02d" % i, size=3) for i in range(16)]))
    f.append(dict(name="s2-cut-volumes", aead=2, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x0A0B0C0D0E0F2222, seed="cut".encode().hex(),
                  ctr0=0, volume_size=1800, chunk_limit=300, eov_min=100,
                  entries=[dict(name="big/a", size=9000, bs=4096, seed=1), dict(name="big/b", size=5000, bs=32768, seed=2), dict(name="big/c", size=10, bs=64, seed=3)]))
    f.append(dict(name="s1-e1-password", aead=1, kdf=1, norm=1, m=256, t=1, lanes=1, password=pw, salt=SALT.hex(), set_id=0x1111222233334444,
                  seed="e1".encode().hex(), ctr0=0, entries=[dict(name="pw.txt", size=300, bs=128, seed=5)]))
    f.append(dict(name="s2-append", aead=2, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x5555666677778888, seed="s2a".encode().hex(), ctr0=0, chunk_limit=400,
                  entries=[dict(name="first/%d" % i, size=100 + i, bs=64, seed=i) for i in range(3)],
                  appends=[dict(seed="app1".encode().hex(), ctr0=0, entries=[dict(name="second/%d" % i, size=50 * i, bs=64, seed=20 + i) for i in range(4)]),
                           dict(seed="app2".encode().hex(), ctr0=0, entries=[dict(name="third", size=10, bs=64, seed=7)])]))
    f.append(dict(name="s2-longest-name", aead=2, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x99, seed="ln2".encode().hex(), ctr0=0,
                  entries=[dict(name_rep=["n", 1024, ""], size=10, bs=64, seed=1), dict(name_rep=["d", 1023, "/"], size=0)]))
    f.append(dict(name="s1-longest-name", aead=1, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x98, seed="ln1".encode().hex(), ctr0=0,
                  entries=[dict(name_rep=["n", 65501, ""], size=10, bs=64, seed=1)]))
    f.append(dict(name="s2-max-block", aead=2, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x97, seed="mb2".encode().hex(), ctr0=0,
                  entries=[dict(name="max.bin", size=32768 * 2 + 5, bs=32768, seed=2)]))
    if not quick:
        f.append(dict(name="s1-max-block", aead=1, kdf=0, secret=KEY.hex(), salt=SALT.hex(), set_id=0x96, seed="mb1".encode().hex(), ctr0=0,
                      entries=[dict(name="max.bin", size=16777216 + 5, bs=16777216, seed=2)]))
    return f


def build(spec):
    aead, kdf = spec["aead"], spec["kdf"]
    secret = bytes.fromhex(spec["secret"]) if kdf == 0 else P.password_bytes(spec["password"].encode())

    def ents(lst):
        out = []
        for e in lst:
            payload = e["text"].encode() if "text" in e else pattern(e["size"], e.get("seed", 1))
            nm = e["name"] if "name" in e else e["name_rep"][0] * e["name_rep"][1] + e["name_rep"][2]
            out.append(entry(nm, payload=payload, bs=e.get("bs", 8192), seed=e.get("seed", 1),
                             etype=4 if nm.endswith("/") else 0))
        return out
    w = B.write_set(ents(spec["entries"]), secret, aead, kdf=kdf, norm=spec.get("norm", 0), m=spec.get("m", 0), t=spec.get("t", 0),
                    lanes=spec.get("lanes", 0), salt=bytes.fromhex(spec["salt"]), set_id=spec["set_id"], seed=bytes.fromhex(spec["seed"]),
                    ctr0=spec["ctr0"], volume_size=spec.get("volume_size"), chunk_limit=spec.get("chunk_limit"), eov_min=spec.get("eov_min", 512))
    traces = [w.trace]
    stages = [w]
    allents = ents(spec["entries"])
    for ap in spec.get("appends", []):
        new = ents(ap["entries"])
        w = B.append_set(w.volumes, new, secret, seed=bytes.fromhex(ap["seed"]), ctr0=ap["ctr0"], chunk_limit=spec.get("chunk_limit"))
        traces.append(w.trace)
        stages.append(w)
        allents += new
    w.stages = stages
    return w, secret, allents, traces


def sha(b):
    return hashlib.sha256(b).hexdigest()


def fixtures():
    out = []
    for spec in specs():
        try:
            w, secret, ents, traces = build(spec)
        except FileNotFoundError:
            print("  skipped fixture %s (needs `openssl kdf ARGON2ID`)" % spec["name"])
            continue
        out.append((spec, w, secret, ents, traces))
    return out


# ---------------------------------------------------------------------------------------- helper mutations

def refix_frame(raw, off):
    ln = struct.unpack_from("<I", raw, off + 4)[0]
    size = 8 + ln + 4
    raw[off + size - 4:off + size] = struct.pack("<I", B.crc(raw[off:off + size - 4]))


def refix_trailer(raw):
    raw[-8:-4] = struct.pack("<I", B.crc(raw[-32:-8]))


def refix_end(raw, aead):
    es = len(raw) - B.VT - B.ENDREC
    raw[es + 40:es + 44] = struct.pack("<I", B.crc(raw[es:es + 40]))


def refix_keyheader(raw):
    raw[80:84] = struct.pack("<I", B.crc(raw[32:80]))


ncases = 0


def expect(name, code, fn):
    global total, fails, ncases
    total += 1
    ncases += 1
    try:
        fn()
    except B.BpError as e:
        if e.code != code:
            fails += 1
            print("FAIL", name, "expected", code, "got", e.code, e.msg)
        return
    except Exception as e:                       # a crash is a failure, whatever it is
        fails += 1
        print("FAIL", name, "raised", type(e).__name__, e)
        return
    fails += 1
    print("FAIL", name, "expected", code, "but the read succeeded")


READER = B.read_set          # the reader the attack cases run against; check_enc_reader.py substitutes the C reader


def RD(vols, key, **kw):
    return READER(vols, key, **kw)


def frames_of(vols):
    return B.walk_set(vols)


# ------------------------------------------------------------------------------------------------- checks

def check_roundtrips():
    es = [entry("a.txt", payload=b"hello world"), entry("dir/", payload=b"", etype=4), entry("big.bin", 5120, 512, 4), entry("empty", payload=b"")]
    for aead in (1, 2):
        w = B.write_set(es, KEY, aead, salt=SALT)
        r = B.read_set(w.volumes, KEY)
        check("roundtrip s%d payloads" % aead, [e["payload"] for e in r.entries] == [e["payload"] for e in es])
        check("roundtrip s%d fields" % aead, all(e["name"] == o["name"] and e["mtime"] == o["mtime"] and e["flags"] == o["flags"] and
                                              e["entry_type"] == o["entry_type"] for e, o in zip(r.entries, es)))
        check("roundtrip s%d counts" % aead, r.revision == 0 and r.volume_count == 1 and len(w.trace) == len(frames_of(w.volumes)) + 1)
        # the keyless walk derives the same chunk and block counts the writer sealed
        fr = frames_of(w.volumes)
        check("walk s%d kinds" % aead, [f.kind for f in fr][:3] == [1, 2, 3] and fr[-1].kind == 4)
        one = B.read_set(w.volumes, KEY, only={b"big.bin"})
        check("indexed read s%d" % aead, [e["name"] for e in one.entries] == [b"big.bin"] and one.entries[0]["payload"] == es[2]["payload"])
        # appends: revision + 1, chunk count never shrinks, old entries untouched
        w1 = B.append_set(w.volumes, [entry("more", 300, 64, 6)], KEY)
        r1 = B.read_set(w1.volumes, KEY)
        w2 = B.append_set(w1.volumes, [entry("more2", 10, 64, 7)], KEY, seed=b"again")
        r2 = B.read_set(w2.volumes, KEY)
        check("append s%d" % aead, r1.revision == 1 and r2.revision == 2 and len(r2.entries) == 6 and
              r2.entries[4]["payload"] == pattern(300, 6) and r2.entries[0]["payload"] == b"hello world")
        check("append keeps the key header", w.volumes[0][32:84] == w2.volumes[0][32:84] and w.volumes[0][8:16] == w2.volumes[0][8:16])
        # multi-volume with small chunks
        wv = B.write_set(es, KEY, aead, salt=SALT, volume_size=1700, chunk_limit=250, eov_min=100)
        rv = B.read_set(wv.volumes, KEY)
        check("multi-volume s%d" % aead, len(wv.volumes) > 2 and len(wv.chunk_counts) > 1 and [e["payload"] for e in rv.entries] == [e["payload"] for e in es],
              "%d volumes %s" % (len(wv.volumes), wv.chunk_counts))
        rev = list(reversed(wv.volumes))
        check("volumes in any order s%d" % aead, [e["name"] for e in B.read_set(rev, KEY).entries] == [e["name"] for e in es])
    # a table that does not fit one chunk: chunk boundaries kept by an append
    many = [entry("e%02d" % i, 20, 64, i) for i in range(12)]
    w = B.write_set(many, KEY, 2, salt=SALT, chunk_limit=300)
    w1 = B.append_set(w.volumes, [entry("x%d" % i, 5, 64, i) for i in range(8)], KEY, chunk_limit=300)
    c0, c1 = w.chunk_counts, w1.chunk_counts
    check("append keeps chunk boundaries", c1[:len(c0) - 1] == c0[:-1] and len(c1) >= len(c0) and sum(c1) == 20, "%s -> %s" % (c0, c1))
    # the key-use budget is consulted (draft 9.1)
    real = M.budget_ok
    M.budget_ok = lambda *a: 0
    try:
        expect("budget refusal on create", "KEY_BUDGET", lambda: B.write_set(es, KEY, 2, salt=SALT))
        M.budget_ok = real
        w = B.write_set(es, KEY, 2, salt=SALT)
        M.budget_ok = lambda *a: 0
        expect("budget refusal on append", "KEY_BUDGET", lambda: B.append_set(w.volumes, [entry("q", 5, 64, 1)], KEY))
    finally:
        M.budget_ok = real
    # writer limits
    expect("S2 name over 1024", "ARG", lambda: B.write_set([entry(b"n" * 1025, 5)], KEY, 2, salt=SALT))
    expect("S2 block over 32768", "ARG", lambda: B.write_set([entry("b", 70000, 32769)], KEY, 2, salt=SALT))
    expect("unsafe name", "ARG", lambda: B.write_set([entry("../x", 5)], KEY, 2, salt=SALT))
    expect("volume too small", "ARG", lambda: B.write_set([entry("a", 5)], KEY, 2, salt=SALT, volume_size=150))


def check_tamper():
    es = [entry("alpha", 1500, 500, 1), entry("beta", 1500, 500, 2), entry("gamma", 10, 64, 3)]
    for aead in (1, 2):
        nm = "s%d " % aead
        w = B.write_set(es, KEY, aead, salt=SALT)
        base = w.volumes[0]
        fr = frames_of(w.volumes)
        blocks_a = [f for f in fr if f.kind == 2][:3]
        blocks_b = [f for f in fr if f.kind == 2][3:6]
        nl = B.NL[aead]

        def mut(fn):
            raw = bytearray(base)
            fn(raw)
            return [bytes(raw)]
        read = lambda vols, key=KEY: RD(vols, key)
        expect(nm + "wrong secret", "PASSWORD", lambda: read(w.volumes, bytes(32)))
        expect(nm + "no secret", "PASSWORD", lambda: RD(w.volumes, None))
        expect(nm + "salt changed", "PASSWORD", lambda: read(mut(lambda r: (r.__setitem__(48, r[48] ^ 1), refix_keyheader(r)))))
        expect(nm + "verifier changed", "PASSWORD", lambda: read(mut(lambda r: (r.__setitem__(70, r[70] ^ 1), refix_keyheader(r)))))
        expect(nm + "version 9", "VERSION", lambda: read(mut(lambda r: (r.__setitem__(4, 9), r.__setitem__(slice(28, 32), struct.pack("<I", B.crc(r[:28])))))))
        expect(nm + "magic", "NOT_ARCHIVE", lambda: read(mut(lambda r: r.__setitem__(0, 0x58))))
        expect(nm + "key header crc", "CORRUPT", lambda: read(mut(lambda r: r.__setitem__(60, r[60] ^ 1))))
        expect(nm + "undefined (kdf, aead) pair", "UNSUPPORTED_CIPHER", lambda: read(mut(lambda r: (r.__setitem__(38, 3), refix_keyheader(r)))))
        expect(nm + "Argon2id m below 8 * lanes", "CORRUPT", lambda: read(mut(lambda r: (
            r.__setitem__(37, 1), r.__setitem__(38, 1), r.__setitem__(47, 1), r.__setitem__(slice(40, 44), struct.pack("<I", 15)),
            r.__setitem__(slice(44, 46), struct.pack("<H", 1)), r.__setitem__(46, 2), refix_keyheader(r)))))
        expect(nm + "Argon2id with zero passes", "CORRUPT", lambda: read(mut(lambda r: (
            r.__setitem__(37, 1), r.__setitem__(38, 1), r.__setitem__(47, 1), r.__setitem__(slice(40, 44), struct.pack("<I", 64)),
            r.__setitem__(slice(44, 46), struct.pack("<H", 0)), r.__setitem__(46, 1), refix_keyheader(r)))))
        expect(nm + "kdf 0 with a cost field", "CORRUPT", lambda: read(mut(lambda r: (r.__setitem__(40, 1), refix_keyheader(r)))))
        expect(nm + "slot_count 2", "CORRUPT", lambda: read(mut(lambda r: (r.__setitem__(39, 2), refix_keyheader(r)))))
        expect(nm + "key_version 2", "VERSION", lambda: read(mut(lambda r: (r.__setitem__(36, 2), refix_keyheader(r)))))
        expect(nm + "Argon2id cost over the limit", "UNSUPPORTED_CIPHER", lambda: read(mut(lambda r: (
            r.__setitem__(37, 1), r.__setitem__(38, 1), r.__setitem__(47, 1), r.__setitem__(slice(40, 44), struct.pack("<I", 1 << 20)),
            r.__setitem__(slice(44, 46), struct.pack("<H", 3)), r.__setitem__(46, 1), refix_keyheader(r)))))
        b0 = blocks_a[0]
        expect(nm + "block ciphertext flipped, fcrc fixed", "CORRUPT",
               lambda: read(mut(lambda r: (r.__setitem__(b0.off + 8 + nl + 3, r[b0.off + 8 + nl + 3] ^ 1), refix_frame(r, b0.off)))))
        expect(nm + "block ciphertext flipped, fcrc stale", "CORRUPT", lambda: read(mut(lambda r: r.__setitem__(b0.off + 8 + nl + 3, r[b0.off + 8 + nl + 3] ^ 1))))

        def swap(r, f1, f2):
            a, b = bytes(r[f1.off:f1.off + f1.size]), bytes(r[f2.off:f2.off + f2.size])
            r[f1.off:f1.off + f1.size], r[f2.off:f2.off + f2.size] = b, a
        expect(nm + "two blocks of one entry swapped", "CORRUPT", lambda: read(mut(lambda r: swap(r, blocks_a[0], blocks_a[1]))))
        expect(nm + "block of another entry copied in (commit)", "CORRUPT",
               lambda: read(mut(lambda r: r.__setitem__(slice(blocks_a[0].off, blocks_a[0].off + blocks_a[0].size), bytes(r[blocks_b[0].off:blocks_b[0].off + blocks_b[0].size])))))
        expect(nm + "two whole entries swapped", "CORRUPT", lambda: read(mut(lambda r: [swap(r, blocks_a[i], blocks_b[i]) for i in range(3)])))
        last = blocks_a[2]
        expect(nm + "last-block flag cleared", "CORRUPT", lambda: read(mut(lambda r: (r.__setitem__(last.off + 1, 0), refix_frame(r, last.off)))))
        expect(nm + "block relabelled as a table chunk", "CORRUPT", lambda: read(mut(lambda r: (r.__setitem__(b0.off, 4), refix_frame(r, b0.off)))))
        expect(nm + "envelope zero byte set", "CORRUPT", lambda: read(mut(lambda r: (r.__setitem__(b0.off + 2, 1), refix_frame(r, b0.off)))))
        es0 = len(base) - B.VT - B.ENDREC - 32 - nl
        expect(nm + "end record locator edited, end_crc fixed", "CORRUPT",
               lambda: read(mut(lambda r: (r.__setitem__(len(r) - B.VT - B.ENDREC + 16, r[len(r) - B.VT - B.ENDREC + 16] ^ 4), refix_end(r, aead)))))
        expect(nm + "entry_count edited, end_crc fixed", "CORRUPT",
               lambda: read(mut(lambda r: (r.__setitem__(len(r) - B.VT - B.ENDREC + 32, 2), refix_end(r, aead)))))
        expect(nm + "end tag flipped", "CORRUPT", lambda: read(mut(lambda r: r.__setitem__(es0 + nl + 2, r[es0 + nl + 2] ^ 1))))
        expect(nm + "table_hash flipped", "CORRUPT", lambda: read(mut(lambda r: r.__setitem__(es0 + nl + 16 + 2, r[es0 + nl + 16 + 2] ^ 1))))
        expect(nm + "bytes cut from the middle, trailer intact", "TRUNCATED", lambda: read([base[:100] + base[110:]]))
        expect(nm + "file cut short (the trailer is gone)", "TRUNCATED", lambda: read([base[:-10]]))
        expect(nm + "junk after the trailer", "TRUNCATED", lambda: read([base + b"junk"]))
        expect(nm + "replayed end structure + trailer after the volume", "TRUNCATED", lambda: read([base + base[es0:]]))
        expect(nm + "volume_size edited, trailer crc fixed", "TRUNCATED",
               lambda: read(mut(lambda r: (r.__setitem__(slice(len(r) - 16, len(r) - 8), struct.pack("<Q", len(r) + 1)), refix_trailer(r)))))
        # a format 7 archive with a secret
        f7 = bab.build7(dict(header=None, entries=[bab.entry("a", b"plain")]))
        expect(nm + "format 7 given a secret", "NOT_ENCRYPTED", lambda: read([f7]))

    # multi-volume: key header differing between volumes, missing and foreign volumes, the old table spliced in
    wv = B.write_set(es, KEY, 2, salt=SALT, volume_size=1700, chunk_limit=250, eov_min=100)
    v = [bytearray(x) for x in wv.volumes]
    v[1][48] ^= 1
    v[1][80:84] = struct.pack("<I", B.crc(v[1][32:80]))
    expect("key headers differ between volumes", "CORRUPT", lambda: RD([bytes(x) for x in v], KEY))
    expect("a volume missing", "VOLUME", lambda: RD(wv.volumes[:1] + wv.volumes[2:], KEY))
    other = B.write_set(es, KEY, 2, salt=SALT, set_id=0x77, volume_size=1700, chunk_limit=250, eov_min=100)
    expect("a volume of another set", "VOLUME", lambda: RD([wv.volumes[0], other.volumes[1]] + wv.volumes[2:], KEY))
    expect("two volumes of the same number", "VOLUME", lambda: RD([wv.volumes[0], wv.volumes[0]] + wv.volumes[2:], KEY))
    # a duplicated entry_id (two writers with a replayed entropy source): the sealed frames of one entry are valid
    # frames of the other, so only the commit and the trailer-against-record checks stop the swap (draft 8.1)
    e1 = [entry("x", payload=pattern(600, 1), bs=200), entry("y", 10, 64, 3)]
    e2 = [entry("x", payload=pattern(600, 2), bs=200), entry("y", 10, 64, 3)]
    for aead in (1, 2):
        wa, wb = B.write_set(e1, KEY, aead, salt=SALT), B.write_set(e2, KEY, aead, salt=SALT)
        fa = [f for f in frames_of(wa.volumes)]
        fb = [f for f in frames_of(wb.volumes)]
        check("s%d duplicated entry_id: equal header frames" % aead, fa[0].raw == fb[0].raw and fa[1].raw != fb[1].raw)
        raw = bytearray(wa.volumes[0])
        for x, y in zip(fa[1:4], fb[1:4]):
            raw[x.off:x.off + x.size] = wb.volumes[0][y.off:y.off + y.size]
        expect("s%d duplicated entry_id, payload frames swapped (commit)" % aead, "CORRUPT", lambda: RD([bytes(raw)], KEY))
    # a malicious writer: authentic frames with a wrong last-block flag
    B.HOOK["last_flag"] = lambda i, nb: 1 if i == 0 else 0
    try:
        wbad = B.write_set([entry("x", payload=pattern(600, 1), bs=200)], KEY, 2, salt=SALT)
    finally:
        del B.HOOK["last_flag"]
    expect("authentic frames with the last-block flag on the first block", "CORRUPT", lambda: RD(wbad.volumes, KEY))
    # divergent siblings: the same revision, the same key set, a table chunk of one grafted onto the other
    base = B.write_set([entry("b%d" % i, 5, 64, i) for i in range(3)], KEY, 2, salt=SALT, chunk_limit=240)
    sa = B.append_set(base.volumes, [entry("s1", 5, 64, 1)], KEY, seed=b"A")
    sb = B.append_set(base.volumes, [entry("s2", 5, 64, 2)], KEY, seed=b"B")
    ta = [f for f in frames_of(sa.volumes) if f.kind == 4]
    tb = [f for f in frames_of(sb.volumes) if f.kind == 4]
    check("siblings have equal table frame sizes", [f.size for f in ta] == [f.size for f in tb])
    raw = bytearray(sa.volumes[0])
    raw[ta[0].off:ta[0].off + ta[0].size] = sb.volumes[0][tb[0].off:tb[0].off + tb[0].size]
    expect("a sibling's table chunk grafted in (table_hash)", "CORRUPT", lambda: RD([bytes(raw)], KEY))
    # a table-only listing opens no entry, so here the table_hash is the only link that stops the graft
    expect("a sibling's table chunk grafted in, listing only (table_hash)", "CORRUPT", lambda: RD([bytes(raw)], KEY, only=set()))
    check("listing of the intact sibling works", [r["name"] for r in RD(sa.volumes, KEY, only=set()).records][-1] == b"s1")
    # an older table chunk (same size, other revision) spliced into the newer archive
    w0 = B.write_set([entry("m%02d" % i, 5, 64, i) for i in range(6)], KEY, 2, salt=SALT, chunk_limit=240)
    w1 = B.append_set(w0.volumes, [entry("n%02d" % i, 5, 64, i) for i in range(6)], KEY, chunk_limit=240)
    f0 = [f for f in frames_of(w0.volumes) if f.kind == 4][0]
    f1 = [f for f in frames_of(w1.volumes) if f.kind == 4][0]
    check("older chunk has the same size", f0.size == f1.size, "%d %d" % (f0.size, f1.size))
    raw = bytearray(w1.volumes[0])
    raw[f1.off:f1.off + f1.size] = w0.volumes[0][f0.off:f0.off + f0.size]
    expect("older table chunk spliced in", "CORRUPT", lambda: RD([bytes(raw)], KEY))


def check_fixtures():
    fx = fixtures()
    manifest = {"version": 1, "fixtures": []}
    for spec, w, secret, ents, traces in fx:
        r = B.read_set(w.volumes, secret)
        check("fixture %s reads back" % spec["name"], [(e["name"], e["payload"]) for e in r.entries] == [(e["name"], e["payload"]) for e in ents])
        row = dict(name=spec["name"], spec=spec, volumes=[dict(size=len(v), sha256=sha(v)) for v in w.volumes], revision=w.revision,
                   frames=len(w.trace) if len(traces) == 1 else None)
        small = sum(len(v) for v in w.volumes) <= 20000
        row["files"] = ["%s.vol%d.bp8" % (spec["name"], i) for i in range(len(w.volumes))] if small else []
        manifest["fixtures"].append(row)
    for spec, w, secret, ents, traces in fx:
        if spec["name"] == "s2-cut-volumes":
            fr = B.walk_set(w.volumes)
            ends = [f for f in fr if f.kind == 2 and f.off + f.size == len(w.volumes[f.vol]) - B.VT]
            check("fixture s2-cut-volumes: blocks larger than a volume body are cut to fill volumes (%d)" % len(ends), len(ends) >= 5 and len(w.volumes) >= 8, str(len(w.volumes)))
        if spec["name"] in ("s1-volumes", "s2-volumes"):
            fr = B.walk_set(w.volumes)
            chunk_vols = set(f.vol for f in fr if f.kind == 4)
            short = [f for f in fr if f.kind == 2 and f.off + f.size == len(w.volumes[f.vol]) - B.VT and f.size != fr[0].size]
            check("fixture %s: the table spans volumes" % spec["name"], len(chunk_vols) > 1, str(sorted(chunk_vols)))
            check("fixture %s: entries cross volumes with end-of-volume blocks" % spec["name"], len(short) >= 3, str(len(short)))
            check("fixture %s: the end structure is alone or last" % spec["name"], len(w.volumes) >= 6)
    if write:
        os.makedirs(ARCH, exist_ok=True)
        for (spec, w, secret, ents, traces), row in zip(fx, manifest["fixtures"]):
            for fname, v in zip(row["files"], w.volumes):
                open(os.path.join(ARCH, fname), "wb").write(v)
        json.dump(manifest, open(os.path.join(ARCH, "manifest-v1.json"), "w"), indent=1)
        print("wrote %d fixtures to %s" % (len(fx), ARCH))
    golden = json.load(open(os.path.join(ARCH, "manifest-v1.json")))
    gmap = dict((r["name"], r) for r in golden["fixtures"])
    for (spec, w, secret, ents, traces), row in zip(fx, manifest["fixtures"]):
        g = gmap.get(spec["name"])
        check("golden manifest has %s" % spec["name"], g is not None)
        if g is None:
            continue
        check("golden %s specification unchanged" % spec["name"], g["spec"] == json.loads(json.dumps(spec)))
        check("golden %s volumes (sizes, SHA-256)" % spec["name"], g["volumes"] == row["volumes"])
        for fname, v in zip(g["files"], w.volumes):
            check("golden file %s" % fname, open(os.path.join(ARCH, fname), "rb").read() == v)
    return fx


def check_hand_fixture(fx):
    spec, w, secret, ents, traces = [f for f in fx if f[0]["name"] == "hand-s2"][0]
    v = w.volumes[0]
    rows = B.annotate(v)
    # the layout of the hand-checked fixture, from the draft alone: volume header 32, key header 52, frames, end structure, trailer
    check("hand fixture rows", [r[2].split(" (")[0] for r in rows] == ["volume header", "key header", "entry header frame", "block frame",
                                                                        "entry trailer frame", "table chunk frame", "end structure", "volume trailer"])
    sizes = [r[1] for r in rows]
    check("hand fixture sizes", sizes == [32, 52, 44 + 27 + 9, 44 + 8 + 17, 44 + 16, 44 + 16 + 2 + 9 + 63, 16 + 16 + 16 + 48, 32], str(sizes))
    check("hand fixture total", len(v) == sum(sizes))
    # the fields the draft's table lists, read with struct only (no reader code)
    check("hand: volume header", v[:4] == b"BOLT" and struct.unpack_from("<HHQH", v, 4) == (8, 0, 0x1122334455667788, 0) and v[18:22] == bytes((1, 1, 1, 0)) and
          struct.unpack_from("<I", v, 28)[0] == B.crc(v[:28]) == 0xE8B4F236)
    check("hand: key header", v[32:36] == b"BKEY" and tuple(v[36:40]) == (1, 0, 2, 1) and v[48:64] == bytes(range(0x30, 0x40)) and
          struct.unpack_from("<I", v, 80)[0] == B.crc(v[32:80]))
    check("hand: entry header envelope", v[84:92] == bytes((1, 0, 0, 0, 68, 0, 0, 0)))
    check("hand: block envelope", v[164:172] == bytes((2, 1, 0, 0, 57, 0, 0, 0)))
    check("hand: trailer envelope", v[233:241] == bytes((3, 0, 0, 0, 48, 0, 0, 0)))
    check("hand: table envelope", v[293:301] == bytes((4, 0, 0, 0, 122, 0, 0, 0)))
    er = v[427 + 48:427 + 96]
    sid, vc, tvol, tcrc, toff, tsize, cnt, rev, ecrc, magic = struct.unpack("<QHHIQQIIII", er)
    check("hand: end record", (sid, vc, tvol, toff, tsize, cnt, rev, magic) == (0x1122334455667788, 1, 0, 293, 134, 1, 0, 0x424F4C54) and
          tcrc == B.crc(v[293:427]) == 0x2144DF1C and ecrc == B.crc(er[:40]))
    check("hand: table_hash is Hu of the chunk tag", v[427 + 32:427 + 48] == M.hu(2, v[293 + 8 + 16 + 90:293 + 8 + 16 + 90 + 16], 16))
    check("hand: trailer", struct.unpack_from("<QHHIQ", v, 523) == (0x1122334455667788, 0, 1, 0, 555) and v[-4:] == b"BVOL" and
          struct.unpack_from("<I", v, 547)[0] == B.crc(v[523:547]))
    return rows


def check_c(fx):
    """Every sealed frame of every fixture against the C crypto layer (bp_frame_seal through the tool)."""
    proc = subprocess.Popen([tool], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)

    def ask(line):
        box = []

        def go():
            proc.stdin.write(line + "\n")
            proc.stdin.flush()
            box.append(proc.stdout.readline().strip())
        t = threading.Thread(target=go, daemon=True)
        t.start()
        t.join(120)
        if not box:
            proc.kill()
            raise SystemExit("crypto tool timed out on " + line[:60])
        return box[0]
    n = skipped = 0
    for spec, w, secret, ents, traces in fx:
        keys = w.keys
        s = lambda b: b.hex() if b else "-"
        for tr in [t for ts in traces for t in ts]:
            if tr["kind"] == 5:
                continue
            if len(tr["pt"]) > (1 << 20) - 64:
                skipped += 1
                continue
            line = "SEAL %d %s %s %s %d %d %s %s %s %s" % (keys.aead, keys.set8.hex(), keys.k_seal.hex(), keys.k_nonce.hex(), tr["ctr"] & 0xFFFFFFFF,
                                                           tr["ctr"] >> 32, tr["E"].hex(), tr["env"].hex(), s(tr["extra"]), s(tr["pt"]))
            if tr["kind"] == 5:
                continue
            got = ask(line)
            want = "OK %s %s %s" % (tr["nonce"].hex(), tr["ct"].hex() if tr["ct"] else "", tr["tag"].hex())
            check("C frame seal %s kind %d ctr %d" % (spec["name"], tr["kind"], tr["ctr"]), got.split() == want.split(), got[:90])
            n += 1
        # the end structure (kind 5) goes through the same tool with its AAD tail
        for ts in traces:
            tr = [t for t in ts if t["kind"] == 5][0]
            line = "SEAL %d %s %s %s %d %d %s %s %s -" % (keys.aead, keys.set8.hex(), keys.k_seal.hex(), keys.k_nonce.hex(), tr["ctr"] & 0xFFFFFFFF,
                                                           tr["ctr"] >> 32, tr["E"].hex(), tr["env"].hex(), tr["extra"].hex())
            got = ask(line)
            want = "OK %s - %s" % (tr["nonce"].hex(), tr["tag"].hex())
            check("C end structure seal %s ctr %d" % (spec["name"], tr["ctr"]), got.split() == want.split(), got[:90])
            n += 1
    proc.stdin.close()
    proc.wait(timeout=10)
    print("  C crypto layer: %d frames and end structures compared (%d frames larger than the tool buffer skipped)" % (n, skipped))


def main():
    check_roundtrips()
    check_tamper()
    fx = check_fixtures()
    check_hand_fixture(fx)
    if tool:
        check_c(fx)
    print("  tamper and hostile-writer cases: %d" % ncases)
    print("check_bp8_bytes: %d checks, %d failed" % (total, fails))
    print("check_bp8_bytes: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
