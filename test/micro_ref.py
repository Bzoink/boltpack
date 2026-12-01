#!/usr/bin/env python3
"""Reference reader for BoltPack Micro archives, written from work/micro-format-spec.md alone.

Used by the creator tests to check what the C and assembly writers produce. It enforces every rule
of the specification it can see in an archive (header CRC, version, flags, block size code, name rules,
block lengths, method rules, file CRC-16, end marker) and decodes BoltLite blocks with its own decoder.
"""
import struct

class MicroError(Exception):
    pass

def crc16(data, c=0):
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c

def lite_decode(src, n):
    """BoltLite (format 7 method 1): flag bytes, short, repeat and explicit match tokens."""
    out = bytearray()
    i = 0
    flags = count = 0
    dist = 0
    while len(out) < n:
        if count == 0:
            if i >= len(src): raise MicroError("block ends inside the flags")
            flags = src[i]; i += 1; count = 8
        bit = flags & 1; flags >>= 1; count -= 1
        if i >= len(src): raise MicroError("block ends early")
        if bit:
            out.append(src[i]); i += 1
            continue
        t = src[i]; i += 1
        if t & 0xC0 == 0:
            dist = ((t >> 3) & 7) + 1; length = (t & 7) + 3
        elif t & 0xC0 == 0x40:
            if dist == 0: raise MicroError("repeat before any match")
            length = (t & 0x3F) + 3
        else:
            if i >= len(src): raise MicroError("block ends inside a token")
            p = ((t & 0x7F) << 8) | src[i]; i += 1
            dist = ((p >> 3) & 0xFFF) + 1; length = (p & 7) + 3
        if dist > len(out) or length > n - len(out): raise MicroError("bad match")
        for _ in range(length):
            out.append(out[-dist])
    if i != len(src): raise MicroError("unused bytes after the block")
    return bytes(out)

def check_name(name, paths=False):
    if not 1 <= len(name) <= 63: raise MicroError("name length")
    try:
        text = name.decode("utf-8")
    except UnicodeDecodeError:
        raise MicroError("name is not UTF-8")
    parts = text.split("/") if paths else [text]
    for part in parts:
        if not part or part in (".", ".."):
            raise MicroError("empty or dot path component")
        for ch in part:
            if ord(ch) < 0x20 or ord(ch) == 0x7F or ch in "/\\" or (paths and ch == ":"):
                raise MicroError("forbidden character in name")
    return text

def parse(blob):
    """Returns a list of dicts: name, data, method, blocks (list of (comp_len, orig_len)), block_code."""
    if len(blob) < 10: raise MicroError("too short")
    if blob[:4] != b"BOLT": raise MicroError("not an archive")
    ver = struct.unpack_from("<H", blob, 4)[0]
    if ver not in (0x0101, 0x0102): raise MicroError("version %04X" % ver)
    code, flags = blob[6], blob[7]
    if struct.unpack_from("<H", blob, 8)[0] != crc16(blob[:8]): raise MicroError("header CRC")
    if flags != 0: raise MicroError("header flags")
    if not 9 <= code <= 13: raise MicroError("block size code")
    bs = 1 << code
    p = 10
    entries = []
    seen = {}
    while True:
        if p >= len(blob): raise MicroError("no end marker")
        nl = blob[p]; p += 1
        if nl == 0: break
        if nl > 63: raise MicroError("reserved name length")
        name = blob[p:p + nl]; p += nl
        if len(name) != nl: raise MicroError("truncated name")
        text = check_name(name, paths=(ver == 0x0102))
        if p + 6 > len(blob): raise MicroError("truncated entry")
        size, method, eflags = struct.unpack_from("<IBB", blob, p); p += 6
        is_dir = ver == 0x0102 and eflags == 1
        if eflags != (1 if is_dir else 0): raise MicroError("entry flags")
        if is_dir and (size != 0 or method != 0): raise MicroError("directory fields")
        if method not in (0, 1): raise MicroError("method %d" % method)
        folded = text.lower()
        for old, old_dir in seen.items():
            if old == folded: raise MicroError("duplicate name")
            if folded.startswith(old + "/") and not old_dir: raise MicroError("file is a path prefix")
            if old.startswith(folded + "/") and not is_dir: raise MicroError("file conflicts with a path")
        seen[folded] = is_dir
        data = bytearray(); blocks = []
        left = 0 if is_dir else size
        while left:
            ol = min(bs, left)
            if p + 2 > len(blob): raise MicroError("truncated block header")
            cl = struct.unpack_from("<H", blob, p)[0]; p += 2
            if not 1 <= cl <= ol: raise MicroError("block length %d for %d" % (cl, ol))
            if method == 0 and cl != ol: raise MicroError("compressed block in a stored entry")
            raw = blob[p:p + cl]; p += cl
            if len(raw) != cl: raise MicroError("truncated block")
            data += raw if cl == ol else lite_decode(raw, ol)
            blocks.append((cl, ol)); left -= ol
        if p + 2 > len(blob): raise MicroError("truncated CRC")
        crc = struct.unpack_from("<H", blob, p)[0]; p += 2
        if crc != crc16(bytes(data)): raise MicroError("file CRC for " + text)
        entries.append(dict(name=text, data=bytes(data), method=method, blocks=blocks,
                            block_code=code, type="dir" if is_dir else "file"))
    return entries

if __name__ == "__main__":
    import sys
    for f in sys.argv[1:]:
        for e in parse(open(f, "rb").read()):
            print("%-20s %8d bytes  method %d  %d blocks" % (e["name"], len(e["data"]), e["method"], len(e["blocks"])))


def build_archive(entries, code=13, version=0x0101, header_flags=0):
    """Make an archive for tests. entries: list of (name_bytes, data, method); blocks are stored raw whatever the
    method number (a method 1 entry may hold raw blocks; any other number is a method the readers do not know)."""
    bs = 1 << code
    hdr = b"BOLT" + struct.pack("<HBB", version, code, header_flags)
    out = bytearray(hdr + struct.pack("<H", crc16(hdr)))
    for entry in entries:
        name, data, method = entry[:3]
        is_dir = len(entry) > 3 and bool(entry[3])
        out += bytes([len(name)]) + name + struct.pack("<IBB", 0 if is_dir else len(data), method,
                                                       1 if is_dir else 0)
        for i in range(0, 0 if is_dir else len(data), bs):
            blk = data[i:i + bs]
            out += struct.pack("<H", len(blk)) + blk
        out += struct.pack("<H", crc16(data))
    out += b"\x00"
    return bytes(out)
