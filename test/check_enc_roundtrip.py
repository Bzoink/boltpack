#!/usr/bin/env python3
"""Round trip of compressed entries through the C format 8 writer and reader (both built with the codecs,
-DBP_ENC_CODECS).  The Python oracle stores blocks only, so it cannot produce these archives; it verifies the
framing, the tags, the commits and the table of what the C writer wrote (compressed_ok), the C reader decodes
the payloads, and the sizes show that compression happened for compressible data and that incompressible data
falls back to raw blocks.

usage: python3 -I test/check_enc_roundtrip.py PATH_TO_enc_write_tool PATH_TO_enc_tool
"""
import os
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bp8_bytes as B
import check_bp8_bytes as C
import check_enc_writer as W     # the entry and tool helpers (it reads its tool paths from argv itself)

wtool, rtool = sys.argv[1], sys.argv[2]
W.wtool, W.rtool = wtool, rtool
total = fails = 0


def check(name, ok, detail=""):
    global total, fails
    total += 1
    if not ok:
        fails += 1
        print("FAIL", name, detail)


PHRASE = b"BoltPack seals every block of the archive with an authenticated cipher. "


def xorshift_bytes(x, n):
    out = bytearray()
    for _ in range(n):
        x ^= (x << 13) & 0xFFFFFFFF
        x ^= x >> 17
        x ^= (x << 5) & 0xFFFFFFFF
        out.append(x & 255)
    return bytes(out), x


def payload(kind, size, seed, bs=0):
    if kind in ("rep", "mix"):
        r, x = xorshift_bytes((seed * 2654435761 + 1) & 0xFFFFFFFF, bs)
        out = bytearray()
        for k in range(size):
            j = k // bs
            if kind == "mix" and j % 3 == 1:
                b, x = xorshift_bytes(x, 1)
                out.append(b[0])
            else:
                out.append(r[k % bs])
        return bytes(out)
    if kind == "text":
        return bytes(ord("#") if k % 997 == 0 else PHRASE[(k + seed) % len(PHRASE)] for k in range(size))
    if kind == "rand":
        x = (seed * 2654435761 + 1) & 0xFFFFFFFF
        out = bytearray()
        for _ in range(size):
            x ^= (x << 13) & 0xFFFFFFFF
            x ^= x >> 17
            x ^= (x << 5) & 0xFFFFFFFF
            out.append(x & 255)
        return bytes(out)
    return C.pattern(size, seed)


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, timeout=300)
    return r.stdout.decode().splitlines()


def status(lines):
    st = [l for l in lines if l.startswith("STATUS")]
    return st[-1].split()[1] if st else "NOSTATUS"


def case(aead, method, volume_size):
    ents = [dict(name="t/text", kind="text", size=21000, bs=4096, seed=1), dict(name="t/random", kind="rand", size=9000, bs=4096, seed=7),
            dict(name="t/small", kind="text", size=100, bs=64, seed=3), dict(name="t/empty", size=0), dict(name="t/dir/", size=0),
            dict(name="t/tail", kind="rand", size=5000, bs=1500, seed=11), dict(name="t/text2", kind="text", size=7000, bs=2048, seed=5),
            dict(name="t/rep", kind="rep", size=6 * 3000 + 700, bs=3000, seed=13),      # one random block, over and over
            dict(name="t/mix", kind="mix", size=10 * 2000 + 333, bs=2000, seed=17)]    # blocks 1, 4, 7 random, the rest repeat block 0
    label = "s%d method %d %s" % (aead, method, "multi-volume" if volume_size else "single volume")
    with tempfile.TemporaryDirectory(prefix="encrt_") as d:
        out = os.path.join(d, "out.bp8")
        cmd = [wtool, out, "--aead", str(aead), "--kdf", "0", "--secret", C.KEY.hex(), "--no-hook", "--creator", "1,1,1,0", "--method", str(method)]
        if volume_size:
            cmd += ["--volume-size", str(volume_size), "--eov-min", "100", "--chunk-limit", "400"]
        cmd += W.entry_args(None, ents)
        st = status(run(cmd))
        check(label + ": writer status", st == "OK", st)
        if st != "OK":
            return
        if volume_size:
            files, k = [], 0
            while os.path.exists("%s.vol%d" % (out, k)):
                files.append("%s.vol%d" % (out, k))
                k += 1
        else:
            files = [out]
        vols = [open(f, "rb").read() for f in files]
        if volume_size:
            check(label + ": several volumes (%d)" % len(vols), len(vols) >= 4, str(len(vols)))
        rd = [rtool, "extract", C.KEY.hex()] + files
        lines = run(rd)
        check(label + ": reader status", status(lines) == "OK", status(lines))
        want = [(e["name"].encode(), payload(e.get("kind", "pattern"), e["size"], e.get("seed", 1), e.get("bs", 0))) for e in ents]
        got = [l.split() for l in lines if l.startswith("DATA")]
        ok = len(got) == len(want)
        for g, (nm, data) in zip(got, want):
            ok = ok and bytes.fromhex(g[1]) == nm and int(g[2]) == len(data) and int(g[3]) == zlib.crc32(data) & 0xFFFFFFFF and g[4] == "OK"
        check(label + ": every payload decodes to the original (length and CRC-32)", ok)
        lt = run([rtool, "test", C.KEY.hex()] + files)
        check(label + ": test mode", status(lt) == "OK" and all(l.split()[2] == "OK" for l in lt if l.startswith("TEST")), status(lt))
        # sizes: compressible data shrinks, incompressible data does not
        ls = {bytes.fromhex(l.split()[1]): (int(l.split()[2]), int(l.split()[3])) for l in run([rtool, "list", C.KEY.hex()] + files) if l.startswith("ENTRY")}
        o, c = ls[b"t/text"]
        check(label + ": compressible text shrinks (%d -> %d)" % (o, c), c < o // 2, "%d %d" % (o, c))
        o, c = ls[b"t/random"]
        check(label + ": random data is stored raw (%d -> %d)" % (o, c), c > o, "%d %d" % (o, c))
        # Fluff keeps a history across the blocks of an entry, so a repeated block costs almost nothing there; the other
        # codecs compress every block alone, so the random block repeated is stored again each time
        o, c = ls[b"t/rep"]
        if method == 3:
            check(label + ": a repeated block refers back across blocks (%d -> %d)" % (o, c), c < o // 3, "%d %d" % (o, c))
        else:
            check(label + ": a repeated random block is stored each time (%d -> %d)" % (o, c), c > o, "%d %d" % (o, c))
        # the byte oracle checks the framing, tags, commits and table of what the C writer wrote
        try:
            res = B.read_set(vols, C.KEY, compressed_ok=True)
            check(label + ": the oracle verifies the framing, tags and commits", len(res.entries) == len(ents) and
                  [e["name"] for e in res.entries] == [x[0] for x in want])
            hm = set(r["method"] for r in res.records)
            check(label + ": the table records the method", method in hm and 0 in hm or hm == {method}, str(hm))
        except B.BpError as e:
            check(label + ": the oracle verifies the framing, tags and commits", False, str(e))
        # a tampered compressed set is refused
        if not volume_size:
            bad = bytearray(vols[0])
            bad[len(bad) // 3] ^= 1
            p = os.path.join(d, "bad.bp8")
            open(p, "wb").write(bytes(bad))
            lt = run([rtool, "extract", C.KEY.hex(), p])
            check(label + ": a flipped byte is refused", status(lt) in ("CORRUPT", "CHECKSUM"), status(lt))


def main():
    for aead in (1, 2):
        for method in (1, 2, 3):
            for vs in (0, 2500):
                case(aead, method, vs)
    print("check_enc_roundtrip: %d checks, %d failed" % (total, fails))
    print("check_enc_roundtrip: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
