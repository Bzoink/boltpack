#!/usr/bin/env python3
"""Generates test/reference/encryption/norm1-table.txt, the pinned table of password normalisation
version 1 (draft 5.1a), from Unicode 15.1.0.  Run only to regenerate; the checker uses the committed file."""
import sys, unicodedata as U
if U.unidata_version != "15.1.0":
    sys.exit("needs Unicode 15.1.0 data (Python 3.12 or 3.13), have " + U.unidata_version)
BLOCKS = [(0x20,0x7E),(0xA0,0x24F),(0x300,0x36F),(0x370,0x3FF),(0x400,0x4FF),(0x1E00,0x1FFF),(0x2126,0x2126),(0x212A,0x212B),
          (0x2260,0x2260),(0x226E,0x226F)]
S = set()
for a, b in BLOCKS:
    for c in range(a, b + 1):
        if U.category(chr(c)) != "Cn" and (U.category(chr(c))[0] != "C"):
            S.add(c)
def canon(c):
    d = U.decomposition(chr(c))
    return None if (not d or d.startswith("<")) else [int(h, 16) for h in d.split()]
def full(c):
    d = canon(c)
    if d is None: return [c]
    r = []
    for x in d: r += full(x)
    return r
# the repertoire is closed: every member's canonical decomposition stays inside it
changed = True
while changed:
    changed = False
    for c in sorted(S):
        if any(x not in S for x in full(c)):
            S.discard(c); changed = True
# and composition cannot leave it
for c in range(0x110000):
    d = canon(c)
    if d is not None and c not in S and all(x in S for x in d) and U.normalize("NFC", chr(c)) == chr(c):
        sys.exit("repertoire not closed under composition: U+%04X" % c)
rows = []
for c in sorted(S):
    ccc = U.combining(chr(c))
    f = full(c)
    comp = None
    d = canon(c)
    if d is not None and len(d) == 2 and U.normalize("NFC", chr(c)) == chr(c):
        comp = d                                  # a primary composite: pair -> c
    rows.append((c, ccc, f if f != [c] else None, comp))
out = ["# norm_version 1: pinned from Unicode 15.1.0.  code ccc full-decomposition(or -) primary-composite-pair(or -)",
       "# R lines give the repertoire as code point ranges.  A character outside it is a starter (ccc 0) that is neither decomposed nor composed.",
       "# Rows below list only the repertoire characters that need action; every other member of the repertoire is unchanged (ccc 0, no decomposition, no pair)."]
for c, ccc, f, comp in rows:
    if ccc == 0 and f is None and comp is None:
        continue
    out.append("%04X %d %s %s" % (c, ccc, " ".join("%04X" % x for x in f) if f else "-", " ".join("%04X" % x for x in comp) if comp else "-"))
rep = []
for a, b in BLOCKS:
    pass
# repertoire as ranges
rs = sorted(S); i = 0; ranges = []
while i < len(rs):
    j = i
    while j + 1 < len(rs) and rs[j + 1] == rs[j] + 1: j += 1
    ranges.append((rs[i], rs[j])); i = j + 1
hdr = ["R %04X %04X" % r for r in ranges]
open("test/reference/encryption/norm1-table.txt", "w").write("\n".join(out[:3] + hdr + out[3:]) + "\n")
print("repertoire", len(S), "chars in", len(ranges), "ranges;", len(out) - 3, "table rows")
