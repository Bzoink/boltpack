#!/usr/bin/env python3
"""Independent Ascon (NIST SP 800-232) written from the specification.

No code is shared with ascon-c or with BoltPack's C.  Ascon-AEAD128,
Ascon-Hash256 and Ascon-XOF128.  Words are little-endian (SP 800-232).
Used as an oracle: phase 0 checks it against the KAT files that ship with
ascon-c; later phases check the C89 port against it.
"""
M = (1 << 64) - 1

def ror(x, n):
    return ((x >> n) | (x << (64 - n))) & M

def perm(S, rounds):
    x0, x1, x2, x3, x4 = S
    for i in range(12 - rounds, 12):
        x2 ^= ((0xF - i) << 4) | i
        x0 ^= x4; x4 ^= x3; x2 ^= x1
        t0 = (~x0 & M) & x1; t1 = (~x1 & M) & x2; t2 = (~x2 & M) & x3
        t3 = (~x3 & M) & x4; t4 = (~x4 & M) & x0
        x0 ^= t1; x1 ^= t2; x2 ^= t3; x3 ^= t4; x4 ^= t0
        x1 ^= x0; x0 ^= x4; x3 ^= x2; x2 = ~x2 & M
        x0 ^= ror(x0, 19) ^ ror(x0, 28)
        x1 ^= ror(x1, 61) ^ ror(x1, 39)
        x2 ^= ror(x2, 1) ^ ror(x2, 6)
        x3 ^= ror(x3, 10) ^ ror(x3, 17)
        x4 ^= ror(x4, 7) ^ ror(x4, 41)
    return [x0, x1, x2, x3, x4]

def le(b):
    return int.from_bytes(b, "little")

def tob(x, n):
    return x.to_bytes(n, "little")

def pad(block, rate):
    # partial block of len < rate: append 0x01 then zeros (little-endian word form)
    return block + b"\x01" + b"\x00" * (rate - len(block) - 1)

AEAD_IV = 0x00001000808C0001

def aead_encrypt(key, nonce, ad, pt):
    assert len(key) == 16 and len(nonce) == 16
    K0, K1 = le(key[:8]), le(key[8:])
    S = perm([AEAD_IV, K0, K1, le(nonce[:8]), le(nonce[8:])], 12)
    S[3] ^= K0; S[4] ^= K1
    if ad:
        i = 0
        while len(ad) - i >= 16:
            S[0] ^= le(ad[i:i+8]); S[1] ^= le(ad[i+8:i+16]); S = perm(S, 8); i += 16
        last = pad(ad[i:], 16)
        S[0] ^= le(last[:8]); S[1] ^= le(last[8:])
        S = perm(S, 8)
    S[4] ^= 1 << 63
    ct = b""
    i = 0
    while len(pt) - i >= 16:
        S[0] ^= le(pt[i:i+8]); S[1] ^= le(pt[i+8:i+16])
        ct += tob(S[0], 8) + tob(S[1], 8)
        S = perm(S, 8); i += 16
    last = pt[i:]
    p = pad(last, 16)
    S[0] ^= le(p[:8]); S[1] ^= le(p[8:])
    ct += (tob(S[0], 8) + tob(S[1], 8))[:len(last)]
    S[2] ^= K0; S[3] ^= K1
    S = perm(S, 12)
    S[3] ^= K0; S[4] ^= K1
    return ct + tob(S[3], 8) + tob(S[4], 8)

def aead_decrypt(key, nonce, ad, ct_tag):
    if len(ct_tag) < 16:
        return None
    ct, tag = ct_tag[:-16], ct_tag[-16:]
    K0, K1 = le(key[:8]), le(key[8:])
    S = perm([AEAD_IV, K0, K1, le(nonce[:8]), le(nonce[8:])], 12)
    S[3] ^= K0; S[4] ^= K1
    if ad:
        i = 0
        while len(ad) - i >= 16:
            S[0] ^= le(ad[i:i+8]); S[1] ^= le(ad[i+8:i+16]); S = perm(S, 8); i += 16
        last = pad(ad[i:], 16)
        S[0] ^= le(last[:8]); S[1] ^= le(last[8:])
        S = perm(S, 8)
    S[4] ^= 1 << 63
    pt = b""
    i = 0
    while len(ct) - i >= 16:
        c0, c1 = le(ct[i:i+8]), le(ct[i+8:i+16])
        pt += tob(S[0] ^ c0, 8) + tob(S[1] ^ c1, 8)
        S[0], S[1] = c0, c1
        S = perm(S, 8); i += 16
    last = ct[i:]
    ks = tob(S[0], 8) + tob(S[1], 8)
    plast = bytes(a ^ b for a, b in zip(last, ks))
    pt += plast
    p = pad(plast, 16)
    S[0] ^= le(p[:8]); S[1] ^= le(p[8:])
    S[2] ^= K0; S[3] ^= K1
    S = perm(S, 12)
    S[3] ^= K0; S[4] ^= K1
    t = tob(S[3], 8) + tob(S[4], 8)
    diff = 0
    for a, b in zip(t, tag):
        diff |= a ^ b
    return pt if diff == 0 else None

HASH_IV = 0x0000080100CC0002
XOF_IV = 0x0000080000CC0003

def _sponge(iv, msg, outlen):
    S = perm([iv, 0, 0, 0, 0], 12)
    i = 0
    while len(msg) - i >= 8:
        S[0] ^= le(msg[i:i+8]); S = perm(S, 12); i += 8
    S[0] ^= le(pad(msg[i:], 8))
    out = b""
    while True:
        S = perm(S, 12)
        out += tob(S[0], 8)
        if len(out) >= outlen:
            return out[:outlen]

def hash256(msg):
    return _sponge(HASH_IV, msg, 32)

def xof128(msg, outlen):
    return _sponge(XOF_IV, msg, outlen)

# Ascon-Prf of the Ascon designers (ascon-c crypto_auth/asconprfv13; not part of SP 800-232): a 16-byte key,
# input absorbed 32 bytes per p12, output squeezed 16 bytes per p12.  Written from ascon-c's prf.c and checked
# against its 1,025 known-answer vectors (test/reference/encryption/LWC_PRF_KAT_128_512.txt).
PRF_IV = 6 | (12 << 16) | (12 << 20) | (32 << 40) | (16 << 48)

def prf(key, msg, outlen):
    assert len(key) == 16 and 0 < outlen <= 64
    S = perm([PRF_IV, le(key[:8]), le(key[8:]), 0, 0], 12)
    i = pos = 0
    while len(msg) - pos >= 8:
        S[i] ^= le(msg[pos:pos+8]); pos += 8; i += 1
        if i == 4:
            i = 0; S = perm(S, 12)
    rem = msg[pos:]
    S[i] ^= le(rem) ^ (1 << (8 * len(rem)))
    S[4] ^= 1 << 63
    S = perm(S, 12)
    out = b""; j = 0
    while len(out) < outlen:
        out += tob(S[j], 8); j += 1
        if j == 2:
            j = 0
            if len(out) < outlen: S = perm(S, 12)
    return out[:outlen]

