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
            out += ["pattern", str(e["size"]), str(e.get("seed", 1))]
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
    cmd += list(extra) + entry_args(spec, spec["entries"])
    r = subprocess.run(cmd, capture_output=True, timeout=300)
    status = [l for l in r.stdout.decode().splitlines() if l.startswith("STATUS")]
    return (status[-1].split()[1] if status else "NOSTATUS"), (open(out, "rb").read() if os.path.exists(out) else b"")


def golden():
    n = 0
    for spec, w, secret, ents, traces in C.fixtures():
        if spec.get("volume_size") or spec.get("appends"):
            continue            # multi-volume sets and append: the next step
        with tempfile.TemporaryDirectory(prefix="encw_") as d:
            status, data = write(d, spec, secret, len(w.trace))
            if s2_only and spec["aead"] == 1:
                check("%s refused by an S2-only build" % spec["name"], status == "UNSUPPORTED_CIPHER", status)
                continue
            check("%s writer status" % spec["name"], status == "OK", status)
            check("%s bytes equal the oracle's (%d bytes)" % (spec["name"], len(w.volumes[0])), data == w.volumes[0],
                  "first difference at %s" % next((i for i in range(min(len(data), len(w.volumes[0]))) if data[i] != w.volumes[0][i]), "length %d vs %d" % (len(data), len(w.volumes[0]))))
            n += 1
    print("  %d single-volume golden archives written by the C writer" % n)


def refusals():
    base = dict(name="x", aead=2, kdf=0, secret=C.KEY.hex(), salt=C.SALT.hex(), set_id=7, seed="72".encode().hex(), ctr0=0)
    cases = [
        ("S2 name over 1024 bytes", dict(entries=[dict(name_rep=["n", 1025, ""], size=5, bs=64)]), "NAME_TOO_LONG"),
        ("unsafe name", dict(entries=[dict(name="../x", size=5, bs=64)]), "INVALID_ARG"),
        ("absolute name", dict(entries=[dict(name="/x", size=5, bs=64)]), "INVALID_ARG"),
        ("S2 block size over 32768", dict(entries=[dict(name="b", size=70000, bs=32769)]), "INVALID_ARG"),
        ("a table record over the chunk limit", dict(entries=[dict(name="r" * 100, size=1, bs=64)], chunk_limit=100), "OVERFLOW"),
        ("kdf 0 with a short secret", dict(entries=[dict(name="s", size=1, bs=64)], secret="aabb"), "INVALID_ARG"),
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
    refusals()
    pool_written()
    print("check_enc_writer: %d checks, %d failed" % (total, fails))
    print("check_enc_writer: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
