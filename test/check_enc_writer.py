#!/usr/bin/env python3
"""Compare the C format 8 writer (test/unit/enc_write_tool.c over src/core/archiver_enc.c) with the Python
oracle: every single-volume golden archive must come out byte for byte, with the entropy of the oracle's
fixtures fed through the test hook; archives written with entropy from the pool must read back.

usage: python3 -I test/check_enc_writer.py PATH_TO_enc_write_tool [PATH_TO_enc_tool] [--s2-only] [--quick]
"""
import os
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bp8_bytes as B
import bp8_password as P
import check_bp8_bytes as C

args = [a for a in sys.argv[1:] if not a.startswith("--")]
wtool = args[0]
rtool = args[1] if len(args) > 1 else None
s2_only = "--s2-only" in sys.argv
total = fails = 0


def check(name, ok, detail=""):
    global total, fails
    total += 1
    if not ok:
        fails += 1
        print("FAIL", name, detail)


def entry_args(spec, entries):
    out = []
    for e in entries:
        name = (e["name"] if "name" in e else e["name_rep"][0] * e["name_rep"][1] + e["name_rep"][2]).encode()
        etype = 4 if name.endswith(b"/") else 0
        out += ["--entry", name.hex(), str(e.get("bs", 8192)), str(etype), "1", "1700000000", str(0xC1A4)]
        if "text" in e:
            out += ["hex", e["text"].encode().hex()]
        else:
            out += [e.get("kind", "pattern"), str(e["size"]), str(e.get("seed", 1))]
    return out


def write(d, spec, secret, nframes, extra=()):
    efile = os.path.join(d, "E.txt")
    seed = bytes.fromhex(spec["seed"])
    with open(efile, "w") as f:
        for ctr in range(spec["ctr0"], spec["ctr0"] + nframes):
            f.write(B.fixture_E(seed, ctr).hex() + "\n")
    out = os.path.join(d, "out.bp8")
    cmd = [wtool, out, "--aead", str(spec["aead"]), "--kdf", str(spec["kdf"]), "--norm", str(spec.get("norm", 0)), "--m", str(spec.get("m", 0)),
           "--t", str(spec.get("t", 0)), "--lanes", str(spec.get("lanes", 0)), "--secret", secret.hex(), "--salt", spec["salt"],
           "--set-id", str(spec["set_id"]), "--efile", efile, "--ctr0", str(spec["ctr0"]), "--creator", "1,1,1,0"]
    if spec.get("chunk_limit"):
        cmd += ["--chunk-limit", str(spec["chunk_limit"])]
    if spec.get("volume_size"):
        cmd += ["--volume-size", str(spec["volume_size"]), "--eov-min", str(spec.get("eov_min", 512))]
    cmd += list(extra) + entry_args(spec, spec["entries"])
    r = subprocess.run(cmd, capture_output=True, timeout=300)
    status = [l for l in r.stdout.decode().splitlines() if l.startswith("STATUS")]
    st = status[-1].split()[1] if status else "NOSTATUS"
    if spec.get("volume_size"):
        vols, k = [], 0
        while os.path.exists("%s.vol%d" % (out, k)):
            vols.append(open("%s.vol%d" % (out, k), "rb").read())
            k += 1
        return st, vols
    return st, (open(out, "rb").read() if os.path.exists(out) else b"")


def golden():
    n = 0
    for spec, w, secret, ents, traces in C.fixtures():
        if spec.get("appends"):
            appends(spec, w, secret)
            n += 1
            continue
        with tempfile.TemporaryDirectory(prefix="encw_") as d:
            status, data = write(d, spec, secret, len(w.trace))
            if s2_only and spec["aead"] == 1:
                check("%s refused by an S2-only build" % spec["name"], status == "UNSUPPORTED_CIPHER", status)
                continue
            check("%s writer status" % spec["name"], status == "OK", status)
            got = data if isinstance(data, list) else [data]
            check("%s volume count (%d)" % (spec["name"], len(w.volumes)), len(got) == len(w.volumes), "%d" % len(got))
            for vi, (g, want) in enumerate(zip(got, w.volumes)):
                check("%s volume %d bytes equal the oracle's (%d bytes)" % (spec["name"], vi, len(want)), g == want,
                      "first difference at %s" % next((i for i in range(min(len(g), len(want))) if g[i] != want[i]), "length %d vs %d" % (len(g), len(want))))
            n += 1
    print("  %d golden archives (single and multi-volume) written by the C writer" % n)


def appends(spec, w, secret):
    """The base archive, then each append as its own process run (the counter starts at 0 again), stage by stage."""
    with tempfile.TemporaryDirectory(prefix="encw_") as d:
        status, data = write(d, spec, secret, len(w.stages[0].trace))
        if s2_only and spec["aead"] == 1:
            check("%s refused by an S2-only build" % spec["name"], status == "UNSUPPORTED_CIPHER", status)
            return
        check("%s base writer status" % spec["name"], status == "OK", status)
        check("%s base bytes equal the oracle's" % spec["name"], data == w.stages[0].volumes[0])
        prev = os.path.join(d, "out.bp8")
        for k, ap in enumerate(spec["appends"], 1):
            efile = os.path.join(d, "E%d.txt" % k)
            with open(efile, "w") as f:
                for ctr in range(ap["ctr0"], ap["ctr0"] + len(w.stages[k].trace)):
                    f.write(B.fixture_E(bytes.fromhex(ap["seed"]), ctr).hex() + "\n")
            out = os.path.join(d, "app%d.bp8" % k)
            cmd = [wtool, out, "--aead", str(spec["aead"]), "--kdf", "0", "--secret", secret.hex(), "--efile", efile, "--ctr0", str(ap["ctr0"]),
                   "--append", prev]
            if spec.get("chunk_limit"):
                cmd += ["--chunk-limit", str(spec["chunk_limit"])]
            cmd += entry_args(spec, ap["entries"])
            r = subprocess.run(cmd, capture_output=True, timeout=300)
            st = [l for l in r.stdout.decode().splitlines() if l.startswith("STATUS")]
            st = st[-1].split()[1] if st else "NOSTATUS"
            got = open(out, "rb").read() if os.path.exists(out) else b""
            want = w.stages[k].volumes[0]
            check("%s append %d status" % (spec["name"], k), st == "OK", st)
            check("%s append %d bytes equal the oracle's (revision %d, %d bytes)" % (spec["name"], k, w.stages[k].revision, len(want)), got == want,
                  "first difference at %s" % next((i for i in range(min(len(got), len(want))) if got[i] != want[i]), "length %d vs %d" % (len(got), len(want))))
            prev = out


def run_append(d, src_bytes, secret, entries, seed, nframes, aead=2, chunk_limit=None):
    src = os.path.join(d, "src.bp8")
    open(src, "wb").write(src_bytes)
    efile = os.path.join(d, "Ea.txt")
    with open(efile, "w") as f:
        for ctr in range(nframes):
            f.write(B.fixture_E(seed, ctr).hex() + "\n")
    out = os.path.join(d, "appx.bp8")
    cmd = [wtool, out, "--aead", str(aead), "--kdf", "0", "--secret", secret.hex(), "--efile", efile, "--append", src]
    if chunk_limit:
        cmd += ["--chunk-limit", str(chunk_limit)]
    cmd += entry_args(None, entries)
    r = subprocess.run(cmd, capture_output=True, timeout=300)
    st = [l for l in r.stdout.decode().splitlines() if l.startswith("STATUS")]
    return (st[-1].split()[1] if st else "NOSTATUS"), (open(out, "rb").read() if os.path.exists(out) else b"")


def append_cases():
    ents = [C.entry("a", 300, 64, 1), C.entry("b", 10, 64, 2)]
    for aead in ((2,) if s2_only else (1, 2)):
        nm = "s%d " % aead
        base = B.write_set(ents, C.KEY, aead, salt=C.SALT)
        v = base.volumes[0]
        new = dict(name="n", size=20, bs=64, seed=3)
        with tempfile.TemporaryDirectory(prefix="encw_") as d:
            st, got = run_append(d, v, C.KEY, [new], b"x", 8, aead)
            want = B.append_set(base.volumes, [C.entry("n", 20, 64, 3)], C.KEY, seed=b"x").volumes[0]
            check(nm + "append one entry: bytes equal the oracle's", st == "OK" and got == want, st)
            st, got = run_append(d, v, C.KEY, [], b"y", 8, aead)
            want = B.append_set(base.volumes, [], C.KEY, seed=b"y").volumes[0]
            check(nm + "append no entry (revision + 1 only): bytes equal the oracle's", st == "OK" and got == want, st)
            # nothing is written when the verification fails
            st, got = run_append(d, v, bytes(32), [new], b"x", 8, aead)
            check(nm + "append with the wrong secret", st == "PASSWORD" and got == v, st)
            bad = bytearray(v)
            bad[200] ^= 1
            st, got = run_append(d, bytes(bad), C.KEY, [new], b"x", 8, aead)
            check(nm + "append to a tampered archive", st in ("CORRUPT", "CHECKSUM") and got == bytes(bad), st)
            st, got = run_append(d, v[:-5], C.KEY, [new], b"x", 8, aead)
            check(nm + "append to a cut-off archive", st == "TRUNCATED" and got == v[:-5], st)
        # a set at the revision cap cannot be appended to
        keys = B.Keys(aead, 0x55, 0, 0, 0, 0, 0, C.SALT, C.KEY)
        top = B._write(keys, ents, b"cap", 0, None, B.CHUNK_LIMIT[aead], 512, (1, 1, 1, 0), 4096, None)
        with tempfile.TemporaryDirectory(prefix="encw_") as d:
            st, got = run_append(d, top.volumes[0], C.KEY, [new], b"x", 8, aead)
            check(nm + "append at revision 4096 is refused (key budget)", st == "KEY_BUDGET" and got == top.volumes[0], st)
    # a volume that is not the last of a set
    wv = B.write_set(ents, C.KEY, 2, salt=C.SALT, volume_size=700, chunk_limit=250, eov_min=100)
    with tempfile.TemporaryDirectory(prefix="encw_") as d:
        st, got = run_append(d, wv.volumes[0], C.KEY, [dict(name="n", size=20, bs=64, seed=3)], b"x", 8)
        check("append to a volume that is not the last of a set", st in ("VOLUME", "TRUNCATED"), st)


def refusals():
    base = dict(name="x", aead=2, kdf=0, secret=C.KEY.hex(), salt=C.SALT.hex(), set_id=7, seed="72".encode().hex(), ctr0=0)
    cases = [
        ("S2 name over 1024 bytes", dict(entries=[dict(name_rep=["n", 1025, ""], size=5, bs=64)]), "NAME_TOO_LONG"),
        ("unsafe name", dict(entries=[dict(name="../x", size=5, bs=64)]), "INVALID_ARG"),
        ("absolute name", dict(entries=[dict(name="/x", size=5, bs=64)]), "INVALID_ARG"),
        ("S2 block size over 32768", dict(entries=[dict(name="b", size=70000, bs=32769)]), "INVALID_ARG"),
        ("a table record over the chunk limit", dict(entries=[dict(name="r" * 100, size=1, bs=64)], chunk_limit=100), "OVERFLOW"),
        ("kdf 0 with a short secret", dict(entries=[dict(name="s", size=1, bs=64)], secret="aabb"), "INVALID_ARG"),
        ("a volume too small for any body", dict(entries=[dict(name="s", size=1, bs=64)], volume_size=100), "INVALID_ARG"),
        ("a header frame that does not fit an empty volume body", dict(entries=[dict(name="n" * 100, size=1, bs=64)], volume_size=200), "INVALID_ARG"),
    ]
    for name, extra, want in cases:
        spec = dict(base)
        spec.update(extra)
        with tempfile.TemporaryDirectory(prefix="encw_") as d:
            status, _ = write(d, spec, bytes.fromhex(spec["secret"]), 40)
            check("writer refusal: " + name, status == want, status)
    if not s2_only:
        spec = dict(base)
        spec.update(aead=1, entries=[dict(name="n" * 65502, size=1, bs=64)])
        with tempfile.TemporaryDirectory(prefix="encw_") as d:
            status, _ = write(d, spec, bytes.fromhex(spec["secret"]), 40)
            check("writer refusal: S1 name over 65501 bytes", status in ("NAME_TOO_LONG", "INVALID_ARG"), status)


def pool_written():
    """Salt, set ID and every E from the entropy pool: no two archives alike, and each reads back."""
    if rtool is None:
        return
    spec = dict(name="x", aead=2, kdf=0, secret=C.KEY.hex(), salt=C.SALT.hex(), set_id=7, seed="72".encode().hex(), ctr0=0,
                entries=[dict(name="p/a", size=1500, bs=512, seed=3), dict(name="p/b", size=10, bs=64, seed=4)])
    vols = []
    for k in range(2):
        with tempfile.TemporaryDirectory(prefix="encw_") as d:
            out = os.path.join(d, "o.bp8")
            cmd = [wtool, out, "--aead", "2", "--kdf", "0", "--secret", C.KEY.hex(), "--no-hook", "--creator", "1,1,1,0"] + entry_args(spec, spec["entries"])
            r = subprocess.run(cmd, capture_output=True, timeout=120)
            status = [l for l in r.stdout.decode().splitlines() if l.startswith("STATUS")][-1].split()[1]
            check("pool-written archive %d status" % k, status == "OK", status)
            data = open(out, "rb").read()
            vols.append(data)
            res = B.read_set([data], C.KEY)
            check("pool-written archive %d reads back in the oracle" % k, [e["payload"] for e in res.entries] ==
                  [C.pattern(1500, 3), C.pattern(10, 4)])
    check("two pool-written archives differ (set ID, salt and nonces are fresh)", vols[0] != vols[1] and vols[0][8:16] != vols[1][8:16] and vols[0][48:64] != vols[1][48:64])


def main():
    golden()
    append_cases()
    refusals()
    pool_written()
    print("check_enc_writer: %d checks, %d failed" % (total, fails))
    print("check_enc_writer: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
