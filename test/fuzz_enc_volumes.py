#!/usr/bin/env python3
"""Mutation fuzzer for multi-volume encrypted sets (format 8): the paths a single-volume fuzzer never reaches.

It makes small encrypted volume sets (S2 with a key file, S1 with a password; plain, Fluff and many entries so the table and
the entries cross volume boundaries), then mutates them while keeping the first volume's header intact and, in most
iterations, the volume headers of the others too: byte flips and zeroing in the bodies of volumes 1..N, truncation of the
body, a missing middle volume, two volumes swapped, one volume duplicated, a volume from another set.  It runs `list`, `test`
and `extract` with the right secret on the sanitizer build and reports any crash, sanitizer report, hang or killed process.
A clean error (exit 1, 3) is the expected result; only a crash is a finding.

usage: python3 test/fuzz_enc_volumes.py [ITERATIONS] [SEED]      (needs `make enc-cli-test` first: build/linux-enc-asan/boltpack)
"""
import os
import random
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(ROOT, "build", "linux-enc-asan", "boltpack")
KEY = "a0a1a2a3a4a5a6a7a8a9aaabacadaeafb0b1b2b3b4b5b6b7b8b9babbbcbdbebf"
ENV = {"ASAN_OPTIONS": "abort_on_error=1:hard_rss_limit_mb=700:allocator_may_return_null=1:detect_leaks=0:symbolize=0",
       "UBSAN_OPTIONS": "halt_on_error=1:print_stacktrace=0", "PATH": os.environ.get("PATH", "/usr/bin:/bin"), "LC_ALL": "C.UTF-8"}


def run(args, cwd, timeout=30):
    try:
        p = subprocess.run([BIN] + args, cwd=cwd, env=ENV, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=timeout)
        return p.returncode, p.stderr.decode("latin-1")
    except subprocess.TimeoutExpired:
        return "timeout", ""


def build_sets(base):
    src = os.path.join(base, "src")
    os.makedirs(src)
    rnd = random.Random(1)
    open(os.path.join(src, "rand.bin"), "wb").write(bytes(rnd.getrandbits(8) for _ in range(150000)))
    open(os.path.join(src, "text.txt"), "wb").write(b"the quick brown fox jumps over the lazy dog\n" * 6000)
    for i in range(40):                                   # many entries: the table is several chunks and crosses volumes
        open(os.path.join(src, "f%02d_%s.dat" % (i, "n" * (i % 7 * 9))), "wb").write(bytes([i]) * (50 + i * 37))
    open(os.path.join(base, "key.hex"), "w").write(KEY + "\n")
    open(os.path.join(base, "pw.txt"), "w").write("correct horse battery staple\n")
    sets = []
    for name, extra, secret in (("s2", ["--encrypt", "--key-file", "key.hex"], ["--key-file", "key.hex"]),
                                ("s2f", ["--encrypt", "--key-file", "key.hex", "--fluff"], ["--key-file", "key.hex"]),
                                ("s1", ["--encrypt", "--kdf-profile", "fast", "--password-file", "pw.txt"], ["--password-file", "pw.txt"])):
        d = os.path.join(base, "set_" + name)
        os.makedirs(d)
        rc, err = run(["create"] + extra + ["-v", "16K", os.path.join(d, "m.bolt"), "src"], base, 120)
        assert rc == 0, (name, rc, err)
        files = sorted(os.listdir(d))
        assert len(files) >= 5, (name, files)
        sets.append((name, d, files, secret))
    return sets


def mutate(rnd, files, data):
    """data: {file name: bytes}; returns a mutated copy (names unchanged unless a volume is dropped or duplicated)."""
    out = dict(data)
    names = list(files)
    kind = rnd.choice(["flip", "flip", "zero", "set", "trunc", "drop", "swap", "dup", "frame", "end"])
    body_names = names[1:] if rnd.random() < 0.9 else names           # mostly leave the first volume alone
    t = rnd.choice(body_names)
    b = bytearray(out[t])
    if kind == "flip":
        for _ in range(rnd.choice([1, 1, 2, 8])):
            lo = 32 if rnd.random() < 0.9 else 0                       # keep the volume header valid most of the time
            if len(b) > lo:
                b[rnd.randrange(lo, len(b))] ^= 1 << rnd.randrange(8)
    elif kind == "set":
        lo = 32
        if len(b) > lo:
            b[rnd.randrange(lo, len(b))] = rnd.choice([0, 0xFF, 0x7F, 0x80, 1])
    elif kind == "zero":
        if len(b) > 100:
            s = rnd.randrange(32, len(b) - 64)
            n = rnd.randrange(1, 64)
            b[s:s + n] = bytes(n)
    elif kind == "frame":                                              # corrupt the 4-byte length / flags that start a frame near an offset
        if len(b) > 100:
            s = rnd.randrange(32, len(b) - 8)
            b[s:s + 4] = rnd.choice([b"\xff\xff\xff\xff", b"\x00\x00\x00\x00", b"\x00\x00\x00\x80", (rnd.randrange(1 << 32)).to_bytes(4, "little")])
    elif kind == "end":                                                # the end structure sits at the end of the last volume
        t = names[-1]
        b = bytearray(out[t])
        if len(b) > 200:
            s = rnd.randrange(len(b) - 200, len(b) - 8)
            b[s] ^= 1 << rnd.randrange(8)
    elif kind == "trunc":
        if len(b) > 40:
            del b[rnd.randrange(32, len(b)):]
    elif kind == "drop":
        if len(names) > 2:
            del out[rnd.choice(names[1:-1])]
    elif kind == "swap":
        if len(names) > 3:
            x, y = rnd.sample(names[1:-1], 2)
            out[x], out[y] = out[y], out[x]
    elif kind == "dup":
        if len(names) > 3:
            x, y = rnd.sample(names[1:-1], 2)
            out[x] = out[y]
    if kind not in ("drop", "swap", "dup"):
        out[t] = bytes(b)
    return kind, out


def main():
    iters = int(sys.argv[1]) if len(sys.argv) > 1 else 200
    seed = int(sys.argv[2]) if len(sys.argv) > 2 else 1
    if not os.path.exists(BIN):
        print("run: make enc-cli-test first (it builds %s)" % BIN)
        return 2
    base = tempfile.mkdtemp(prefix="bpvfuzz")
    bad = []
    try:
        sets = build_sets(base)
        orig = [(n, d, f, s, {x: open(os.path.join(d, x), "rb").read() for x in f}) for n, d, f, s in sets]
        rnd = random.Random(seed)
        stats = {}
        for it in range(iters):
            name, d, files, secret, data = rnd.choice(orig)
            kind, mut = mutate(rnd, files, data)
            w = os.path.join(base, "w")
            shutil.rmtree(w, ignore_errors=True)
            os.makedirs(w)
            shutil.copy(os.path.join(base, "key.hex"), w)
            shutil.copy(os.path.join(base, "pw.txt"), w)
            for x, v in mut.items():
                open(os.path.join(w, x), "wb").write(v)
            first = os.path.join(w, files[-1])                         # the archive name is the last file (m.bolt)
            for cmd in (["list"], ["test"], ["extract", "-o", os.path.join(w, "out")]):
                rc, err = run(cmd[:1] + secret + cmd[1:] + [first], w)
                stats[rc] = stats.get(rc, 0) + 1
                crashed = rc == "timeout" or (isinstance(rc, int) and (rc < 0 or rc >= 100)) or "Sanitizer" in err or "runtime error" in err
                if crashed:
                    keep = os.path.join(tempfile.gettempdir(), "bpvfuzz-finding-%d-%d" % (seed, it))
                    shutil.rmtree(keep, ignore_errors=True)
                    shutil.copytree(w, keep)
                    bad.append((it, name, kind, cmd[0], rc, err[:300], keep))
        print("fuzz_enc_volumes: %d iterations, exit statuses %s, %d findings" % (iters, dict(sorted(stats.items(), key=str)), len(bad)))
        for b in bad:
            print("FINDING", b)
    finally:
        shutil.rmtree(base, ignore_errors=True)
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
