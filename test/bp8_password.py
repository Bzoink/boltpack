#!/usr/bin/env python3
"""Reference for the password-to-bytes rules of format 8 (draft 5.1a), norm_version 1.

password_bytes(raw, source, encoding) returns the bytes given to Argon2id, or raises PasswordError(reason).
  raw       the bytes the host handed over
  source    "prompt" (an interactive line, already without its line ending) or "file" (one trailing LF or CR LF dropped)
  encoding  "utf-8" or the host code page, converted to Unicode by the host's own table (Python codecs stand in here)
Uses only the committed table test/reference/encryption/norm1-table.txt, not the unicodedata module."""
import os, sys

HERE = os.path.dirname(os.path.abspath(__file__))
MAX_BYTES = 1024

class PasswordError(Exception):
    pass

def load():
    rep, ccc, dec, comp = [], {}, {}, {}
    for line in open(os.path.join(HERE, "reference", "encryption", "norm1-table.txt")):
        if line.startswith("#") or not line.strip(): continue
        f = line.rstrip("\n").split(" ")
        if f[0] == "R":
            rep.append((int(f[1], 16), int(f[2], 16))); continue
        c = int(f[0], 16)
        if int(f[1]): ccc[c] = int(f[1])
        # the rest is "<decomposition or ->" then "<pair or ->"; the pair, if present, has exactly 2 code points
        rest = f[2:]
        if rest[-1] == "-":
            pair = None; d = rest[:-1]
        else:
            pair = [int(x, 16) for x in rest[-2:]]; d = rest[:-2]
        if d != ["-"]:
            dec[c] = [int(x, 16) for x in d]
        if pair is not None:
            comp[(pair[0], pair[1])] = c
    return rep, ccc, dec, comp

REP, CCC, DEC, COMP = load()

def in_rep(c):
    for a, b in REP:
        if a <= c <= b: return True
    return False

def decode_utf8(b):
    """Strict UTF-8: no overlong forms, no surrogates, nothing above U+10FFFF."""
    out, i, n = [], 0, len(b)
    while i < n:
        x = b[i]
        if x < 0x80: out.append(x); i += 1; continue
        if 0xC2 <= x <= 0xDF: k, lo = 1, 0x80
        elif 0xE0 <= x <= 0xEF: k, lo = 2, 0x800
        elif 0xF0 <= x <= 0xF4: k, lo = 3, 0x10000
        else: raise PasswordError("malformed UTF-8")
        if i + k >= n: raise PasswordError("malformed UTF-8")
        c = x & (0x3F >> k)
        for j in range(1, k + 1):
            y = b[i + j]
            if y & 0xC0 != 0x80: raise PasswordError("malformed UTF-8")
            c = (c << 6) | (y & 0x3F)
        if c < lo or c > 0x10FFFF or 0xD800 <= c <= 0xDFFF: raise PasswordError("malformed UTF-8")
        out.append(c); i += k + 1
    return out

def encode_utf8(cps):
    o = bytearray()
    for c in cps:
        if c < 0x80: o.append(c)
        elif c < 0x800: o += bytes([0xC0 | c >> 6, 0x80 | c & 0x3F])
        elif c < 0x10000: o += bytes([0xE0 | c >> 12, 0x80 | c >> 6 & 0x3F, 0x80 | c & 0x3F])
        else: o += bytes([0xF0 | c >> 18, 0x80 | c >> 12 & 0x3F, 0x80 | c >> 6 & 0x3F, 0x80 | c & 0x3F])
    return bytes(o)

def nfc(cps):
    """Canonical decomposition of repertoire characters, canonical ordering of marks, canonical composition.
    A character outside the repertoire is a starter that neither decomposes nor composes."""
    d = []
    for c in cps:
        d.extend(DEC.get(c, [c]))
    # canonical ordering: a stable sort of every run of characters with ccc > 0
    i = 0
    while i < len(d):
        if CCC.get(d[i], 0):
            j = i
            while j < len(d) and CCC.get(d[j], 0): j += 1
            d[i:j] = sorted(d[i:j], key=lambda x: CCC[x])
            i = j
        else:
            i += 1
    # canonical composition
    out = []
    starter = -1            # index in out of the last starter
    last_ccc = 0
    for c in d:
        cc = CCC.get(c, 0)
        # c may combine with the last starter unless a character with ccc 0 or ccc >= cc stands between them
        if starter >= 0 and not (len(out) - 1 > starter and last_ccc >= cc):
            p = COMP.get((out[starter], c))
            if p is not None:
                out[starter] = p
                continue
        out.append(c)
        if cc == 0:
            starter = len(out) - 1
            last_ccc = 0
        else:
            last_ccc = cc
    return out

def password_bytes(raw, source="prompt", encoding="utf-8"):
    if source == "file":
        if raw.endswith(b"\r\n"): raw = raw[:-2]
        elif raw.endswith(b"\n"): raw = raw[:-1]
    elif source != "prompt":
        raise ValueError(source)
    if encoding == "utf-8":
        cps = decode_utf8(raw)
    else:
        try:
            cps = [ord(ch) for ch in raw.decode(encoding)]      # a host table; undefined bytes are an error
        except UnicodeDecodeError:
            raise PasswordError("unconvertible input")
        if any(0xD800 <= c <= 0xDFFF or c == 0xFFFD for c in cps): raise PasswordError("unconvertible input")
    if not cps: raise PasswordError("empty password")
    if 0 in cps: raise PasswordError("NUL in password")
    if len(encode_utf8(cps)) > MAX_BYTES: raise PasswordError("too long")
    out = encode_utf8(nfc(cps))
    if len(out) > MAX_BYTES: raise PasswordError("too long")
    return out
