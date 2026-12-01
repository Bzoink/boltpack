# BoltPack Mini

BoltPack mini is a stripped-down variant of BoltPack that targets 16-bit
systems — DOS (8086+), CP/M-86, Windows 3.x (Win16), and OS/2 1.x — where
`sizeof(int) == 2`. It reads and writes the standard `.bolt` format so archives
are fully interchangeable with the full build. Fluff is removed from the
dependency graph entirely. Method 1 (BoltLite) is available on all mini targets and
is the default compression method on the 16-bit frontends; method 2 (boltlz)
remains available only on the 32/64-bit mini builds (16-bit mini builds
decompress boltlz via the shared `boltlz_decomp.c` decoder).
The binary is named `bpmini.exe` (or `bpmini.cmd` on CP/M-86) to
fit within the 8.3 filename limit.

---

## Design Goals

| Goal                         | Detail                                                                       |
| ---------------------------- | ---------------------------------------------------------------------------- |
| 16-bit platform compilation  | Watcom C compact model (`-mc`, 8086), Aztec C 86 (CP/M), MSVC 1.5 (OS/2 1.x) |
| Standard `.bolt` format      | Archives are interchangeable with the full build                             |
| Always display archive stats | `l` and `i` always show sizes and counts, even beyond mini limits            |
| Graceful capability limits   | Unsupported operations print a message and exit — no silent fail             |
| No fluff dependency          | `fluff.c`, `fluff.h` never appear in the mini build graph                    |
| UTF-8 path storage           | Archive format is always UTF-8; display sanitises non-ASCII                  |

---

## Capability Limits

| Capability | Mini limit | Notes |
| --- | --- | --- |
| Compression methods | 0 (stored), 1 (BoltLite), 2 (boltlz) | Methods 3 (Fluff) and above return unsupported-method; BoltLZ compression is unavailable on 16-bit mini builds |
| Block size | 8 KB – 32 KB | `-b` option is capped at 32 KB (`BP_MINI_MAX_BLOCK_SIZE`) |
| Files per archive | ≤ 65 535 | Create rejects entry 65 536 and above |
| Uncompressed file size | ≤ 4 GB | `original_size.hi != 0` triggers error; display still shows the size |
| Practical archive size | ≤ 2 GB | `bp_off_t` is `long` on DOS; `fseek`/`ftell` cap at 2 GB |
| Commands | `c`, `x`, `l`, `t`, `i` | `a` (append), `d` (delete), `-F` (Fluff) → unsupported message |

For format 7, the `l` and `i` commands enumerate and display entries and sizes
even when the archive exceeds the extraction limits.

## Micro archives

On Linux, Mini can list, test, inspect and extract Micro archives. To create
one, pass individual regular files with relative paths. Select Stored with
`-m0` or BoltLite with `-m1`. The block size option uses the joined spelling
shown below.

```sh
bpmini c --micro -m1 -b2k transfer.blm FILE.TXT
bpmini x transfer.blm received
```

DOS16, Win16, OS/2 1.x and CP/M-86 build a companion program for Micro
alongside `BPMINI`. The programs detect the archive format and direct the
user to the companion when needed.

```text
BPMICRO C -m1 TRANSFER.BLM FILE.TXT
BPMICRO X TRANSFER.BLM
```

On these systems, Stored (`-m0`) is the default for `C`. Use `L` to list,
`T` to test and `I` to inspect. Extraction uses the leaf name of each file,
reports and skips directory records, and refuses duplicate output names or
existing files. DOS16, Win16 and OS/2 can take an existing destination
directory as the last argument to `X`. CP/M-86 extracts to the current
directory.

## Encrypted archives

Use `ENABLE_ENCRYPTION=1` with `linuxmini`, `dos16`, `win16`, `os2-16` or
`cpm86` to build a Mini executable with format 8 support in a separate
`build/*-enc` directory. The 16-bit targets use the large memory model for
these builds. CP/M-86 requires the large-model library from its Open Watcom
fork. See [building Mini](BUILD.md) for toolchain setup.

```text
bpmini c BACKUP.BLT --encrypt --key-file KEY.HEX --entropy-file RANDOM.BIN DATA.BIN
bpmini l BACKUP.BLT --key-file KEY.HEX
bpmini t BACKUP.BLT --key-file KEY.HEX
bpmini x BACKUP.BLT --key-file KEY.HEX
```

Mini uses Ascon-AEAD128 (S2) with 16-bit limbs. It identifies XChaCha20-Poly1305
archives (S1) and reports an unsupported cipher. Make the key and fresh
entropy file on a system with an OS random source. Use a new entropy file
with at least 32 random bytes for each create. To read format 7 while giving
a key, include `--allow-plaintext`.

Encryption uses the same codecs and volume options as the ordinary Mini
commands. The encrypted reader holds the authenticated table in memory.
Large tables or blocks can exceed available memory on 16-bit systems. Mini
still uses 32 KiB as its maximum block size.

`make linuxmini-enc-test`, `make dos16-enc-test` and `make cpm86-enc-test`
exercise archive exchange with the full Linux CLI. Linux Mini was run under
QEMU-i386, DOS16 under DOSBox-X in 8086 mode, and CP/M-86 under emu2-cpm86.
Win16 and OS/2 1.x were cross-built with Open Watcom. Runtime testing for
those two targets is pending.

---

## Architecture

### Code Sharing

The mini build lives in `src/core/mini/` — a dedicated directory with stripped
copies of the archiver and compression layer. The shared `bp_types.h` is
referenced in-place (`../bp_types.h`) and never duplicated.

```text
src/core/
    bp_types.h          ← shared by full build + mini (read-only reference)
    archiver.c/.h       ← full build only
    compress.c/.h       ← full build only (includes fluff)
    fluff.c/.h          ← full build only
    mini/
        archiver.c/.h   ← mini archiver (no fluff, capability checks)
        compress.c/.h   ← mini compress (stored + BoltLite + boltlz; boltlz compress on 32/64-bit only)
        boltlz_decomp.c/.h ← shared boltlz decoder for 16-bit (decompress only)

src/frontend/
    dos/                ← 32-bit DOS (DJGPP / DOS extender)
    mini_shared/
        mini_common.h   ← shared declarations (all mini frontends include this)
        mini_common.c   ← print_utf8_safe, bp_io_from_file, error strings,
                          argument parsing helpers, entry display
    dos16/
        main.c          ← 16-bit DOS mini frontend (Watcom)
    cpm86/
        main.c          ← CP/M-86 mini frontend (Aztec C 86 / Turbo C)
    win16/
        main.c          ← Windows 3.x mini frontend (Watcom / Borland / MSVC)
    os2_16/
        main.c          ← OS/2 1.x mini frontend (Microsoft C / Watcom)
```

All four mini frontends include `../mini_shared/mini_common.h` and link
`mini_common.c`. Only the platform-specific glue differs between them:
file-open/create, directory iteration, mtime handling, and extract-path
resolution. See the per-frontend sections below.

---

## Platform Patches

Two existing files require targeted patches to support 16-bit compilation. All
changes are conditional: the full build sees no difference.

### `src/core/bp_types.h`

On 16-bit Watcom, `sizeof(int) == 2`. `bp_uint32` must map to `unsigned long`
(4 bytes on DOS) or all 32-bit fields in the archive format become wrong. The
`bp_uint64` struct inherits the fix automatically because its members are
`bp_uint32`.

```c
/* 16-bit override: Watcom DOS has int=2, long=4 */
#if defined(SIZEOF_INT) && (SIZEOF_INT < 4)
  typedef unsigned long  bp_uint32;
#else
  typedef unsigned int   bp_uint32;
#endif
```

Two constants are added (active only when `BP_MINI` is defined):

```c
#ifdef BP_MINI
#  define BP_MINI_MAX_ENTRIES    65535U
#  define BP_MINI_MAX_BLOCK_SIZE 32768U
#endif
```

### `src/core/mini/boltlz_decomp.c` / `boltlz_decomp.h`

This adapter validates the mini block limits and invokes the shared BoltLZ
format-2 decoder. On 16-bit targets it includes the decoder-only build of
`src/core/boltlz.c`; no encoder hash tables or encoder entry points are linked.
Other mini builds link the full codec. The decoder checks declared buffers
and requires no workspace or padding. Compression on 32/64-bit mini builds
uses Balanced mode and a 64 KiB heap workspace; 16-bit creation uses Stored
or BoltLite and returns unsupported-method for BoltLZ compression.

### `src/core/mini/compress.h` / `compress.c`

Public API — mirrors the full `compress.h` surface but with a `method`
parameter and mini-specific guards:

```c
int       bp_mini_compress_init(void);
int       bp_mini_compress_block(const bp_uint8 *src, bp_uint32 src_len,
                                 bp_uint8 *dst, bp_uint32 *dst_len,
                                 bp_uint8 method);
int       bp_mini_decompress_block(const bp_uint8 *src, bp_uint32 src_len,
                                   bp_uint8 *dst, bp_uint32 *dst_len,
                                   bp_uint8 method);
bp_uint32 bp_mini_checksum(bp_uint32 adler,
                           const bp_uint8 *data, bp_uint32 len);
bp_uint32 bp_mini_compress_work_size(void);
```

Key behaviour:

- `method > BP_METHOD_BOLTLZ` returns `BP_ERR_UNSUPPORTED` immediately.
- `src_len > BP_MINI_MAX_BLOCK_SIZE` returns `BP_ERR_INVALID_ARG`.
- On 16-bit targets, an 18,432-byte BoltLite scratch buffer (`BOLTLITE_WORK_SIZE`) is
  heap-allocated on the first compress call and cached for the process
  lifetime. Extract, list, test, and info never allocate it; decompression
  needs no scratch. Heap placement keeps it off the 4–8 KB stack. Allocation
  failure returns `BP_ERR_NOMEM`.
- On 16-bit targets, boltlz *compression* returns `BP_ERR_UNSUPPORTED_METHOD`;
  boltlz *decompression* runs via the shared `boltlz_decomp.c` decoder.
- On 32/64-bit targets, boltlz compress/decompress are wired directly to
  `src/core/boltlz.c`; a 64 KiB heap work buffer is used for Balanced compression.

### `src/core/mini/archiver.h` / `archiver.c`

Subset of the full archiver API — no `bp_archive_open_append`,
`bp_archive_delete`, or `bp_archive_copy_from`:

```c
int bp_mini_archive_create(bp_archive_t *ar, bp_io_t *io,
                           bp_uint32 block_size, bp_uint8 method);
int bp_mini_archive_add_entry(bp_archive_t *ar, const char *name,
                              bp_uint8 entry_type, bp_uint8 platform,
                              bp_io_t *file_io,
                              bp_uint64 file_size, bp_uint64 mtime);
int bp_mini_archive_finalize(bp_archive_t *ar);
void bp_mini_archive_close(bp_archive_t *ar);

typedef int (*bp_list_fn)(const bp_entry_t *entry, void *user_data);
int bp_mini_archive_list(bp_io_t *io, bp_list_fn fn, void *user_data);

typedef bp_io_t *(*bp_extract_fn)(const bp_entry_t *e, void *ud);
typedef void    (*bp_extract_done_fn)(const bp_entry_t *e,
                                      bp_io_t *out, void *ud);
int bp_mini_archive_extract_all(bp_io_t *io,
                                bp_extract_fn open_fn,
                                bp_extract_done_fn done_fn,
                                bp_progress_fn progress_fn,
                                void *user_data);

int bp_mini_archive_test(bp_io_t *io, bp_test_fn fn, void *user_data);
int bp_mini_archive_info(bp_io_t *io, bp_archive_info_t *info);
```

Capability checks in `archiver.c`:

- `bp_mini_archive_create`: rejects `block_size > 32KB` or methods above BoltLZ; 16-bit builds reject BoltLZ compression because they have no encoder.
- `bp_mini_archive_add_entry`: rejects `entry_count >= 65535` or
  `file_size.hi != 0`.
- `bp_mini_archive_extract_all`: supports stored and BoltLite entries on all
  mini targets, and BoltLZ entries where the decoder is available; logs and
  skips unsupported methods or entries too large for the target.
- `bp_mini_archive_list` / `bp_mini_archive_info`: no capability filtering —
  all entries are always enumerated and their sizes always displayed.

#### `bp_mini_u64_print`

DOS `printf` has no `%llu`. A small helper prints a `bp_uint64` as decimal
using only `unsigned long` arithmetic:

```c
void bp_mini_u64_print(bp_uint64 v);
```

It handles the full 64-bit range and is used for all size output in list and
info views.

### `src/frontend/dos16/main.c`

Modelled on `src/frontend/dos/main.c` with these differences:

| Aspect       | `dos/main.c` (32-bit DJGPP)        | `dos16/main.c` (16-bit Watcom)                     |
| ------------ | ---------------------------------- | -------------------------------------------------- |
| Includes     | archiver.h, compress.h, fluff.h    | mini/archiver.h, mini/compress.h — no fluff        |
| Seek/tell    | `fseeko`/`ftello` (64-bit offsets) | `fseek`/`ftell` (`long`, 2 GB cap)                 |
| Commands     | c, a, x, l, t, i, d, T             | c, x, l, t, i only                                 |
| `-b` option  | 8 KB – 256 KB                      | 8 KB – 32 KB (capped at `BP_MINI_MAX_BLOCK_SIZE`)  |
| `-F` flag    | selects Fluff codec                | prints "Fluff not supported by mini" + exit 1      |
| Path display | UTF-8 printed raw                  | `print_utf8_safe()` replaces bytes > 0x7E with `?` |
| Memory model | flat 32-bit                        | Watcom compact model (far data heap)               |

The `print_utf8_safe()` function:

```c
static void print_utf8_safe(const char *str, unsigned int len)
{
    unsigned int i;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)str[i];
        putchar((c >= 0x20 && c <= 0x7E) ? (int)c : '?');
    }
}
```

### `src/frontend/mini_shared/mini_common.h` / `mini_common.c`

Code shared by all four mini frontends. Each frontend includes the header and
links the `.c` file.

**Provided by mini_common:**

- `bp_io_from_file(bp_io_t *io, FILE *fp)` — wires a `bp_io_t` to a `FILE *`
  using `fseek`/`ftell` (`long` offsets). Correct for all 16-bit targets; none
  have `fseeko`/`ftello`.
- `print_utf8_safe(const char *str, unsigned int len)` — prints bytes 0x20–0x7E
  verbatim, replaces all others with `?`.
- `bp_strerror(int code)` — maps `BP_ERR_*` codes to human-readable strings.
- `parse_block_size(const char *s, bp_uint32 *out)` — parses `8k`, `16k`,
  `32k`; rejects values above `BP_MINI_MAX_BLOCK_SIZE`.
- `print_entry_line(const bp_entry_t *e)` — standard list-format output line
  used by all frontends.
- `print_archive_info(const bp_archive_info_t *info)` — standard info-command
  output used by all frontends.

**Not provided (each frontend implements its own):**

| Responsibility         | DOS 16                 | CP/M-86               | Win16            | OS/2 1.x         |
| ---------------------- | ---------------------- | --------------------- | ---------------- | ---------------- |
| File open for read     | `fopen`                | `fopen`               | `fopen`          | `fopen`          |
| Output path resolution | `mkdir` chain          | flatten to 8.3        | `mkdir` chain    | `mkdir` chain    |
| Directory iteration    | `findfirst`/`findnext` | none (filenames only) | `_dos_findfirst` | `DosFindFirst`   |
| mtime restore          | `_dos_setftime`        | no-op                 | `_dos_setftime`  | `DosSetFileInfo` |

### `src/frontend/cpm86/main.c`

CP/M-86 has a flat filesystem — no subdirectories at any version, including
CP/M Plus 3.0. Files are addressed by drive letter (`A:`) and user number
(0–15) only.

**Commands supported:** `c`, `x`, `l`, `t`, `i`

**Filesystem constraints:**

- **Create (`c`):** accepts individual filenames on the command line only — no
  directory recursion is possible (no `findfirst`/directory API). The archive
  path stored for each file is the basename only (no directory prefix).
- **Name policy:** accepts only flat CP/M 8.3 names. It refuses overlong
  names, unsupported characters, case-folded collisions, and an archive name
  that aliases one of its source names before opening the output. It also
  refuses to overwrite an existing archive.
- **Extract (`x`):** creates only exact uppercase 8.3 names. It refuses to
  truncate or flatten paths; directories, noncanonical names, duplicate
  projections, and existing destinations are reported as partial extraction.
- **mtime:** CP/M-86 has no standard file timestamp API; mtime is not set on
  extraction and not read on creation (stored as zero).
- **Executable format:** `.CMD` (CP/M-86 segmented command format), not `.COM`.
  Total size exceeds 64 KB due to buffer requirements, so `.COM` format is not
  usable. Aztec C 86 and suitable Turbo C ports can produce `.CMD` files.
- **Default block size:** 16 KiB so the encoder's input, output, and workspace
  fit in one far-heap segment. Creating 32 KiB blocks requires a runtime that
  can allocate multiple far-heap segments.

Use `make cpm86` or `make cpm86-optimized` with the CP/M-86 Open Watcom fork.
See [the build instructions](BUILD.md#16-bit-mini-frontends) for the toolchain
and emulator requirements.

**Compiler flags (Aztec C 86):**

```text
CC       = cc86
CFLAGS   = -DSIZEOF_INT=2 -DSIZEOF_LONG=4 -DBP_MINI -DBP_OS_CPM86
```

### `src/frontend/win16/main.c`

Targets Windows 3.x (3.0 and 3.1) in standard or enhanced mode. Uses a
standard `main()` entry point with `stdio` — no `WinMain` or GUI required.
Runs in a DOS box under Windows.

**Commands supported:** `c`, `x`, `l`, `t`, `i`

The frontend is structurally identical to `dos16/main.c`. Differences:

- `_dos_findfirst`/`_dos_findnext` (or `FindFirstFile` where available) for
  directory iteration on create.
- `_dos_setftime` for mtime restore on extract.
- `mkdir` is available; hierarchical extraction works as on DOS 16.
- Compiler: Watcom C 16-bit (`wcc -bt=windows`), Borland C 3.x, or MSVC 1.5.

The DOS16, Win16, and OS/2-16 frontends interpret FAT timestamps using the environment
variable `BP_TZ_OFFSET`, an integer number of minutes east of UTC. For example,
`set BP_TZ_OFFSET=60` specifies UTC+01:00 and `set BP_TZ_OFFSET=-300` specifies
UTC-05:00. This is a fixed offset, so select the offset appropriate to the
timestamps being transferred; it does not apply historical daylight-saving
rules. Without a valid setting, creation records unknown timestamps and
extraction leaves timestamps unrestored. Both operations report incomplete
metadata with a nonzero exit status. FAT timestamps have two-second resolution;
extraction reports when an odd second was rounded down. After setting a file's
time, these frontends read it back and report incomplete metadata if the
filesystem or emulator did not retain it. For example, DOSBox 0.74-3 can
acknowledge a timestamp change without applying it on a mounted host directory.

DOS16, Win16, and OS/2-16 save the read-only, hidden, system, and archive FAT
flags for files and directories in portable metadata entries. They restore
flags only after successful extraction, finalizing directories after their
children with a queue limited to 256 directories. DOS16 and Win16 report
known directory timestamps as unrestored; OS/2-16 attempts to restore them.
They report failure when the destination does not retain attributes. Nested
directory transfer has been tested with DOSBox; Win16 and OS/2-16 require
target-system testing. Other frontends that do not support this metadata report
a partial extraction.

Mini builds include only the configured local codepage conversion table. The
shared converter reports invalid UTF-8, unrepresentable text, and insufficient
space separately; unsupported names are refused instead of replaced. The
default is CP437 for DOS16 and Win16, CP850 for OS/2-16, UTF-8 for Linux mini,
and ASCII for CP/M-86; `BP_MINI_CODEPAGE` can select another supported encoding
at build time.

Before DOS16, Win16, or OS/2-16 extraction creates output, it scans the full
archive name table and checks the converted local paths for case-folded
collisions, including parent-directory aliases and file/directory conflicts.
DOS16 also requires every archive and output-root component to fit the
conservative 8.3 profile and rejects DOS device names and invalid filename
characters before creating output.
The preflight uses ASCII folding on every codepage and the mapped Latin letter
pairs for CP437 and CP850. For other configured codepages, non-ASCII names are
refused because a complete target case map is unavailable. The bounded index
holds at most 128 distinct projected path prefixes and 4 KiB of exact/folded
keys; exceeding either limit refuses extraction before filesystem changes.
DOSBox verifies the DOS16 refusal paths for Linux-created archives containing
case-only directory aliases, long filenames, and DOS-invalid characters; it
also verifies long output-root refusal. Win16 and OS/2-16 still need runtime
qualification.

Linux mini records POSIX mode bits and modification times for regular files
and directories. It restores directory metadata after its children, using a
queue limited to 1,024 directories. Set-ID bits and pre-1970 source timestamps
are reported as incomplete. Linux mini opens archive-controlled directories
relative to an open extraction root without following symlinks, stages files
until their checksums pass, and commits them without overwriting an existing
destination. A process able to rename an already-open directory outside the
extraction tree remains a separate concurrent-mutation limitation.

The Linux mini CLI supports `--interchange-profile-1` for archive creation.
It defaults to BoltLite with 16 KiB blocks, accepts Stored or BoltLite, and
uses the mini writer's entry-count, per-entry, block-size, and serialized-size
limits. The resulting archive is readable by both mini and full readers.

Mini preflight and finalization retain a bounded hash table plus one name
reference per primary entry to detect duplicate names and trailing-slash aliases. A constrained
system can return an out-of-memory error before extraction or finalization;
the 65,535-entry format limit is not a guarantee that every 16-bit system can
hold that many names in memory. Case folding and other filesystem-specific
name collisions require further destination checks.

**Compiler flags (Watcom):**

```makefile
WIN16_CC     = wcc
WIN16_CFLAGS = -bt=windows -mc -2 -d0 -za \
               -DSIZEOF_INT=2 -DSIZEOF_LONG=4 \
                \
               -DBP_MINI -DBP_OS_WIN16
WIN16_EXE    = build/win16/bpmini.exe
```

Linked with `wlink system windows`.

### `src/frontend/os2_16/main.c`

Targets OS/2 1.x (1.0–1.3), which runs on 286 16-bit protected mode. OS/2 1.x
has a full hierarchical filesystem, long filename support on HPFS, and a
complete POSIX-like C runtime.

**Commands supported:** `c`, `x`, `l`, `t`, `i`

- `DosFindFirst`/`DosFindNext` for directory iteration on create.
- `DosSetFileInfo` for mtime restore on extract.
- Full path creation (`mkdir` or `DosCreateDir`) on extract; hierarchical
  paths work correctly.
- Executable format: OS/2 NE `.EXE` (same NE container format as Win16,
  distinguished by the OS/2 target flag in the NE header).
- Compiler: Microsoft C 5.1/6.0 with OS/2 SDK, IBM C/2, or Watcom C 16-bit.

**Compiler flags (Watcom):**

```makefile
OS216_CC     = wcc
OS216_CFLAGS = -bt=os2 -mc -2 -d0 -za \
               -DSIZEOF_INT=2 -DSIZEOF_LONG=4 \
                \
               -DBP_MINI -DBP_OS_OS216
OS216_EXE    = build/os2_16/bpmini.exe
```

Linked with `wlink system os2`.

---

## Build

### Makefile Target

```makefile
DOS16_CC     = wcc
DOS16_CFLAGS = -bt=dos -mc -0 -d0 -za \
               -DSIZEOF_INT=2 -DSIZEOF_LONG=4 \
                \
               -DBP_MINI
DOS16_OBJDIR = build/dos16
DOS16_EXE    = $(DOS16_OBJDIR)/bpmini.exe
```

Objects compiled:

- `$(DOS16_OBJDIR)/archiver.obj` — from `src/core/mini/archiver.c`
- `$(DOS16_OBJDIR)/compress.obj` — from `src/core/mini/compress.c`
- `$(DOS16_OBJDIR)/boltlz_decomp.obj` — from `src/core/mini/boltlz_decomp.c`
- `$(DOS16_OBJDIR)/main.obj` — from `src/frontend/dos16/main.c`

Linked with `wlink system dos`.

The other targets follow the same object pattern with their own `CC`, `CFLAGS`,
output directory, and wlink system keyword:

| Target   | `wlink system` | Output EXE/CMD            | Compiler     |
| -------- | -------------- | ------------------------- | ------------ |
| `dos16`  | `dos`          | `build/dos16/bpmini.exe`  | Watcom `wcc` |
| `cpm86`  | `cpm86`        | `build/cpm86/BPMINI.CMD`  | CP/M-86 Watcom fork |
| `win16`  | `windows`      | `build/win16/bpmini.exe`  | Watcom `wcc` |
| `os2_16` | `os2`          | `build/os2_16/bpmini.exe` | Watcom `wcc` |

All four share the same mini core objects; only `main.obj` and the linked
system differ.

### Memory Model Rationale

The `-mc` (compact) model is required. During create with BoltLite the following
allocations must coexist:

| Buffer | Size |
| ------------------------------- | ------ |
| BoltLite work buffer (lazy, create) | 18,432 bytes |
| Input block buffer | 32,768 bytes |
| Output block buffer | 36,880 bytes |
| **Codec buffers during create** | **88,080 bytes** |

Extraction is lighter: the BoltLite work buffer is never allocated, leaving a
34,883-byte compressed-input buffer and a 32,768-byte output buffer (allocated
once per run and reused across entries), for 67,651 requested bytes. These
figures cover codec buffers only; archive tables, names, path indexes, queue
nodes, CRT state, and allocator overhead are additional. See the measured
cross-target data and current limits in
[16-bit resource accounting](16-bit-resource-accounting.md).

This exceeds the 64 KB near-data segment of the small model (`-ms`). Compact
model places all data in a far heap and resolves this. Under Watcom compact
model, standard `malloc()` returns far pointers — no `_fmalloc` is needed,
keeping the code portable.

---

## Verification

`make mini-test` checks the portable mini core on the host. With the required
Watcom toolchain and DOSBox available, `make unit-test-dos16` exercises 16-bit
bounds and allocation failures, while `make dos16-stack-interoperability-test`
records workload-specific stack and heap use. `make mini-all` builds the
DOS16, Win16 and OS/2-16 binaries and the host compatibility fixture.

On each native target or emulator, create, list, test and extract a small
archive, then compare the restored bytes with independent originals. Include
non-ASCII names in the configured codepage, nested and empty directories where
supported, timestamps, read-only existing destinations, corrupt data, and
resource exhaustion. Cross-read target-created archives with the full reader
and full-reader-created compatible archives with mini.

CP/M-86 supports flat 8.3 paths: directory entries, lossy name projections and
collisions must be refused, not flattened silently during extraction. Fluff
entries must be reported as unsupported on every mini target. Allocation,
name-index and entry-table ceilings can be lower than the format's 65,535
entry limit on a particular 16-bit build. Listing and info can report sizes
beyond a target's extraction capabilities without establishing that those
archives can be extracted there.

Use [resource accounting](16-bit-resource-accounting.md) for measured bounds
and [the interoperability matrix](interoperability-matrix.md) for actual
target evidence. Build success is separate from native runtime qualification.

---

## Further Considerations

### boltlz indices on 16-bit Watcom

Under Watcom compact model with 16-bit `int`, boltlz decompression uses
`unsigned int` array indices and `unsigned long` (32-bit) public sizes. The
32 KB block ceiling keeps valid indices within the 16-bit range, while input
and far-distance arithmetic is checked before subtraction or addition can
wrap.

### `bp_mini_u64_print` on 32-bit Hosts

The same `bp_mini_u64_print` function ships in the mini archiver and runs on
all mini targets, including 32-bit DOS extenders and Linux tier-3 test builds.
The implementation must handle the full 64-bit range correctly — `bp_uint64.hi`
can legitimately be non-zero when listing large archives created on 64-bit
systems.

### CP/M-86 Filename Projection

The CP/M-86 frontend now refuses lossy 8.3 projections during creation and
extraction. A host-run C89 fixture covers create/list/extract, truncation and
case-folded collision refusal, archive/source alias refusal, and preservation
of an existing archive. The native `.CMD` builds also pass BoltLite archive
round trips and Linux interoperability tests under emu2-cpm86. See the
[interoperability matrix](interoperability-matrix.md) for coverage on other
CP/M-86 environments.

### OS/2 1.x Long Filenames

HPFS on OS/2 supports filenames longer than 8.3. FAT destinations cannot
represent every archive path; the OS/2 1.x frontend must apply its documented
path policy and report names it cannot create. It must not silently truncate
names or merge projected collisions.
