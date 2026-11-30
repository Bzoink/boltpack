#!/usr/bin/env python3
"""Compare the C format 8 reader (test/unit/enc_tool.c over src/core/archiver_enc.c) with the Python oracle
(test/bp8_bytes.py): every golden archive field for field, and the whole attack battery of
test/check_bp8_bytes.py (the same inputs, the same expected statuses) run against the C reader.

usage: python3 -I test/check_enc_reader.py PATH_TO_enc_tool [--s2-only] [--quick]

--s2-only: the tool was built without suite S1; every set that uses S1 must then be refused with
UNSUPPORTED_CIPHER, and the S1 attack cases are skipped.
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

tool = [a for a in sys.argv[1:] if not a.startswith("--")][0]
s2_only = "--s2-only" in sys.argv
total = fails = 0


def check(name, ok, detail=""):
    global total, fails
    total += 1
    if not ok:
        fails += 1
        print("FAIL", name, detail)


class Result(object):
    pass


def run_tool(mode, vols, secret):
    """Write the volumes to files, run the tool, return (status name, lines)."""
    with tempfile.TemporaryDirectory(prefix="encr_") as d:
        paths = []
        for i, v in enumerate(vols):
            p = os.path.join(d, "v%d.bp8" % i)
            open(p, "wb").write(v)
            paths.append(p)
        out = subprocess.run([tool, mode, secret.hex() if secret is not None else "-"] + paths, capture_output=True, timeout=300)
        text = out.stdout.decode()
        if out.returncode != 0:
            return "CRASH(%d)" % out.returncode, []
        lines = [l.split() for l in text.splitlines()]
        status = [l for l in lines if l and l[0] == "STATUS"]
        return (status[-1][1] if status else "NOSTATUS"), lines


def c_read(vols, secret, only=None, **kw):
    """The reader as C.RD expects it: raise BpError(status) or return an object with entries and records."""
    mode = "list" if (only is not None and len(only) == 0) else "extract"
    status, lines = run_tool(mode, vols, secret)
    if status.startswith("CRASH") or status == "NOSTATUS":
        raise RuntimeError("the C reader crashed or gave no status: " + status)
    if status != "OK":
        raise B.BpError(status, "from the C reader")
    r = Result()
    r.records = [dict(name=bytes.fromhex(l[1])) for l in lines if l[0] == "ENTRY"]
    r.entries = [dict(name=bytes.fromhex(l[1]), length=int(l[2]), crc=int(l[3])) for l in lines if l[0] == "DATA"]
    return r


def kdf_runs():
    """A listing, an info and an extraction of one set in one process derive the key once (spec section 8: one KDF run per set)."""
    for spec, w, secret, ents, traces in C.fixtures():
        if spec["aead"] == 1 and spec["kdf"] == 1 and not s2_only:
            status, lines = run_tool("thrice", w.volumes, secret)
            runs = [int(l[1]) for l in lines if l[0] == "KDFRUNS"]
            check("%s: list, info and extract in one process run the key derivation once" % spec["name"], status == "OK" and runs == [1], "%s %s" % (status, runs))
            status, lines = run_tool("thrice", w.volumes, bytes(len(secret)))
            check("%s: a wrong password is refused" % spec["name"], status == "PASSWORD", status)
            break


def golden():
    kdf_runs()
    for spec, w, secret, ents, traces in C.fixtures():
        s1 = spec["aead"] == 1
        exp_unsupported = s2_only and s1
        for mode in ("info", "list", "test", "extract"):
            status, lines = run_tool(mode, w.volumes, secret)
            if exp_unsupported:
                check("%s %s refused by an S2-only build" % (spec["name"], mode), status == "UNSUPPORTED_CIPHER", status)
                continue
            check("%s %s status" % (spec["name"], mode), status == "OK", status)
            if status != "OK":
                continue
            ref = B.read_set(w.volumes, secret)
            if mode == "info":
                l = [x for x in lines if x[0] == "INFO"][0]
                check("%s info fields" % spec["name"],
                      (int(l[1]), int(l[2]), int(l[3]), int(l[4]), int(l[5]), int(l[6]), int(l[7]), int(l[8]), int(l[9]), int(l[10])) ==
                      (ref.set_id, ref.volume_count, len(ref.records), ref.revision, ref.nchunks, ref.kdf, ref.aead, ref.total_orig,
                       sum(r["comp"] for r in ref.records), len(w.volumes[-1])),
                      " ".join(l))
            elif mode == "list":
                got = [l for l in lines if l[0] == "ENTRY"]
                want = ref.records
                ok = len(got) == len(want)
                for g, r in zip(got, want):
                    ok = ok and bytes.fromhex(g[1]) == r["name"] and int(g[2]) == r["orig"] and int(g[3]) == r["comp"] and \
                        int(g[4]) == r["method"] and int(g[5]) == r["entry_type"] and int(g[6]) == r["platform"] and int(g[7]) == r["mtime"] and \
                        int(g[8]) == r["flags"] and int(g[9]) == r["checksum"] and int(g[10]) == r["vol"] and int(g[11]) == r["off"] and \
                        int(g[12]) == min(r["hsize"], 0xFFFF)
                check("%s list fields" % spec["name"], ok)
            elif mode == "test":
                got = [l for l in lines if l[0] == "TEST"]
                check("%s test results" % spec["name"], len(got) == len(ref.records) and all(g[2] == "OK" for g in got))
            else:
                got = [l for l in lines if l[0] == "DATA"]
                ok = len(got) == len(ref.entries)
                for g, e in zip(got, ref.entries):
                    ok = ok and bytes.fromhex(g[1]) == e["name"] and int(g[2]) == len(e["payload"]) and \
                        int(g[3]) == zlib.crc32(e["payload"]) & 0xFFFFFFFF and g[4] == "OK"
                check("%s extract payloads (length and CRC-32)" % spec["name"], ok)


def attacks():
    # the battery of check_bp8_bytes.py, against the C reader; the writer-side cases build with the oracle
    C.READER = c_read
    before = (C.total, C.fails, C.ncases)
    real_check = C.check
    if s2_only:
        real_expect = C.expect

        def expect(name, code, fn):
            # an S2-only build refuses every S1 set before anything else is looked at
            if name.startswith("s1 ") or "S1" in name or "Argon2id m below" in name or "Argon2id with zero" in name:
                return      # these edit a key header into kdf 1 / S1, which an S2-only build refuses first
            return real_expect(name, code, fn)
        C.expect = expect
    C.check_tamper()
    ran = C.ncases - before[2]
    check("the attack battery ran against the C reader (%d cases)" % ran, ran > (30 if s2_only else 50))
    global total, fails
    total += C.total - before[0]
    fails += C.fails - before[1]
    print("  attack cases against the C reader: %d" % ran)


def main():
    golden()
    attacks()
    print("check_enc_reader: %d checks, %d failed" % (total, fails))
    print("check_enc_reader: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
