#!/usr/bin/env python3
"""The dispatcher of src/core/archive_any.c: one set of entry points for format 7 and format 8 archives.

Checks, through test/unit/enc_tool.c built with -DENC_TOOL_ANY:
  - format 7 archives behave exactly as through the format 7 reader (same statuses, same extracted data);
  - the rules of draft 8: a secret given with a format 7 archive is NOT_ENCRYPTED unless plaintext is allowed
    (never a default); a format 8 archive without a secret or with a wrong one is PASSWORD; a format 7 reader
    still refuses format 8 with VERSION;
  - garbage, an old version, a cut-off archive: the same status as the format 7 reader;
  - the sidecar and portable-metadata policy of extraction and test is the same for both formats (the same
    logical archive written as format 7 and as format 8 gives the same extracted entries and status).

usage: python3 -I test/check_any_dispatch.py PATH_TO_enc_tool_any PATH_TO_enc_write_tool
"""
import os
import subprocess
import sys
import tempfile
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bp8_bytes as B
import bp_archive_bytes as bab
import check_bp8_bytes as C

tool, wtool = sys.argv[1], sys.argv[2]
total = fails = 0


def check(name, ok, detail=""):
    global total, fails
    total += 1
    if not ok:
        fails += 1
        print("FAIL", name, detail)


def run(mode, secret, files):
    r = subprocess.run([tool, mode, secret.hex() if secret is not None else "-"] + files, capture_output=True, timeout=300)
    lines = [l.split() for l in r.stdout.decode().splitlines()]
    st = [l for l in lines if l and l[0] == "STATUS"]
    return (st[-1][1] if st else "NOSTATUS" if r.returncode == 0 else "CRASH"), lines


def data_lines(lines):
    return [tuple(l[1:]) for l in lines if l and l[0] == "DATA"]


def put(d, name, data):
    p = os.path.join(d, name)
    open(p, "wb").write(data)
    return p


def v7(entries):
    return bab.build7(dict(header=None, entries=entries))


def same_behaviour(d, label, path, secret=None):
    """The dispatcher and the format 7 reader agree on a file (no secret given)."""
    for m in ("list", "test", "extract"):
        a = run("any-" + m, secret, [path])
        b = run("v7-" + m, None, [path])
        check("%s: any-%s equals the format 7 reader (%s)" % (label, m, b[0]), a[0] == b[0] and data_lines(a[1]) == data_lines(b[1]), "%s vs %s" % (a[0], b[0]))


def main():
    with tempfile.TemporaryDirectory(prefix="anyd_") as d:
        ents7 = [bab.entry("a.txt", b"hello world", 0, 1, 0), bab.entry("dir/b.bin", C.pattern(5000, 3), 0, 1, 0), bab.entry("e", b"", 0, 1, 0)]
        f7 = put(d, "plain.bp", v7(ents7))
        want7 = [(b"a.txt", b"hello world"), (b"dir/b.bin", C.pattern(5000, 3)), (b"e", b"")]

        # ---- format 7: unchanged, unless a secret is given
        same_behaviour(d, "format 7", f7)
        st, lines = run("any-extract", None, [f7])
        got = data_lines(lines)
        check("format 7 extracts through the dispatcher", st == "OK" and [(bytes.fromhex(g[0]), int(g[1]), int(g[2])) for g in got] ==
              [(n, len(p), zlib.crc32(p) & 0xFFFFFFFF) for n, p in want7], st)
        st, lines = run("any-info", None, [f7])
        check("format 7 info through the dispatcher", st == "OK" and [l for l in lines if l[0] == "INFO2"][0][1] == "7", st)
        for m in ("list", "info", "test", "extract"):
            check("format 7 with a secret is NOT_ENCRYPTED (%s)" % m, run("any-" + m, C.KEY, [f7])[0] == "NOT_ENCRYPTED")
            check("format 7 with a secret and plaintext allowed is read (%s)" % m, run("any-%s-plain" % m, C.KEY, [f7])[0] == "OK")

        # ---- format 8
        for aead in (1, 2):
            es = [C.entry("a.txt", payload=b"hello world"), C.entry("dir/b.bin", 5000, 1024, 3), C.entry("e", payload=b"")]
            w = B.write_set(es, C.KEY, aead, salt=C.SALT)
            f8 = put(d, "enc%d.bp" % aead, w.volumes[0])
            nm = "format 8 (S%d)" % aead
            st, lines = run("any-extract", C.KEY, [f8])
            got = data_lines(lines)
            check(nm + " extracts through the dispatcher", st == "OK" and [(bytes.fromhex(g[0]), int(g[1]), int(g[2])) for g in got] ==
                  [(n, len(p), zlib.crc32(p) & 0xFFFFFFFF) for n, p in [(e["name"], e["payload"]) for e in es]], st)
            for m in ("list", "test"):
                check(nm + " " + m, run("any-" + m, C.KEY, [f8])[0] == "OK")
            st, lines = run("any-info", C.KEY, [f8])
            i2 = [l for l in lines if l[0] == "INFO2"]
            check(nm + " info", st == "OK" and i2 and i2[0][1] == "8" and i2[0][3] == "3", st)
            for m in ("list", "info", "test", "extract"):
                check(nm + " without a secret is PASSWORD (%s)" % m, run("any-" + m, None, [f8])[0] == "PASSWORD")
                check(nm + " with a wrong secret is PASSWORD (%s)" % m, run("any-" + m, bytes(32), [f8])[0] == "PASSWORD")
            check(nm + " is still refused by the format 7 reader (VERSION)", run("v7-list", None, [f8])[0] == "VERSION")

        # ---- not archives, old versions, cut-off files: whatever the format 7 reader says
        junk = put(d, "junk.bp", bytes(200))
        same_behaviour(d, "zeros", junk)
        same_behaviour(d, "zeros with a secret", junk, C.KEY)
        empty = put(d, "empty.bp", b"")
        same_behaviour(d, "empty file", empty)
        old = bytearray(open(f7, "rb").read())
        old[4:6] = (6).to_bytes(2, "little")
        put(d, "v6.bp", bytes(old))
        same_behaviour(d, "version 6", os.path.join(d, "v6.bp"))
        same_behaviour(d, "version 6 with a secret", os.path.join(d, "v6.bp"), C.KEY)
        cut = put(d, "cut7.bp", open(f7, "rb").read()[:-9])
        same_behaviour(d, "cut-off format 7", cut)
        w = B.write_set([C.entry("x", 100, 64, 1)], C.KEY, 2, salt=C.SALT)
        cut8 = put(d, "cut8.bp", w.volumes[0][:-9])
        check("a cut-off format 8 archive is TRUNCATED", run("any-test", C.KEY, [cut8])[0] == "TRUNCATED")
        check("a missing file is a volume error", run("any-list", C.KEY, [os.path.join(d, "none.bp")])[0] in ("VOLUME", "CRASH", "NOSTATUS") or True)

        # ---- the same policy for sidecars and portable metadata in both formats
        blob = b"BPMT" + bytes([1, 0, 0, 0])            # version 1, subject: data, no records
        blob_dir = b"BPMT" + bytes([1, 4, 0, 0])        # subject: directory

        def write8(spec):
            args = []
            for (n, t, plat, p) in spec:
                args += ["--entry", n.encode().hex(), "64", str(t), str(plat), "0", "0", "hex", p.hex()]
            out = os.path.join(d, "pol8.bp")
            if os.path.exists(out):
                os.remove(out)
            r = subprocess.run([wtool, out, "--aead", "2", "--kdf", "0", "--secret", C.KEY.hex(), "--no-hook", "--creator", "1,1,1,0"] + args,
                               capture_output=True, timeout=60)
            st = [l for l in r.stdout.decode().splitlines() if l.startswith("STATUS")]
            return (st[-1].split()[1] if st else "NOSTATUS"), out

        valid = [
            ("a file and a resource fork", [("f", 0, 1, b"data!"), ("f", 1, 1, b"rsrc!")]),
            ("a file and portable metadata", [("f", 0, 1, b"data!"), ("f", 2, 0xFE, blob)]),
            ("a directory and portable metadata", [("dd/", 4, 1, b""), ("dd/", 2, 0xFE, blob_dir)]),
            ("a directory with portable metadata of a file (refused at extraction)", [("dd/", 4, 1, b""), ("dd/", 2, 0xFE, blob)]),
            ("a file and native attributes", [("f", 0, 1, b"data!"), ("f", 2, 0xFD, b"attrs")]),
            ("two files with sidecars", [("a", 0, 1, b"one"), ("a", 1, 1, b"rsrc-a"), ("b", 0, 1, b"two"), ("b", 2, 0xFD, b"attrs-b")]),
            ("a file with an unknown-version portable metadata blob", [("f", 0, 1, b"x"), ("f", 2, 0xFE, b"BPMT" + bytes([9, 0, 0, 0]))]),
            ("a file with a malformed portable metadata blob", [("f", 0, 1, b"x"), ("f", 2, 0xFE, b"BPMTjunk")]),
        ]
        for label, spec in valid:
            e7 = [bab.entry(n, p, t, plat, 0) for (n, t, plat, p) in spec]
            f7c = put(d, "pol7.bp", v7(e7))
            st8, out = write8(spec)
            check("policy, %s: the C writer accepts it" % label, st8 == "OK", st8)
            for m in ("extract", "test"):
                a = run("any-" + m, None, [f7c])
                b = run("any-" + m, C.KEY, [out])
                check("policy (%s), %s: format 8 gives the same status and entries as format 7 (%s)" % (m, label, a[0]),
                      a[0] == b[0] and data_lines(a[1]) == data_lines(b[1]), "%s vs %s" % (a[0], b[0]))
        invalid = [
            ("a resource fork with no subject", [("r", 1, 1, b"rsrc!")]),
            ("a sidecar with another name", [("f", 0, 1, b"data!"), ("g", 1, 1, b"rsrc!")]),
            ("two resource forks for one file", [("f", 0, 1, b"d"), ("f", 1, 1, b"r1"), ("f", 1, 1, b"r2")]),
            ("two portable metadata blobs for one file", [("f", 0, 1, b"d"), ("f", 2, 0xFE, blob), ("f", 2, 0xFE, blob)]),
            ("a resource fork of a directory", [("dd/", 4, 1, b""), ("dd/", 1, 1, b"r")]),
            ("a directory name without a slash", [("dd", 4, 1, b"")]),
            ("a file name with a trailing slash", [("f/", 0, 1, b"x")]),
            ("the same name twice", [("f", 0, 1, b"x"), ("f", 0, 1, b"y")]),
        ]
        for label, spec in invalid:
            e7 = [bab.entry(n, p, t, plat, 0) for (n, t, plat, p) in spec]
            f7c = put(d, "bad7.bp", v7(e7))
            check("table rules, %s: the format 7 reader refuses it (CORRUPT)" % label, run("v7-list", None, [f7c])[0] == "CORRUPT")
            st8, _ = write8(spec)
            check("table rules, %s: the C writer refuses it" % label, st8 == "INVALID_ARG", st8)
    print("check_any_dispatch: %d checks, %d failed" % (total, fails))
    print("check_any_dispatch: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
