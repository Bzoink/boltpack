#!/usr/bin/env python3
"""Checks bp8_password.py (draft 5.1a, norm_version 1): the algorithm against Python's NFC on the repertoire, the
committed vectors, and (with --write) regenerates the expected values of the vectors from the reference."""
import json, os, random, sys, unicodedata as U
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bp8_password as P

VEC = os.path.join(HERE, "reference", "encryption", "password-vectors-v1.json")
fails = 0
def check(name, got, want):
    global fails
    if got != want:
        fails += 1
        print("FAIL", name, "got", got, "want", want)

def run(case):
    try:
        return {"ok": P.password_bytes(bytes.fromhex(case["input"]), case["source"], case["encoding"]).hex()}
    except P.PasswordError as e:
        return {"error": str(e)}

def cases():
    c = []
    def add(name, raw, source="prompt", encoding="utf-8"):
        if isinstance(raw, str): raw = raw.encode("utf-8")
        c.append({"id": name, "source": source, "encoding": encoding, "input": raw.hex()})
    add("ascii", "correct horse battery staple")
    add("spaces kept", " a b ")
    add("composed e-acute stays", "\u00e9")
    add("e + combining acute composes", "e\u0301")
    add("a + dot below + circumflex (two marks, composed)", "a\u0323\u0302")
    add("a + circumflex + dot below (marks reordered, composed)", "a\u0302\u0323")
    add("kelvin sign becomes K", "\u212a")
    add("angstrom sign becomes A with ring", "\u212b")
    add("ohm sign becomes omega", "\u2126")
    add("equals + combining long solidus composes", "=\u0338")
    add("greek with two marks", "\u03b1\u0313\u0301")
    add("cyrillic i + breve", "\u0438\u0306")
    add("mark with no base stays", "\u0301")
    add("outside repertoire passes unchanged (euro)", "\u20ac")
    add("outside repertoire: hangul jamo are not composed", "\u1100\u1161")
    add("outside repertoire base keeps the mark", "\u0915\u093c")
    add("emoji (4-byte UTF-8) unchanged", "x\U0001F600y")
    add("newline inside is kept (prompt)", "ab\ncd")
    add("file: one LF dropped", b"abc\n", "file")
    add("file: one CR LF dropped", b"abc\r\n", "file")
    add("file: only one ending dropped", b"abc\n\n", "file")
    add("file: lone CR kept", b"abc\r", "file")
    add("file: no ending", b"abc", "file")
    add("file: spaces before the ending kept", b"abc  \r\n", "file")
    add("file: only an ending is empty", b"\r\n", "file")
    add("empty prompt", b"")
    add("NUL inside", b"ab\x00cd")
    add("overlong C0 80", b"\xc0\x80")
    add("overlong E0 80 80", b"\xe0\x80\x80")
    add("surrogate ED A0 80", b"\xed\xa0\x80")
    add("above U+10FFFF F4 90 80 80", b"\xf4\x90\x80\x80")
    add("F5 lead byte", b"\xf5\x80\x80\x80")
    add("truncated sequence", b"ab\xc3")
    add("stray continuation byte", b"\x80")
    add("exactly 1024 bytes", b"a" * 1024)
    add("1025 bytes", b"a" * 1025)
    add("1024 bytes of e + acute, within the limit before composing", ("e\u0301" * 340) + "eeee")
    add("over 1024 bytes before composing is refused even though it would compose shorter", ("e\u0301" * 341) + "ee")
    add("cp437 e-acute (0x82)", b"\x82", "prompt", "cp437")
    add("cp850 e-acute (0x82)", b"\x82", "prompt", "cp850")
    add("cp1252 euro (0x80)", b"\x80", "prompt", "cp1252")
    add("cp1252 undefined byte 0x81", b"\x81", "prompt", "cp1252")
    add("latin-1 e-acute", b"\xe9", "prompt", "latin-1")
    add("mac_roman e-acute (0x8e)", b"\x8e", "prompt", "mac_roman")
    add("cp437 file with CR LF", b"\x82\r\n", "file", "cp437")
    return c

def main():
    write = "--write" in sys.argv
    # 1. the algorithm against Python's NFC (needs the same Unicode version)
    if U.unidata_version == "15.1.0":
        rep = [c for a, b in P.REP for c in range(a, b + 1)]
        rng = random.Random(1)
        n = 0
        for c in rep:
            check("single U+%04X" % c, P.nfc([c]), [ord(x) for x in U.normalize("NFC", chr(c))]); n += 1
        marks = [c for c in rep if P.CCC.get(c)]
        starters = [c for c in rep if not P.CCC.get(c)]
        for b in starters:
            for m in marks:
                check("pair U+%04X U+%04X" % (b, m), P.nfc([b, m]), [ord(x) for x in U.normalize("NFC", chr(b) + chr(m))]); n += 1
        for _ in range(300000):
            k = rng.randint(2, 8)
            s = [rng.choice(marks) if rng.random() < 0.5 else rng.choice(starters) for _ in range(k)]
            check("random %s" % s, P.nfc(s), [ord(x) for x in U.normalize("NFC", "".join(map(chr, s)))]); n += 1
        print("NFC equivalence on the repertoire: %d checks" % n)
    else:
        print("skipped: NFC equivalence (needs Unicode 15.1.0 data, have %s)" % U.unidata_version)
    # 2. the vectors
    cs = cases()
    if write:
        for c in cs: c["expect"] = run(c)
        json.dump({"version": 1, "unicode": "15.1.0", "cases": cs}, open(VEC, "w"), indent=1)
        print("wrote", len(cs), "vectors")
    doc = json.load(open(VEC))
    for c in doc["cases"]:
        check("vector " + c["id"], run(c), c["expect"])
    # 3. hand-checked expectations, independent of the generator
    hand = {"e + combining acute composes": "c3a9", "a + dot below + circumflex (two marks, composed)": "e1baad",
            "a + circumflex + dot below (marks reordered, composed)": "e1baad", "kelvin sign becomes K": "4b",
            "angstrom sign becomes A with ring": "c385", "ohm sign becomes omega": "cea9", "equals + combining long solidus composes": "e289a0",
            "outside repertoire passes unchanged (euro)": "e282ac", "file: one CR LF dropped": "616263", "file: only one ending dropped": "6162630a",
            "file: lone CR kept": "6162630d", "cp437 e-acute (0x82)": "c3a9", "cp1252 euro (0x80)": "e282ac", "latin-1 e-acute": "c3a9",
            "outside repertoire: hangul jamo are not composed": "e18480e185a1"}
    by = {c["id"]: c for c in doc["cases"]}
    for k, v in hand.items():
        check("hand " + k, by[k]["expect"], {"ok": v})
    for k in ("empty prompt", "NUL inside", "overlong C0 80", "surrogate ED A0 80", "truncated sequence", "1025 bytes", "cp1252 undefined byte 0x81", "file: only an ending is empty"):
        check("hand error " + k, "error" in by[k]["expect"], True)
    print("vectors: %d cases" % len(doc["cases"]))
    print("check_password: %s" % ("passed" if fails == 0 else "FAILED (%d)" % fails))
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
