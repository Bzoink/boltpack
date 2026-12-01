# BoltPack archive formats

All BoltPack archives start with `BOLT` and a 16-bit little-endian version.
The version in the header selects the reader. Filename extensions are a
convention and help desktop apps select a format when creating a new archive.

| Version | Usual extension | Specification |
| --- | --- | --- |
| `0x0007` | `.bolt` or `.blt` | [Standard archives and volume sets](specification-2.0.md) |
| `0x0008` | `.bolt` or `.blt` | [Opt-in encrypted archives](encryption.md) |
| `0x0102`, `0x0101` | `.blm` | [Micro 1.2 and 1.1](micro-format-1.2.md) |

## Standard archives

Full BoltPack and [BoltPack Mini](mini.md) use format 7 for standard archives.
Full builds support Stored, BoltLite, BoltLZ and Fluff. Mini uses smaller
blocks and fewer codecs. See the [frontend guide](frontends.md) for volume
set support and other limits by platform.

- Each volume starts with a 32-byte volume header and ends with a 32-byte
  trailer. Both identify the volume set and volume number.
- An entry has a header, payload blocks and a trailer. The entry and block
  checksums validate framing and payloads.
- The file table and end record are in the last volume. They locate entries
  by volume number and offset. A structure never crosses a volume boundary.
- A single-volume archive can be named `backup.bolt`. A volume set uses
  `backup.000`, `backup.001`, and so on, with `backup.bolt` last.

## Encrypted archives

Format 8 is available in selected opt-in builds. Its wire layout is frozen
for both suites. Independent security review is pending. Format 8 adds a
key header and replaces plain entry records with authenticated frames. See the
[encryption guide](encryption.md#a2-building) for build coverage and limits.

## Micro archives

Micro uses a single sequential file, Stored or BoltLite blocks of 512 bytes
through 8 KiB, and a CRC-16 per file. Micro 1.2 supports relative paths and
explicit directories. Micro 1.1 supports flat file names. See the
[Micro frontend guide](frontends.md#micro-archives) for creation and reading
on each class of frontend.

## Retired formats

To extract a format 6 archive, use a release that supports it, such as
[BoltPack 1.11](https://github.com/Bzoink/boltpack/releases/tag/v1.11).
Then create a new archive with the current writer. The
[format 6 specification](https://github.com/Bzoink/boltpack/blob/v1.11/docs/specification-1.0.md)
is available with that release's source.
