#!/usr/bin/env python3
"""Prove the C password rules (src/core/crypto/bp_password.c) against the Python reference test/bp8_password.py:
the 45 vectors, every repertoire character, every starter with every mark, random strings, and random byte strings
(valid and invalid UTF-8, lengths around the 1,024 limit, with and without line endings), both sources.

usage: python3 -I test/check_password_c.py PATH_TO_pw_tool [--quick]
"""
import json
import os
import random
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bp8_password as P

tool = sys.argv[1]
quick = "--quick" in sys.argv
total = fails = 0
NAMES = {"malformed UTF-8": "MALFORMED", "empty password": "EMPTY", "NUL in password": "NUL", "too long": "TOO_LONG"}


def expect_of(raw, source):
    try:
        return "OK " + (P.password_bytes(raw, "file" if source == "f" else "prompt").hex() or "-")
    except P.PasswordError as e:
        return "ERR " + NAMES[str(e)]


def run_batch(cases):
    """cases: list of (source, raw); returns the tool's answers."""
    lines = "".join("%s %s\n" % (s, raw.hex() or "-") for s, raw in cases)
    r = subprocess.run([tool], input=lines.encode(), capture_output=True, timeout=600)
    if r.returncode != 0:
        raise SystemExit("pw_tool crashed: %d" % r.returncode)
    return r.stdout.decode().splitlines()


def check_batch(label, cases):
    global total, fails
    got = run_batch(cases)
    bad = 0
    total += 1
    if len(got) != len(cases):
        fails += 1
        print("FAIL", label, "answers", len(got), "of", len(cases))
        return
    for (s, raw), g in zip(cases, got):
        w = expect_of(raw, s)
        if g != w:
            bad += 1
            if bad <= 5:
                print("FAIL", label, s, raw.hex()[:60], "got", g[:60], "want", w[:60])
    if bad:
        fails += 1
        print("FAIL", label, "%d of %d differ" % (bad, len(cases)))
    else:
        print("  %s: %d cases agree" % (label, len(cases)))


def main():
    # the committed vectors (code page conversions are host work: they are fed as the UTF-8 the conversion gives)
    doc = json.load(open(os.path.join(HERE, "reference", "encryption", "password-vectors-v1.json")))
    cases, want = [], []
    for c in doc["cases"]:
        raw = bytes.fromhex(c["input"])
        if c["encoding"] != "utf-8":
            try:
                raw = raw.decode(c["encoding"]).encode("utf-8")
            except UnicodeDecodeError:
                continue            # an undefined byte: the host's error, outside the C module
        cases.append(("f" if c["source"] == "file" else "p", raw))
        want.append(c["expect"])
    got = run_batch(cases)
    global total, fails
    total += 1
    ok = len(got) == len(cases)
    for g, w in zip(got, want):
        wt = "OK " + (w["ok"] or "-") if "ok" in w else "ERR " + NAMES.get(w["error"], "?")
        # a vector whose expectation is a conversion error never reaches here; the rest must match exactly
        ok = ok and g == wt
    if not ok:
        fails += 1
        print("FAIL the committed vectors")
        for (s, raw), g, w in zip(cases, got, want):
            print("  ", s, raw.hex()[:40], g[:40], w)
    else:
        print("  the %d committed vectors (code page cases pre-converted) agree" % len(cases))
    rep = [c for a, b in P.REP for c in range(a, b + 1)]
    marks = [c for c in rep if P.CCC.get(c)]
    starters = [c for c in rep if not P.CCC.get(c)]
    enc = lambda cps: P.encode_utf8(cps)
    check_batch("every repertoire character", [("p", enc([c])) for c in rep])
    check_batch("every starter with every mark", [("p", enc([b, m])) for b in starters for m in marks])
    rng = random.Random(7)
    n = 60000 if quick else 300000
    check_batch("random strings of marks and starters", [("p", enc([rng.choice(marks) if rng.random() < 0.5 else rng.choice(starters) for _ in range(rng.randint(2, 8))])) for _ in range(n)])
    # bytes: valid and invalid UTF-8, the length limit, line endings, NUL
    pool = [bytes([b]) for b in range(256)] + ["é".encode(), "é".encode(), "€".encode(), "\U0001F600".encode(), b"\r\n", b"\n", b"\r", b" ", b"\x00", b"\xc0\x80", b"\xed\xa0\x80", b"\xf4\x90\x80\x80"]
    raws = []
    for _ in range(40000 if quick else 150000):
        k = rng.randint(0, 12)
        raws.append(b"".join(rng.choice(pool) for _ in range(k)))
    for size in (1022, 1023, 1024, 1025, 1026, 2000):
        raws.append(b"a" * size)
        raws.append(b"\xc3\xa9" * (size // 2))
        raws.append(("é".encode()) * (size // 3))
        raws.append(b"a" * size + b"\n")
        raws.append(b"a" * size + b"\r\n")
        raws.append(b"a" * (size - 2) + b"\xff")
        raws.append(b"a" * (size - 1) + b"\x00")
    check_batch("random and boundary byte strings, prompt and file", [(s, r) for r in raws for s in ("p", "f")])
    print("check_password_c: %d checks, %d failed" % (total, fails))
    print("check_password_c: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
