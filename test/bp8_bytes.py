#!/usr/bin/env python3
"""Independent writer and reader of format 8 (encrypted) volume sets, written from the draft alone.

Phase 2 oracle (work/boltpack-encryption-plan.md section 13).  It follows work/encryption-format-draft.md
and docs/specification-2.0.md (format 7) and shares no code with the C implementation.  The cryptographic
layer it builds on is the independent model test/bp8_crypto.py (Ascon from test/ascon_oracle.py,
XChaCha20-Poly1305 from the `cryptography` package, BLAKE2b from hashlib).

  write_set(entries, secret, aead, ...) -> Written       volumes (list of bytes) and a trace of every sealed frame
  append_set(volumes, entries, secret, ...) -> Written   single-volume append: revision + 1, chunks never shrink
  read_set(volumes, secret, ...) -> ReadResult           full verification in the normative order of draft 8
  walk_set(volumes) -> list of Frame                     the keyless frame walk (draft 4.2), no key needed

Only method 0 (stored, raw blocks) is written; compression is not part of the encryption layer.  Entropy for
the writer is deterministic: E = BLAKE2b-256("bp8/fixture-E" 00 seed ctr_u64), ctr the process-wide seal
counter, so a C test hook reproduces every frame (fixture_E).  Every choice the draft leaves open is listed in
AMBIGUITIES at the end of this file; each becomes a sentence in the draft.
"""
import hashlib
import hmac
import os
import struct
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bp8_crypto as M

S1, S2 = M.S1, M.S2
VH, KH, BODY0, VT, ENDREC = 32, 52, 84, 32, 48
NL = M.NONCE_LEN
TABLE_MAGIC = b"TBLT"
RECORD_TAIL = 63
CHUNK_LIMIT = {S1: 1048576, S2: 16384}
KDF_CAPS = (262144, 8, 4)           # m_cost_kib, t_cost, lanes (draft 8)
BLOCK_MAX = {S1: 16777216, S2: 32768}


class BpError(Exception):
    """code is the draft's status name without the BP_ERR_ prefix (plus ARG and KEY_BUDGET for writers)."""

    def __init__(self, code, msg=""):
        Exception.__init__(self, "%s: %s" % (code, msg))
        self.code = code
        self.msg = msg


def crc(b):
    return zlib.crc32(bytes(b)) & 0xFFFFFFFF


def fixture_E(seed, ctr):
    return hashlib.blake2b(b"bp8/fixture-E\0" + seed + struct.pack("<Q", ctr), digest_size=32).digest()


def name_valid(name):
    """The format 7 name rules (src/core/archive_name.h): UTF-8, no NUL, not absolute, no drive letter, no
    backslash, no empty / '.' / '..' component, one trailing slash allowed."""
    if not name or name[0:1] == b"/" or (len(name) > 1 and name[1:2] == b":"):
        return False
    try:
        s = name.decode("utf-8")
    except UnicodeDecodeError:
        return False
    if "\0" in s or "\\" in s:
        return False
    parts = s.split("/")
    if parts[-1] == "" and len(parts) > 1:
        parts = parts[:-1]
    return all(p not in ("", ".", "..") for p in parts)


MTIME_VALID = 0x4000


def name_type_valid(name, etype):
    """src/core/archive_name.h: a directory's name ends in a slash, a file's or symlink's does not; sidecars: any."""
    if not name:
        return False
    if etype == 4:
        return name.endswith(b"/")
    if etype in (0, 3):
        return not name.endswith(b"/")
    return etype in (1, 2)


def check_records(recs):
    """The table rules of format 7 (archiver.c vr_read_table, bp_metadata.h): recs is a list of
    (name, entry_type, platform, mtime, flags, original_size, compressed_size).  Raises BpError('CORRUPT')."""
    seen, gname, gtype, res, port = set(), None, None, False, False
    for name, t, plat, mtime, flags, orig, comp in recs:
        if (not name_valid(name) or not name_type_valid(name, t) or (not flags & MTIME_VALID and mtime != 0) or t > 4 or
                (t == 4 and orig != 0) or (orig == 0 and comp != 0)):
            raise BpError("CORRUPT", "entry %r breaks the table rules" % name)
        if t in (0, 3, 4):
            key = name.rstrip(b"/")
            if key in seen:
                raise BpError("CORRUPT", "name %r twice" % name)
            seen.add(key)
            gname, gtype, res, port = name, t, False, False
        else:
            if gname is None or gname != name or (gtype == 4) != name.endswith(b"/"):
                raise BpError("CORRUPT", "sidecar %r without its subject" % name)
            if t == 1:
                if gtype != 0 or res:
                    raise BpError("CORRUPT", "resource fork of %r" % name)
                res = True
            else:
                if gtype not in (0, 4):
                    raise BpError("CORRUPT", "metadata of %r" % name)
                if plat == 0xFE:
                    if port:
                        raise BpError("CORRUPT", "second portable metadata of %r" % name)
                    port = True


# -------------------------------------------------------------------------------------------- the fixed headers

def volume_header(set_id, number, creator=(1, 1, 1, 0)):
    h = b"BOLT" + struct.pack("<HHQH", 8, 0, set_id, number) + bytes(creator) + bytes(6)
    return h + struct.pack("<I", crc(h))


def volume_trailer(set_id, number, last, size):
    t = struct.pack("<QHHIQ", set_id, number, 1 if last else 0, 0, size)
    return t + struct.pack("<I", crc(t)) + b"BVOL"


def key_header(kdf, aead, norm, m, t, lanes, salt, verifier):
    h = M.pack32(kdf, aead, norm, m, t, lanes, salt) + verifier
    return h + struct.pack("<I", crc(h))


def frame_size(aead, pt_len):
    return 8 + NL[aead] + pt_len + 16 + 4


def pack_frame(env, nonce, ct, tag):
    f = env + nonce + ct + tag
    return f + struct.pack("<I", crc(f))


def end_size(aead):
    return NL[aead] + 16 + 16 + ENDREC


class Keys(object):
    def __init__(self, aead, set_id, kdf, norm, m, t, lanes, salt, secret):
        self.aead, self.set_id, self.kdf, self.norm = aead, set_id, kdf, norm
        self.m, self.t, self.lanes, self.salt = m, t, lanes, salt
        self.set8 = struct.pack("<Q", set_id)
        self.master, self.k_seal, self.k_nonce, self.verifier = M.derive(kdf, aead, norm, m, t, lanes, salt, self.set8, secret)
        self.header = key_header(kdf, aead, norm, m, t, lanes, salt, self.verifier)


# ------------------------------------------------------------------------------------------------ the writer

class Sealer(object):
    """Seals frames in archive order with the process-wide counter and the deterministic E of fixture_E."""

    def __init__(self, keys, seed, ctr0, trace):
        self.k, self.seed, self.ctr, self.trace = keys, seed, ctr0, trace

    def seal(self, kind, fflags, extra, pt):
        k = self.k
        env = M.envelope(kind, fflags, k.aead, len(pt))
        E = fixture_E(self.seed, self.ctr)
        nonce, ct, tag = M.seal_frame(k.aead, k.set8, k.k_seal, k.k_nonce, self.ctr, E, env, extra, pt)
        self.trace.append(dict(kind=kind, ctr=self.ctr, E=E, env=env, extra=extra, pt=pt, nonce=nonce, ct=ct, tag=tag))
        self.ctr += 1
        return env, nonce, ct, tag


class Layout(object):
    """Places whole structures on volume bodies (placement rule, format 7 section 2.1)."""

    def __init__(self, volume_size, first=(0, BODY0)):
        self.cap = (volume_size - VT) if volume_size else None
        self.vol, self.pos = first

    def space(self):
        return None if self.cap is None else self.cap - self.pos

    def advance(self):
        """End the current volume early and start the next (nothing to do at the start of an empty body)."""
        if self.pos != BODY0:
            self.vol += 1
            self.pos = BODY0

    def place(self, size):
        if self.cap is not None and self.pos + size > self.cap:
            if self.pos == BODY0:
                raise BpError("ARG", "a structure of %d bytes does not fit an empty volume body (volume size %d)" % (size, self.cap + VT))
            self.vol += 1
            self.pos = BODY0
            if self.pos + size > self.cap:
                raise BpError("ARG", "a structure of %d bytes does not fit an empty volume body (volume size %d)" % (size, self.cap + VT))
        where = (self.vol, self.pos)
        self.pos += size
        return where


def _entry_plan(e, aead, lay, eov_min):
    """Decide the frames of one entry (sizes and places) before anything is sealed."""
    name, payload, bs = e["name"], e["payload"], e["block_size"]
    if not name_valid(name):
        raise BpError("ARG", "invalid entry name %r" % name)
    hdr_pt = 27 + len(name)
    if hdr_pt > M.limits(aead, 1)[1]:
        raise BpError("ARG", "entry name too long for suite %d (%d bytes)" % (aead, len(name)))
    if payload and not 1 <= bs <= BLOCK_MAX[aead]:
        raise BpError("ARG", "block_size %d outside the limit of suite %d" % (bs, aead))
    plan = dict(e=e, header=lay.place(frame_size(aead, hdr_pt)), hdr_pt=hdr_pt, blocks=[])
    left, pos, ov = len(payload), 0, frame_size(aead, 8)
    while left:
        n = min(left, bs)
        sp = lay.space()
        if sp is not None and frame_size(aead, 8 + n) > sp:
            if sp >= max(eov_min, ov + 1) or (lay.pos == BODY0 and sp >= ov + 1):
                n = sp - ov                               # an end-of-volume block that fills the volume exactly
            elif lay.pos != BODY0:
                lay.advance()                             # too little left to be worth a block: end the volume early
                sp = lay.space()
                if frame_size(aead, 8 + n) > sp and sp >= ov + 1:
                    n = sp - ov                           # a block larger than an empty body is cut as well
        plan["blocks"].append((lay.place(frame_size(aead, 8 + n)), pos, n))
        pos += n
        left -= n
    plan["comp"] = sum(frame_size(aead, 8 + n) for (_w, _p, n) in plan["blocks"])
    plan["trailer"] = lay.place(frame_size(aead, 16))
    return plan


def _table_header(entry_count, total_orig):
    return TABLE_MAGIC + struct.pack("<IQ", entry_count, total_orig)


def _record(name, orig, comp, etype, platform, mtime, vol, off, method, hsize, checksum, flags, commit):
    return (struct.pack("<H", len(name)) + name +
            struct.pack("<QQBBQHQBIIH", orig, comp, etype, platform, mtime, vol, off, method, hsize, checksum, flags) + commit)


def _chunk_counts(rec_lens, limit, boundaries):
    """Records per chunk.  Chunk 0 also holds the 16-byte table header.  With `boundaries` (the record counts
    of the existing chunks) those chunks keep their records and the new records go into the last chunk, or
    into new chunks: an append never reduces the number of chunks (draft 6)."""
    counts, sizes, i = [], [], 0
    if boundaries:
        for cnt in boundaries:
            counts.append(cnt)
            sizes.append((16 if not counts[:-1] else 0) + sum(rec_lens[i:i + cnt]))
            i += cnt
    else:
        counts, sizes = [0], [16]
    for ln in rec_lens[i:]:
        if ln > limit:
            raise BpError("ARG", "a table record of %d bytes does not fit a chunk of %d" % (ln, limit))
        if sizes[-1] + ln > limit:
            counts.append(0)
            sizes.append(0)
        counts[-1] += 1
        sizes[-1] += ln
    return counts, sizes


class Written(object):
    pass


# test hooks for a malicious or buggy WRITER (the reader must refuse what it produces): never set by the library
HOOK = {}


def write_set(entries, secret, aead, kdf=0, norm=0, m=0, t=0, lanes=0, salt=bytes(range(16)), set_id=0x1122334455667788,
              seed=b"fixture", ctr0=0, volume_size=None, chunk_limit=None, eov_min=512, creator=(1, 1, 1, 0)):
    """entries: dicts with name (bytes), payload (bytes), block_size, entry_type, platform, mtime, flags."""
    keys = Keys(aead, set_id, kdf, norm, m, t, lanes, salt, secret)
    return _write(keys, entries, seed, ctr0, volume_size, chunk_limit or CHUNK_LIMIT[aead], eov_min, creator, 0, None)


def _write(keys, entries, seed, ctr0, volume_size, chunk_limit, eov_min, creator, revision, old):
    aead = keys.aead
    res = Written()
    res.keys, res.trace, res.revision = keys, [], revision
    sealer = Sealer(keys, seed, ctr0, res.trace)
    lay = Layout(volume_size, old["first"] if old else (0, BODY0))
    try:
        check_records([(e["name"], e["entry_type"], e["platform"], e["mtime"], e["flags"], len(e["payload"]), 0 if not e["payload"] else 1) for e in entries])
    except BpError as err:
        raise BpError("ARG", err.msg)
    plans = [_entry_plan(e, aead, lay, eov_min) for e in entries]
    new_recs = [2 + len(p["e"]["name"]) + RECORD_TAIL for p in plans]
    all_lens = (list(old["rec_lens"]) if old else []) + new_recs
    counts, csizes = _chunk_counts(all_lens, chunk_limit, old["boundaries"] if old else None)
    for sz in csizes:
        if sz > M.limits(aead, 4)[1]:
            raise BpError("ARG", "table chunk of %d bytes exceeds the limit %d" % (sz, M.limits(aead, 4)[1]))
    # the key-use budget (draft 9.1), before anything is sealed
    add_frames = sum(2 + len(p["blocks"]) for p in plans) + len(counts) + 1
    add_bytes = (sum(frame_size(aead, p["hdr_pt"]) + p["comp"] + frame_size(aead, 16) for p in plans) +
                 sum(frame_size(aead, s) for s in csizes) + end_size(aead))
    if old is None:
        ok = M.budget_ok(aead, 0, 0, 0, 0, add_frames, add_bytes)
    else:
        ok = M.budget_ok(aead, old["frames"], old["bytes"], old["revision"], old["nchunks"], add_frames, add_bytes)
    if not ok:
        raise BpError("KEY_BUDGET", "the key-use budget (draft 9.1) would be exceeded; rewrite the set under a new salt")

    items = list(old["items"]) if old else []
    records = list(old["records"]) if old else []
    total_orig = old["total_orig"] if old else 0
    for p in plans:
        e = p["e"]
        name, payload = e["name"], e["payload"]
        tags = []
        pt = (struct.pack("<H", len(name)) + name +
              struct.pack("<QBIBBQH", len(payload), 0, e["block_size"] if payload else 0, e["entry_type"], e["platform"], e["mtime"], e["flags"]))
        env, nonce, ct, tag = sealer.seal(1, 0, b"", pt)
        items.append(p["header"] + (pack_frame(env, nonce, ct, tag),))
        tags.append(tag)
        entry_id = nonce[:16]
        nb = len(p["blocks"])
        for i, (where, pos, n) in enumerate(p["blocks"]):
            env, nonce2, ct, tag = sealer.seal(2, HOOK.get("last_flag", lambda i, nb: 1 if i == nb - 1 else 0)(i, nb), entry_id + struct.pack("<I", i),
                                               struct.pack("<II", n, n) + payload[pos:pos + n])
            items.append(where + (pack_frame(env, nonce2, ct, tag),))
            tags.append(tag)
        env, nonce3, ct, tag = sealer.seal(3, 0, entry_id + struct.pack("<I", nb), struct.pack("<QII", p["comp"], nb, crc(payload)))
        items.append(p["trailer"] + (pack_frame(env, nonce3, ct, tag),))
        tags.append(tag)
        records.append(_record(name, len(payload), p["comp"], e["entry_type"], e["platform"], e["mtime"], p["header"][0], p["header"][1],
                               0, frame_size(aead, p["hdr_pt"]), crc(payload), e["flags"], M.commit(aead, tags)))
        total_orig += len(payload)
    # the table chunks
    table_first, tags4, stored, i = None, [], bytearray(), 0
    for ci, cnt in enumerate(counts):
        body = b"".join(records[i:i + cnt])
        i += cnt
        pt = (_table_header(len(records), total_orig) if ci == 0 else b"") + body
        where = lay.place(frame_size(aead, len(pt)))
        table_first = table_first or where
        env, nonce, ct, tag = sealer.seal(4, 0, struct.pack("<III", ci, len(counts), revision), pt)
        fb = pack_frame(env, nonce, ct, tag)
        items.append(where + (fb,))
        tags4.append(tag)
        stored += fb
    thash = M.table_hash(aead, tags4)
    # the end structure: one structure
    where = lay.place(end_size(aead))
    last_vol = where[0]
    rec = struct.pack("<QHHIQQII", keys.set_id, last_vol + 1, table_first[0], crc(bytes(stored)), table_first[1], len(stored),
                      len(records), revision)
    rec += struct.pack("<I", crc(rec)) + b"TLOB"
    env, nonce, ct, tag = sealer.seal(5, 0, rec + thash, b"")
    items.append(where + (nonce + tag + thash + rec,))
    res.ctr_end = sealer.ctr
    res.volumes = _assemble(keys, creator, items, last_vol)
    res.records, res.chunk_counts, res.table_size = records, counts, len(stored)
    res.entry_count, res.total_orig = len(records), total_orig
    res.frames, res.bytes = len(items), sum(len(it[2]) for it in items)
    return res


def _assemble(keys, creator, items, last_vol):
    bodies = [bytearray() for _ in range(last_vol + 1)]
    for vol, off, data in sorted(items, key=lambda x: (x[0], x[1])):
        b = bodies[vol]
        if len(b) + BODY0 != off:
            raise AssertionError("layout gap on volume %d: have %d, next at %d" % (vol, len(b) + BODY0, off))
        b += data
    out = []
    for v, b in enumerate(bodies):
        size = BODY0 + len(b) + VT
        out.append(volume_header(keys.set_id, v, creator) + keys.header + bytes(b) +
                   volume_trailer(keys.set_id, v, v == last_vol, size))
    return out


# ------------------------------------------------------------------------------------------ reading: structure

class Frame(object):
    __slots__ = ("vol", "off", "kind", "fflags", "ln", "size", "nonce", "ct", "tag", "raw")


def _body_end(raw):
    return len(raw) - VT


def _parse_frame(vols, aead, vol, off, kinds):
    """The keyless checks of draft 4 / 8: envelope, zero bytes, kind, per-kind length limits, fcrc."""
    raw = vols[vol]
    be = _body_end(raw)
    if off + 8 > be:
        raise BpError("CORRUPT", "frame envelope beyond the volume body (volume %d offset %d)" % (vol, off))
    kind, ff, z0, z1, ln = struct.unpack_from("<BBBBI", raw, off)
    nl = NL[aead]
    if kind not in kinds or z0 or z1 or (ff & ~1) or (ff and kind != 2):
        raise BpError("CORRUPT", "bad frame envelope at volume %d offset %d" % (vol, off))
    lim = M.limits(aead, kind)
    pt = ln - nl - 16
    if ln < nl + 16 or not lim or not lim[0] <= pt <= lim[1]:
        raise BpError("CORRUPT", "frame length %d outside the limits of kind %d" % (ln, kind))
    size = 8 + ln + 4
    if off + size > be:
        raise BpError("CORRUPT", "frame extends beyond the volume body (volume %d offset %d)" % (vol, off))
    if crc(raw[off:off + size - 4]) != struct.unpack_from("<I", raw, off + size - 4)[0]:
        raise BpError("CORRUPT", "fcrc mismatch at volume %d offset %d" % (vol, off))
    f = Frame()
    f.vol, f.off, f.kind, f.fflags, f.ln, f.size = vol, off, kind, ff, ln, size
    f.nonce = bytes(raw[off + 8:off + 8 + nl])
    f.ct = bytes(raw[off + 8 + nl:off + 8 + ln - 16])
    f.tag = bytes(raw[off + 8 + ln - 16:off + 8 + ln])
    f.raw = bytes(raw[off:off + size])
    return f


def _advance(vols, vol, off, size):
    """Placement rule: a structure that ends exactly at the end of a volume body is followed by offset 84 of the next."""
    end = off + size
    if end == _body_end(vols[vol]) and vol + 1 < len(vols):
        return vol + 1, BODY0
    return vol, end


def _end_start(vols, aead):
    return len(vols[-1]) - VT - end_size(aead)


def walk_frames(vols, aead, start, stop, kinds=(1, 2, 3, 4)):
    """Frames from `start` until the position `stop` is reached exactly (the keyless walk)."""
    out, (vol, off) = [], start
    while (vol, off) != stop:
        if vol > stop[0] or (vol == stop[0] and off > stop[1]):
            raise BpError("CORRUPT", "frame walk overshoots the end structure")
        f = _parse_frame(vols, aead, vol, off, kinds)
        out.append(f)
        vol, off = _advance(vols, vol, off, f.size)
    return out


def walk_set(vols):
    """The keyless structure walk of a complete set: every frame in archive order (needs the end structure's
    distance from the end of the last volume, hence the suite id from the key header, no key)."""
    aead = vols[0][VH + 6]
    return walk_frames(vols, aead, (0, BODY0), (len(vols) - 1, _end_start(vols, aead)))


# ---------------------------------------------------------------------------------------------- reading: checks

class ReadResult(object):
    pass


def _check_volume(raw, secret_given, allow_plain):
    if len(raw) < 8 or raw[:4] != b"BOLT":
        raise BpError("NOT_ARCHIVE", "not a BoltPack volume")
    ver = struct.unpack_from("<H", raw, 4)[0]
    if ver == 7:
        if secret_given and not allow_plain:
            raise BpError("NOT_ENCRYPTED", "a secret was supplied but this archive is format 7 (unencrypted)")
        raise BpError("UNSUPPORTED", "format 7 is outside this oracle")
    if ver != 8:
        raise BpError("VERSION", "format version %d" % ver)
    if len(raw) < BODY0 + VT:
        raise BpError("TRUNCATED", "volume shorter than its fixed parts")
    flags, set_id, number = struct.unpack_from("<HQH", raw, 6)
    if crc(raw[:28]) != struct.unpack_from("<I", raw, 28)[0] or flags or any(raw[22:28]) or set_id == 0 or number > 999:
        raise BpError("CORRUPT", "volume header")
    t = raw[-VT:]
    tset, tnum, tflags, tres, tsize, tcrc, tmagic = struct.unpack("<QHHIQI4s", t)
    if tmagic != b"BVOL" or crc(t[:24]) != tcrc:
        raise BpError("TRUNCATED", "no valid volume trailer at the end of the file (most often a cut-off or extended volume)")
    if tres or tflags & ~1:
        raise BpError("CORRUPT", "volume trailer reserved fields")
    if tset != set_id or tnum != number:
        raise BpError("CORRUPT", "volume trailer does not match the header")
    if tsize != len(raw):
        raise BpError("TRUNCATED", "volume size %d in the trailer, %d bytes in the file" % (tsize, len(raw)))
    return dict(set_id=set_id, number=number, last=bool(tflags & 1))


def _check_key_header(kh, caps=KDF_CAPS):
    """The order of bp_keyparams_check: the defined pair, then the consistency of the fields, then the reader's limits."""
    magic, kv, kdf, aead, slots, m, t, lanes, norm = struct.unpack_from("<4sBBBBIHBB", kh, 0)
    if magic != b"BKEY" or crc(kh[:48]) != struct.unpack_from("<I", kh, 48)[0]:
        raise BpError("CORRUPT", "key header")
    if kv != 1:
        raise BpError("VERSION", "key_version %d" % kv)
    if slots != 1:
        raise BpError("CORRUPT", "slot_count %d" % slots)
    if (kdf, aead) not in ((1, S1), (0, S2), (0, S1)):
        raise BpError("UNSUPPORTED_CIPHER", "kdf %d with aead %d is not a defined pair" % (kdf, aead))
    if kdf == 0 and (m or t or lanes or norm):
        raise BpError("CORRUPT", "cost or norm_version fields with kdf 0")
    if kdf == 1:
        if norm != 1 or lanes < 1 or t < 1 or m < 8 * lanes:
            raise BpError("CORRUPT", "Argon2id parameters no conforming writer writes")
        if m > caps[0] or t > caps[1] or lanes > caps[2]:
            raise BpError("UNSUPPORTED_CIPHER", "Argon2id cost m=%d t=%d lanes=%d above the reader's limits" % (m, t, lanes))
    return dict(kdf=kdf, aead=aead, m=m, t=t, lanes=lanes, norm=norm, salt=bytes(kh[16:32]), verifier=bytes(kh[32:48]))


def read_set(vols, secret=None, allow_plain=False, caps=KDF_CAPS, only=None, compressed_ok=False):
    """Verify and read a set.  `secret` is the 32-byte key (kdf 0) or the password bytes (kdf 1).  `only`: a set
    of entry names for an indexed read (the others are not opened, the checks of the chosen ones are not reduced)."""
    infos = [_check_volume(v, secret is not None, allow_plain) for v in vols]
    infos_sorted = sorted(range(len(vols)), key=lambda i: infos[i]["number"])
    vols = [vols[i] for i in infos_sorted]
    infos = [infos[i] for i in infos_sorted]
    n = len(vols)
    if any(i["set_id"] != infos[0]["set_id"] for i in infos) or [i["number"] for i in infos] != list(range(n)):
        raise BpError("VOLUME", "volumes of another set, or missing or duplicate volume numbers")
    if any(i["last"] != (k == n - 1) for k, i in enumerate(infos)):
        raise BpError("CORRUPT", "last-volume flags do not match the volume count")
    set_id = infos[0]["set_id"]
    khs = [bytes(v[VH:VH + KH]) for v in vols]
    p = _check_key_header(khs[0], caps)
    for k in range(1, n):
        _check_key_header(khs[k], caps)
        if khs[k] != khs[0]:
            raise BpError("CORRUPT", "key headers of volumes 0 and %d differ" % k)
    aead = p["aead"]
    if secret is None:
        raise BpError("PASSWORD", "a secret is needed")
    if p["kdf"] == 0 and len(secret) != 32:
        raise BpError("ARG", "a kdf 0 secret is 32 bytes")
    set8 = struct.pack("<Q", set_id)
    master, k_seal, k_nonce, verifier = M.derive(p["kdf"], aead, p["norm"], p["m"], p["t"], p["lanes"], p["salt"], set8, secret)
    if not hmac.compare_digest(verifier, p["verifier"]):
        raise BpError("PASSWORD", "wrong secret, or the key header was altered")
    nl = NL[aead]

    # the end structure: crc, magic and tag before any locator field is used
    last = vols[-1]
    es = _end_start(vols, aead)
    if es < BODY0:
        raise BpError("CORRUPT", "no room for the end structure")
    nonce, tag = bytes(last[es:es + nl]), bytes(last[es + nl:es + nl + 16])
    thash = bytes(last[es + nl + 16:es + nl + 32])
    rec = bytes(last[es + nl + 32:es + nl + 32 + ENDREC])
    (r_set, r_vc, r_tv, r_tcrc, r_toff, r_tsize, r_count, r_rev, r_ecrc, r_magic) = struct.unpack("<QHHIQQIIII", rec)
    if r_magic != 0x424F4C54 or crc(rec[:40]) != r_ecrc:
        raise BpError("CORRUPT", "end record")
    env5 = M.envelope(5, 0, aead, 0)
    if M.open_frame(aead, set8, k_seal, env5, rec + thash, nonce, b"", tag) is None:
        raise BpError("CORRUPT", "end structure authentication failed")
    if r_set != set_id or r_vc != n or r_tv >= n or not BODY0 <= r_toff <= _body_end(vols[r_tv]):
        raise BpError("CORRUPT", "end record fields")

    # the table chunks, from the authenticated locator
    frames4 = walk_frames(vols, aead, (r_tv, r_toff), (n - 1, es), kinds=(4,))
    if not frames4:
        raise BpError("CORRUPT", "no table chunk")
    if M.table_hash(aead, [f.tag for f in frames4]) != thash:
        raise BpError("CORRUPT", "table_hash mismatch")
    stored = b"".join(f.raw for f in frames4)
    if len(stored) != r_tsize or crc(stored) != r_tcrc:
        raise BpError("CORRUPT", "table size or table_crc")
    plains = []
    for i, f in enumerate(frames4):
        env = f.raw[:8]
        pt = M.open_frame(aead, set8, k_seal, env, struct.pack("<III", i, len(frames4), r_rev), f.nonce, f.ct, f.tag)
        if pt is None:
            raise BpError("CORRUPT", "table chunk %d failed authentication" % i)
        plains.append(pt)
    if r_count > r_tsize // RECORD_TAIL or len(plains[0]) < 16:
        raise BpError("CORRUPT", "entry_count")
    magic, t_count, t_total = struct.unpack_from("<4sIQ", plains[0], 0)
    if magic != TABLE_MAGIC or t_count != r_count:
        raise BpError("CORRUPT", "table header")
    recs, boundaries = [], []
    for ci, pt in enumerate(plains):
        pos, cnt = (16 if ci == 0 else 0), 0
        while pos < len(pt):
            if pos + 2 > len(pt):
                raise BpError("CORRUPT", "table record split across chunks")
            nlen = struct.unpack_from("<H", pt, pos)[0]
            if pos + 2 + nlen + RECORD_TAIL > len(pt):
                raise BpError("CORRUPT", "table record split across chunks")
            name = bytes(pt[pos + 2:pos + 2 + nlen])
            (orig, comp, etype, plat, mtime, rvol, roff, method, hsize, csum, flags) = struct.unpack_from("<QQBBQHQBIIH", pt, pos + 2 + nlen)
            commit = bytes(pt[pos + 2 + nlen + 45 + 2:pos + 2 + nlen + RECORD_TAIL])
            recs.append(dict(name=name, orig=orig, comp=comp, entry_type=etype, platform=plat, mtime=mtime, vol=rvol, off=roff,
                             method=method, hsize=hsize, checksum=csum, flags=flags, commit=commit, raw=bytes(pt[pos:pos + 2 + nlen + RECORD_TAIL])))
            pos += 2 + nlen + RECORD_TAIL
            cnt += 1
        boundaries.append(cnt)
    if len(recs) != r_count or sum(r["orig"] for r in recs) != t_total:
        raise BpError("CORRUPT", "table record count or total_orig")
    check_records([(r["name"], r["entry_type"], r["platform"], r["mtime"], r["flags"], r["orig"], r["comp"]) for r in recs])
    prev = (-1, -1)
    for k, r in enumerate(recs):
        loc = (r["vol"], r["off"])
        if loc <= prev or (k == 0 and loc != (0, BODY0)):
            raise BpError("CORRUPT", "record locations are not strictly increasing from (0, %d)" % BODY0)
        prev = loc

    # the entries
    res = ReadResult()
    res.entries = []
    for r in recs:
        if only is not None and r["name"] not in only:
            continue
        res.entries.append(_read_entry(vols, aead, set8, k_seal, r, compressed_ok))
    res.revision, res.volume_count, res.set_id, res.aead, res.kdf = r_rev, n, set_id, aead, p["kdf"]
    res.records, res.boundaries, res.table_first, res.total_orig = recs, boundaries, (r_tv, r_toff), t_total
    res.nchunks = len(frames4)
    res.frames = sum(1 for _ in walk_set(vols)) + 1
    res.bytes = sum(len(v) - BODY0 - VT for v in vols)
    res.keys = (k_seal, k_nonce)
    res.salt, res.norm, res.kdfparams = p["salt"], p["norm"], (p["m"], p["t"], p["lanes"])
    return res


def _read_entry(vols, aead, set8, k_seal, r, compressed_ok=False):
    vol, off = r["vol"], r["off"]
    if vol >= len(vols) or off < BODY0 or off >= _body_end(vols[vol]):
        raise BpError("CORRUPT", "entry location")
    frames = []
    f = _parse_frame(vols, aead, vol, off, (1,))
    frames.append(f)
    vol, off = _advance(vols, f.vol, f.off, f.size)
    while True:
        f = _parse_frame(vols, aead, vol, off, (2, 3))
        frames.append(f)
        vol, off = _advance(vols, f.vol, f.off, f.size)
        if f.kind == 3:
            break
    hdr, blocks, trl = frames[0], frames[1:-1], frames[-1]
    # keyless derivations
    entry_id = hdr.nonce[:16]
    nb = len(blocks)
    for i, b in enumerate(blocks):
        if bool(b.fflags & 1) != (i == nb - 1):
            raise BpError("CORRUPT", "last-block flag does not match the frame walk")
    if M.commit(aead, [f.tag for f in frames]) != r["commit"]:
        raise BpError("CORRUPT", "commit of entry %r does not match its frames" % r["name"])
    if hdr.size != r["hsize"]:
        raise BpError("CORRUPT", "header_size of the record")
    pt = M.open_frame(aead, set8, k_seal, hdr.raw[:8], b"", hdr.nonce, hdr.ct, hdr.tag)
    if pt is None:
        raise BpError("CORRUPT", "entry header failed authentication")
    nlen = struct.unpack_from("<H", pt, 0)[0]
    if len(pt) != 27 + nlen:
        raise BpError("CORRUPT", "entry header length")
    name = bytes(pt[2:2 + nlen])
    (orig, method, bsize, etype, plat, mtime, flags) = struct.unpack_from("<QBIBBQH", pt, 2 + nlen)
    if (name, orig, method, etype, plat, mtime, flags) != (r["name"], r["orig"], r["method"], r["entry_type"], r["platform"], r["mtime"], r["flags"]):
        raise BpError("CORRUPT", "entry header does not match its table record")
    if not name_valid(name):
        raise BpError("CORRUPT", "unsafe entry name %r" % name)
    if method != 0 and not compressed_ok:
        raise BpError("UNSUPPORTED", "this oracle reads stored entries only")
    if (orig == 0) != (nb == 0):
        raise BpError("CORRUPT", "blocks and original_size disagree")
    payload = bytearray()
    for i, b in enumerate(blocks):
        bpt = M.open_frame(aead, set8, k_seal, b.raw[:8], entry_id + struct.pack("<I", i), b.nonce, b.ct, b.tag)
        if bpt is None:
            raise BpError("CORRUPT", "block %d failed authentication" % i)
        bo, bc = struct.unpack_from("<II", bpt, 0)
        if bo == 0 or bc == 0 or bc > bo or (bc != bo and method == 0) or len(bpt) != 8 + bc or bo > bsize:
            raise BpError("CORRUPT", "block sizes")
        first_in_vol = b.off == BODY0
        last_in_vol = b.off + b.size == _body_end(vols[b.vol])
        if bo < bsize and i != nb - 1 and not (first_in_vol or last_in_vol):
            raise BpError("CORRUPT", "a short block that is neither the last, nor first or last in its volume")
        payload += bpt[8:] if method == 0 else bytes(bo)   # compressed blocks are not decoded here: a placeholder of the decoded size
    if len(payload) != orig:
        raise BpError("CORRUPT", "the blocks do not add up to original_size")
    tpt = M.open_frame(aead, set8, k_seal, trl.raw[:8], entry_id + struct.pack("<I", nb), trl.nonce, trl.ct, trl.tag)
    if tpt is None:
        raise BpError("CORRUPT", "entry trailer failed authentication")
    tcomp, tcount, tcrc = struct.unpack("<QII", tpt)
    if tcomp != sum(b.size for b in blocks) or tcomp != r["comp"] or tcount != nb or tcrc != r["checksum"]:
        raise BpError("CORRUPT", "entry trailer does not match the walk and the table record")
    if method == 0 and crc(payload) != tcrc:
        raise BpError("CHECKSUM", "payload CRC-32 mismatch")
    return dict(name=name, payload=bytes(payload), entry_type=etype, platform=plat, mtime=mtime, flags=flags, block_size=bsize,
                blocks=nb, vol=r["vol"], off=r["off"])


# -------------------------------------------------------------------------------------------------- append

def append_set(vols, entries, secret, seed=b"append", ctr0=0, chunk_limit=None, eov_min=512, creator=(1, 1, 1, 0)):
    """Append entries to a single-volume set: verifies the set, keeps its key header, set id and salt, writes the new entries
    over the old table and end structure, rewrites the table (existing chunk boundaries kept) and the end structure, revision + 1."""
    if len(vols) != 1:
        raise BpError("ARG", "this oracle appends to single-volume sets only (format 7 section 9.5)")
    cur = read_set(vols, secret)
    k_seal, k_nonce = cur.keys
    keys = Keys.__new__(Keys)
    keys.aead, keys.set_id, keys.kdf, keys.norm = cur.aead, cur.set_id, cur.kdf, cur.norm
    keys.m, keys.t, keys.lanes = cur.kdfparams
    keys.salt, keys.set8, keys.k_seal, keys.k_nonce = cur.salt, struct.pack("<Q", cur.set_id), k_seal, k_nonce
    keys.header = bytes(vols[0][VH:VH + KH])
    keys.verifier = keys.header[32:48]
    toff = cur.table_first[1]
    items = [(0, BODY0, bytes(vols[0][BODY0:toff]))]
    old = dict(first=(0, toff), items=items, records=[r["raw"] for r in cur.records], rec_lens=[len(r["raw"]) for r in cur.records],
               boundaries=cur.boundaries, total_orig=cur.total_orig, frames=cur.frames, bytes=cur.bytes, nchunks=cur.nchunks,
               revision=cur.revision)
    return _write(keys, entries, seed, ctr0, None, chunk_limit or CHUNK_LIMIT[cur.aead], eov_min, creator, cur.revision + 1, old)


# -------------------------------------------------------------------------------------------------- dumping

def annotate(raw):
    """A human-checkable dump of one volume: (offset, size, field, hex) rows, parsed with struct only (no code from the reader)."""
    rows = [(0, 32, "volume header", raw[:32]), (32, 52, "key header", raw[32:84])]
    aead = raw[38]
    nl = NL[aead]
    pos, end = BODY0, len(raw) - VT
    last = bool(struct.unpack_from("<H", raw, len(raw) - 22)[0] & 1)
    es = len(raw) - VT - end_size(aead)
    while pos < (es if last else end):
        kind, ff, _z, ln = struct.unpack_from("<BBHI", raw, pos)
        size = 8 + ln + 4
        names = {1: "entry header frame", 2: "block frame", 3: "entry trailer frame", 4: "table chunk frame"}
        rows.append((pos, size, "%s (kind %d, fflags %d, len %d, nonce %d, ciphertext %d, tag 16, fcrc 4)" % (names[kind], kind, ff, ln, nl, ln - nl - 16), raw[pos:pos + size]))
        pos += size
    if last:
        rows.append((es, end_size(aead), "end structure (end_nonce %d, end_tag 16, table_hash 16, end record 48)" % nl, raw[es:es + end_size(aead)]))
    rows.append((len(raw) - VT, VT, "volume trailer", raw[-VT:]))
    return rows


AMBIGUITIES = """
Choices this oracle made where the draft was silent or mixed (each is to become a sentence in the draft):
 1. table_offset in the end record is the file offset, within table_volume's file, of the first table chunk frame (as format 7:
    an offset within the volume), not a stream count; table_size is the sum of the chunk frame sizes, across volumes.
 2. Statuses for key header validation, in the order of bp_keyparams_check: magic or header_crc wrong -> CORRUPT; key_version != 1 -> VERSION;
    slot_count != 1 -> CORRUPT; an undefined (kdf, aead) pair -> UNSUPPORTED_CIPHER; kdf 0 with a nonzero cost or norm_version, or kdf 1 with
    norm_version != 1, a zero lanes or passes field, or m < 8 * lanes -> CORRUPT (no conforming writer writes them); an Argon2id cost above the
    reader's limits -> UNSUPPORTED_CIPHER.
 3. As the shipped format 7 reader (v7_check_volume), a trailer whose magic or crc is wrong, whatever the reason (junk appended, a cut-off file), is
    TRUNCATED; reserved or flag bits set in a valid trailer are CORRUPT; a valid trailer whose volume_size differs from the file size is TRUNCATED.
 4. The budget's present counts include the end structure as one frame and the bytes it occupies (it is sealed once per revision).
 5. A writer places an end-of-volume block when at least max(512, overhead + 1) bytes of body remain (eov_min), and the next volume
    continues with a full block from the next payload byte; a smaller remainder ends the volume early.
 6. An append reuses the key header bytes, set_id and salt, rewrites from the old table's first frame, keeps the chunk boundaries, adds
    records to the last chunk or to new chunks, and the new frames use fresh E (a new seed and counter).
 7. A reader checks, per entry, in this order: frame walk (fcrc, lengths), last-block flags, commit, then opens the header, the blocks
    and the trailer; an entry is returned only after all of them verify.
"""

if __name__ == "__main__":
    print(AMBIGUITIES)
