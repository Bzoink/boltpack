# BoltPack Micro archive format 1.2

Status: implemented. Micro 1.2 adds relative paths and directory records;
readers also accept Micro 1.1 archives, which contain flat names only.
The implementation and compatibility tests are in the BoltPack repository.

## 1. Purpose

Micro is a small, sequential archive format for 8-bit machines (6502, Z80,
8080). It carries files and directories with relative paths, stores or
compresses each file in small independent blocks, and checks each file with a
16-bit CRC. Host-side and selected 8-bit tools create it. The full BoltPack
tool converts between Micro and format 7 (section 13).

Goals:

- A reader that fits in a few KB of code and runs in about twice the block
  size of RAM.
- One pass over the archive, no seeking, no table, no trailer.
- Overhead of 11 bytes per archive and `N + 9 + 2 × blocks` bytes per file
  (name length `N`), against 128 and about `97 + 2N + 12 × blocks` for
  format 7.
- Compression is the existing BoltLite bitstream, so no new decoder is needed.

Non-goals: encryption, volume sets, timestamps, permissions, resource forks,
symlinks, 64-bit sizes, random access, strong integrity. Use format 7 for
these features.

The words MUST, MUST NOT, SHOULD and MAY have their usual specification
meaning, as in `specification-2.0.md`.

## 2. Conventions

- All multi-byte integers are little-endian, as in format 7.
- A "byte" is 8 bits. Sizes are in bytes.
- Names are UTF-8 (section 5.2).

## 3. Layout

```text
header (10)
entry*        one per file, each: name_len name size method flags block* crc
end marker    one byte, 0x00
(anything after the end marker is ignored)
```

An archive ends at its end marker. Readers ignore any bytes after it, because
some file systems pad files (CP/M stores files in 128-byte records).

## 4. Header (10 bytes)

| Offset | Size | Field | Description |
| ---: | ---: | --- | --- |
| 0 | 4 | `magic` | ASCII `BOLT` (`42 4F 4C 54`), the same as formats 6, 7 and 8. |
| 4 | 2 | `format_version` | `0x0102`, stored low byte first (`02 01`). See 4.1. |
| 6 | 1 | `block_code` | Block size is `1 << block_code` bytes. MUST be 9 to 13 (512 to 8192). |
| 7 | 1 | `flags` | MUST be zero. Bit 0 is reserved for a future continuation (volume spanning) marker. A reader that sees any bit set MUST stop with an unsupported-feature error. |
| 8 | 2 | `header_crc` | CRC-16 (section 7) of header bytes 0 to 7. |

### 4.1 Format version and variants

`format_version` is a 16-bit value that every reader compares as a whole.
Its low byte is the version number inside a variant, and its high byte
names the variant:

| High byte | Variant | Versions |
| ---: | --- | --- |
| `00` | Standard (full) | `0007` format 7, `0008` format 8 (encrypted) |
| `01` | Micro | `0101` Micro 1.1; `0102` Micro 1.2 (this document) |

Variants other than `00` use their own version numbers, so they do not use
up numbers in the standard sequence. How format 8 ends up is not decided and
does not affect Micro. A reader that does not know a value MUST reject it with
an unsupported-version error. Format 6, 7 and 8 readers already do this: they
compare the whole 16-bit field, so a Micro archive shows up as an unsupported
version, not as a damaged or foreign file.

A Micro 1.2 reader MUST accept `0x0101` and `0x0102`. Version 1.1 has flat
names and requires zero entry flags. Version 1.2 permits paths and directory
records as defined below. A reader MUST reject other versions and MUST NOT try
to read format 7 or 8 volume headers; those need a different reader.

A reader MAY refuse a `block_code` that needs more buffer than it has, and
MUST then report the block size and what it can handle.

## 5. Entries

An entry is one file or directory. Entries appear one after another until the
end marker.

| Field | Size | Description |
| --- | ---: | --- |
| `name_len` | 1 | 1 to 63: length of `name`. `0` is the end marker (end of archive). 64 to 255 are reserved: a reader MUST stop with an unsupported-feature error. |
| `name` | `name_len` | See 5.2. |
| `size` | 4 | Uncompressed size of the file in bytes, 0 to 4,294,967,295. |
| `method` | 1 | 0 = stored, 1 = BoltLite. These are the format 7 method numbers. |
| `flags` | 1 | In 1.1 MUST be zero. In 1.2 bit 0 marks a directory; all other bits are reserved and MUST be zero. |
| `block*` | | Zero or more blocks (section 6). |
| `crc` | 2 | CRC-16 (section 7) of the file's uncompressed bytes. For `size == 0` the value is `0000`. |

For a 1.2 directory entry, `size` MUST be zero, `method` MUST be 0 (stored),
`flags` MUST be 1, there are no blocks, and the CRC MUST be `0000`. A 1.1
reader cannot encounter directory entries because it rejects version 1.2.

### 5.1 File size and blocks

The number of blocks is `ceil(size / block_size)`; an empty file has none.
Every block but the last covers exactly `block_size` uncompressed bytes. The
last covers `size − (blocks − 1) × block_size`. No block length is stored, so
the reader derives it.

### 5.2 Names

A name is a sequence of Unicode characters stored as UTF-8, the same as
format 7. 8-bit systems use many different character sets (ASCII with the high
bit set, PETSCII, ATASCII, ZX Spectrum, JIS-based sets, national variants), and
the code of a character is not the same on each. The archive therefore names
characters, not machine codes, and each reader maps them to its own set.

- 1 to 63 bytes of UTF-8. A writer MUST write valid UTF-8 and MUST NOT use
  control characters (U+0000 to U+001F, U+007F), `/` or `\`.
- The names `.` and `..` MUST NOT be used.
- In 1.1 names are flat. In 1.2 a name is a canonical relative path: `/`
  separates components; paths cannot start or end with `/`, contain `//`, or
  contain `.` or `..` components. Backslash, colon, absolute paths and empty
  components are forbidden. Each component follows the same UTF-8 and
  character rules as a 1.1 name.
- A directory entry names a directory explicitly, including empty
  directories. Writers SHOULD emit parent directories before their children.
  Readers MUST also accept valid entries in any order, creating needed parent
  directories when extracting files.
- Case is preserved. A writer MUST NOT write two names that are equal when
  ASCII letters are compared without regard to case, because many 8-bit
  systems fold case.
- Letters `A`-`Z` and `a`-`z`, digits and the punctuation each system's file
  names allow (at least `.`, `-`, `_`) are the common ground that 8-bit
  readers can usually map. A writer SHOULD keep to it where it can.
- A reader MUST map a name to what its file system can hold (for example 8.3
  upper case, or PETSCII). A reader with no mapping tables for characters above
  U+007F treats each of them as unmappable; it only has to recognise the
  UTF-8 byte sequence. It MUST NOT silently truncate, drop or merge
  characters. If a name cannot be represented, or two names collide after
  mapping, it MUST report this and skip or rename the file by a rule it
  states.
- A name that contains bytes that are not valid UTF-8 is corrupt data.
- Anything a host tool cannot express under these rules is the converter's
  problem (section 13), not the reader's.

### 5.3 Unknown methods

Block framing does not depend on the method, so a reader can skip an entry
whose method it does not know by walking its blocks. It MUST report that the
entry was not extracted. Micro 1 defines methods 0 and 1 only. A later method
number MAY be used only if format 7 defines it with a bitstream that works
within the block size and the 4 KiB window.

## 6. Blocks

| Field | Size | Description |
| --- | ---: | --- |
| `comp_len` | 2 | Number of data bytes that follow. MUST be at least 1 and at most the block's uncompressed length. |
| `data` | `comp_len` | The block's bytes. |

- If `comp_len` equals the block's uncompressed length, `data` is the raw
  bytes.
- If it is smaller, `data` is compressed with the entry's method.
- Method 0 entries MUST use raw blocks only.
- A writer MUST store a block raw when compression does not make it smaller.
- Blocks are independent: no history, and no repeat distance, carries over
  from the previous block.
- A reader MUST check that a compressed block decodes to exactly the
  derived uncompressed length and consumes exactly `comp_len` bytes, and MUST
  treat anything else as corrupt data.
- Blocks have no checksum of their own. A reader therefore MUST make sure that
  malformed `data` cannot write outside its output buffer or read past
  `comp_len`, whatever the bytes are.

## 7. CRC-16

Micro uses CRC-16/XMODEM: polynomial `0x1021`, initial value `0x0000`, no
reflection, no final XOR, bits processed most-significant first. The check
value of the ASCII bytes `123456789` is `0x31C3`. The CRC of zero bytes is
`0x0000`. The value is stored low byte first.

Reference (a table-free bitwise form; any equivalent method is allowed):

```c
unsigned crc16_update(unsigned crc, unsigned char b)
{
    int i;
    crc ^= (unsigned)b << 8;
    for (i = 0; i < 8; i++)
        crc = (crc & 0x8000u) ? ((crc << 1) ^ 0x1021u) : (crc << 1);
    return crc & 0xFFFFu;
}
```

CRC-16/XMODEM is the CRC of the XMODEM transfer protocol, so well-tuned 6502
and Z80 routines already exist. A reader MAY use a 32-byte nibble table, two
256-byte tables, or the bitwise form above. Cycle measurements to choose a
recommended method are not done yet (section 18).

A 16-bit CRC misses a random error with probability 1 in 65,536. It is meant
to catch media and transfer errors on small files, not tampering. Use
format 7 for strong integrity.

## 8. Method 0: stored

All of the entry's blocks are raw.

## 9. Method 1: BoltLite

The block's `data` is the BoltLite bitstream defined in section 3.2 of
`specification-2.0.md` (4 KiB window, flag bytes, short, repeat and explicit
match tokens), unchanged. Each block is one independent BoltLite stream with
its previous-distance state unset. The decoder needs no work memory beyond the
output buffer.

A block size above 4096 does not enlarge the window; matches still reach at
most 4096 bytes back.

## 10. Reading an archive

1. Read the 10-byte header. Check `magic`, `format_version`, `flags`,
   `block_code` and `header_crc`.
2. Loop: read `name_len`. If it is 0, stop: the archive is complete. If it is
   64 or more, stop with an unsupported-feature error.
3. Read `name`, `size`, `method`, `flags`. Validate the name (5.2) and
   `flags`.
4. For each block: read `comp_len`, check it, read `data`, and decode into the
   output buffer. Update the running file CRC over the decoded bytes. Write
   the output.
5. Read `crc` and compare it with the running CRC.
6. If it differs, report a checksum error for this file. Because the CRC
   comes after the data, a reader that writes output while decoding has
   already written the file. It MUST NOT leave that file looking valid: it
   SHOULD delete it, or else MUST report it loudly and name it.
7. If the input ends before the end marker, report a truncated archive, even
   if every file read so far was good.

A reader needs room for one input block and one output block: at most
`2 × block_size` bytes (the compressed form is always smaller than the
raw form).

## 11. Writing an archive

- Choose `block_code` for the smallest reader that must open the archive:
  13 (8 KiB) where memory allows, 12 where it does not. Measurements on
  small 6502 and Z80 programs show 8 KiB blocks cost under 1 percentage
  point against 32 KiB blocks; 4 KiB blocks cost up to about 3 on larger
  programs.
- Emit entries in any order, with unique names (5.2).
- Compress each block independently, and store it raw if not smaller (6).
- Write the file CRC after the blocks, and the end marker last.
- Write no padding after the end marker.

### 11.1 Writing on an 8-bit machine

An 8-bit computer can create Micro archives. The format already allows the
simplest writer:

- **Stored-only writer.** Every entry uses method 0 and raw blocks. It needs
  the header, a copy loop and the CRC-16, and no compressor. This is a
  complete, conforming writer. It is the recommended first writer on a
  machine where compression is slow.
- **Compressing writer (optional).** A greedy encoder with a small hash table
  (about 0.5 to 2 KB) produces the unchanged BoltLite bitstream, so every
  Micro and format 7 reader decodes it. It needs one input block and one
  output block of at most `block_size` bytes each, plus the hash table, and it
  must store a block raw when the result is not smaller (section 6).
  Measurements are in `8bit-decode-only-plan.md` (addendum 5).

The `size` field comes before the data. A writer MUST know the exact number
of bytes before it writes the first block. If it cannot know it in advance
(for example a stream, or a system that gives file sizes only in whole
records or disk blocks) it reads the source twice, or buffers it, or counts
the bytes it actually reads. On CP/M the size of a file is a multiple of 128
bytes; the writer archives those bytes, and a reader restores the same
bytes.

## 12. Limits

| Item | Limit |
| --- | --- |
| Name length | 1 to 63 bytes |
| File size | 4,294,967,295 bytes |
| Block size | 512 to 8192 bytes, a power of two |
| Window | 4096 bytes (BoltLite) |
| Files per archive | not limited by the format |
| Archive size | not limited by the format |

A reader's own limits (disk space, memory, file-name rules) apply on top of
these and are reported to the user, never silently exceeded.

## 13. Conversion with format 7

Conversion is done by the full BoltPack tool on a host, never by an 8-bit
program.

**Micro to format 7** (lossless for what Micro carries):

- Each Micro file becomes a data entry with its blocks unchanged. Each block
  gets a format 7 block header: compressed size, original size, and a CRC-32
  of the compressed bytes. Micro directory records become format 7 directory
  entries, including empty directories.
- `block_size` in the entry header is the Micro block size. Format 7 allows
  any value from 1 to 16,777,216, and writers' usual sizes start at 8 KiB.
- A file's CRC-32 for the entry trailer and the table needs the uncompressed
  bytes, so the tool decodes every file and also checks the
  Micro CRC-16 while doing so. Conversion is therefore a re-wrap of the
  compressed bytes, but not free of decoding.
- No timestamp is set (`MTIME_VALID` clear). A new set ID and the creator
  fields are written by the tool.

**Format 7 to Micro** (lossy; the tool reports every loss):

- Only data entries with methods 0 and 1 can be copied as they are. Other
  methods are decoded and re-encoded.
- Blocks whose size differs from the chosen Micro block size are decoded and
  re-encoded.
- Names must be mapped to the Micro rules (5.2) by the tool, with a refusal
  or a stated rename when a path is too long, contains unsafe components or
  control characters, or collides when ASCII case is ignored.
- Empty directories can be preserved with directory records. Symlinks,
  resource forks, metadata entries, timestamps and permissions are dropped
  and listed.
- Encrypted archives (format 8) must be decrypted first.

## 14. Examples

The block size code is 13 (8192) in both. Header: `42 4F 4C 54 01 01 0D 00 6C E4`.

Example A, a stored file `HI.TXT` containing `HELLO` and a newline (34 bytes):

```text
0000  42 4F 4C 54 01 01 0D 00 6C E4 06 48 49 2E 54 58
0010  54 06 00 00 00 00 00 06 00 48 45 4C 4C 4F 0A B7
0020  A0 00
```

After the header, `06` is the name length, then `HI.TXT`, size
`06 00 00 00`, method `00`, flags `00`, block `06 00` followed by six data
bytes, CRC-16 `B7 A0` (0xA0B7), and the end marker `00`.

Example B, file `A100` of 100 bytes of `A`, compressed with BoltLite
(31 bytes):

```text
0000  42 4F 4C 54 01 01 0D 00 6C E4 04 41 31 30 30 64
0010  00 00 00 01 00 05 00 01 41 07 7F 54 6C 77 00
```

The size is `64 00 00 00`, method `01`, the block is `05 00` followed by
`01 41 07 7F 54`: flag byte `01`, literal `A`, a short match (distance 1,
length 10), a repeat match (length 66) and a repeat match (length 23). The
CRC-16 is `6C 77` (0x776C).

Both examples were checked by a reference parser; the BoltLite bytes of B
were produced with the production encoder and decoded with the production
decoder.

## 15. Overhead

| Archive | Format 7 | Micro |
| --- | ---: | ---: |
| Per archive | 128 | 11 |
| Per file, 12-byte name, one block | about 133 | 23 |
| 20 files, 12-byte names, one block each | about 2,790 | 471 |

## 16. Security notes

- Names are checked before use. In 1.2 paths must be relative and cannot
  contain `.` or `..` components, so extraction cannot climb out of the
  target directory. Readers on flat filesystems must report unsupported
  directory paths instead of silently merging names.
- All lengths are checked against the derived block length and the buffer
  size before copying.
- A hostile file size cannot cause large allocation, because memory depends
  only on `block_size` (at most 8 KiB each for input and output), not on
  `size`. Disk space needed is checked by the reader before extraction where
  the system allows.
- The CRC-16 is not a defence against deliberate modification.

## 17. Compatibility and extension

- The first six bytes are `BOLT` plus a 16-bit version. BoltPack dispatches
  `0x0101` and `0x0102` to a Micro reader; other versions continue through
  normal format detection. A `file(1)` magic entry can identify Micro archives.
- A new version of Micro is a new low byte. A different kind of
  archive is a new variant (`0x02xx`). Bits in header `flags` or entry `flags`
  are for small additions; readers stop on bits they do not know.
- Volume spanning, if wanted, uses header flag bit 0. It is not defined here.
- Micro does not carry encryption. If it ever should, that is a new version
  of Micro, not a combination with format 8.

## 18. Implementation notes

- Micro 1.2 is implemented in BoltPack's full and Mini readers/writers and in
  the standalone Micro tools. Flat-filesystem tools report or skip paths they
  cannot represent; filesystem support varies by target.
- CRC-16 implementation is not part of the wire format; implementations may
  use the bitwise algorithm, tables, or target-specific assembly.
- Creator OS and CPU codes are not stored in Micro. Conversion to format 7
  assigns the converter's creator values.
- Micro has no streaming mode. Writers know each file's size before writing
  its blocks; a future streaming design would require a new version.
