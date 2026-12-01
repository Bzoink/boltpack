# Release Notes

## 1.13 — BoltPack Micro, encrypted archives and destination checks

- **Check an existing archive for a destination.** Use `boltpack check-target
  --target-profile=PROFILE ARCHIVE` on Linux, Windows or macOS, or
  **Archive → Check Destination** in the Linux or Windows FLTK app. The check
  supports C64, CP/M-80, Apple II, Atari 800, DOS16 and CP/M-86 profiles.
  See [Check an existing archive](docs/target-compatibility-profiles.md#check-an-existing-archive).
- **BoltPack Micro** adds Stored and BoltLite archives for C64, CP/M-80,
  Apple II and Atari 800. Micro 1.2 supports relative paths and directories.
  Host frontends can create Micro archives, including four 8-bit target
  profiles in the Linux, Windows and macOS CLIs and both FLTK GUIs. The
  16-bit Mini builds ship a separate `BPMICRO` program. See the
  [Micro frontend guide](docs/frontends.md#micro-archives).
- **BoltPack Mini 1.5** ships with this release.
- **Fluff encodes distance symbols faster** at all nine levels using shared
  lookup tables. Linux benchmarks on four Silesia samples measured about
  6% more encoding throughput at levels 1–2 and 11% at level 9. The compressed
  payloads matched the previous encoder byte for byte.
- **BoltLite gains an optimal-parse encoder level.** `boltpack c -1 -l 2` (or `-1 --best`) writes the same BoltLite bitstream with a dynamic-programming parse instead of the fast greedy one: 3-4% smaller on text and desktop data, 0.5-1% on machine code, about 13 times slower, about 2.4 MB of encoder memory. Every reader, including the 16-bit builds, decodes it unchanged. Level 1 (the default, and the only level of the mini builds) is the previous encoder with unchanged output. Also works with `--encrypt` and for volume sets. `make boltlite-opt-test` checks every output with the production decoder.
- **BoltPack Mini gains opt-in Ascon format 8 support.** Enable it with `ENABLE_ENCRYPTION=1` for Linux Mini, DOS16, Win16, OS/2 1.x and CP/M-86. Mini reads and writes S2 with key files and identifies S1 archives as unsupported. Linux Mini, DOS16 and CP/M-86 were tested under emulation. Win16 and OS/2 1.x were cross-built.
- **32-bit DOS CLI (DJGPP) gains opt-in format 8 support.** Build with `make ENABLE_ENCRYPTION=1 dos-djgpp`. Use an Ascon key file and supply fresh random bytes with `--entropy-file` for each create or add. DOSBox-X tests cover archive exchange with Linux in both directions, raw and hex keys, and cleanup after failed writes. The DJGPP build also uses target CPU defaults for Fluff.
- **32-bit OS/2 CLI gains opt-in format 8 support.** Build with `make ENABLE_ENCRYPTION=1 os2-watcom`. It uses the same key-file and entropy-file workflow as DOS. The Open Watcom cross-build passed. OS/2 runtime testing and the `os2-gcc` build are pending.
- **Amiga and Atari command lines: encrypted archives, key files only.** `make ENABLE_ENCRYPTION=1 amiga-cli` / `atari-cli`: `--key-file`, `--entropy-file`, `--allow-plaintext` and `c --encrypt`; `add` works, `delete` does not; the exit statuses are those of the Linux program (3, 4). The key is made elsewhere (`boltpack keygen`), and create and add need a file of random bytes because these machines have no source of random numbers. Tested in the FS-UAE and Hatari emulators only, with archives and volume sets exchanged with the Linux program in both directions; not on real machines.
- **Amiga and Atari GUIs: encrypted archives, key files only.** `make ENABLE_ENCRYPTION=1 amiga-gui` / `atari-gui`: an Encrypt item in the Compression menu (Right-Amiga K, Ctrl-K), a key file requester when an encrypted archive is opened or made, and, because these machines have no random-number source, a file of random bytes asked for when an archive is made. Archives made with a password are refused (Argon2id is out of reach). Volume sets (the Disks menu) are written through the same writer and were tested on the host only. Tested in the FS-UAE and Hatari emulators only, GUIs driven by scripted key presses, with archives exchanged with the Linux program in both directions (this is also the first run of the archive layer on big-endian hardware, emulated); not on real machines. The entropy pool no longer calls `time()` on libnix, which stops every program on AmigaOS 2.04.
- **macOS Cocoa GUI and command line: encrypted archives from the source kits (host-tested on Linux).** `ENABLE_ENCRYPTION=1 sh scripts/macos/build-native.sh arm64` (or `intel`) builds the command line and the modern Cocoa GUI with format 8 into `build/...-enc`; the GUI asks for the password or key file when an encrypted archive is opened and has an Encrypt check box with a password/key file choice in the compression settings. Checked without a Mac: the plain-C half against the Linux command line (39 checks), the command line built by the kit's script, and the syntax of the Objective-C; the dialogs themselves are untested. Not in the legacy 10.5 GUI or on PowerPC.
- **Windows FLTK GUI: encrypted archives.** `make ENABLE_ENCRYPTION=1 win64-fltk-gui win32-fltk-gui`: the same password dialog, key file handling and Create dialog section as the Linux GUI (one shared source file). Tested under Wine only, and only the code behind the windows (41 checks, `make win64-fltk-gui-enc-test`); the dialogs themselves have never been shown on Windows or under Wine. The GUIs now also say what a wrong password or key is instead of "unknown error".
- **Linux FLTK GUI: encrypted archives.** `make ENABLE_ENCRYPTION=1 linux-gui` builds a GUI that opens encrypted archives (password dialog, or a key file for a key archive) and has an Encryption section in the Create dialog (password typed twice, or a key file; strength fast, standard or strong). The plain GUI is unchanged. Tested natively: the GUI's worker code against the command line in both directions (non-ASCII password, key files, wrong secrets, all codecs) and the dialogs driven with xdotool under Xvfb (49 checks, `make linux-gui-enc-test`). Not in the GUI: adding to or deleting from an encrypted archive (it has neither command), volume sets, and receiving an encrypted archive over the network (refused). While an encrypted archive is written, Cancel works between files only.
- **Total Commander plugin: a Configure dialog and, in an `ENABLE_ENCRYPTION=1` build, encrypted archives.** The plugin has a Configure button for the compression method and level (`ConfigurePacker`, `PK_CAPS_OPTIONS`); the encrypting build (`make ENABLE_ENCRYPTION=1 win64-wcx win32-wcx`) adds `PK_CAPS_ENCRYPT`: ticking Encrypt in the Pack dialog makes a new encrypted archive (a password asked for in the plugin, or a key file named in the options), an existing encrypted archive is opened with its password and appended to, delete on one is refused, and a plain archive is never encrypted by adding to it. Tested under Wine, 64 and 32 bit, with a stand-in host (39 checks, archives exchanged with the Linux CLI); never run in a real Total Commander, and the dialogs have not been shown even under Wine. The 32-bit plugin (`boltpack.wcx`) no longer needs `libgcc_s_dw2-1.dll` (libgcc is linked in), which a Total Commander installation does not have and without which it could not be loaded.
- **Opt-in encrypted archives (format 8), Linux CLI, its POSIX wrappers, the macOS CLI and the Windows CLI.** Built with `make ENABLE_ENCRYPTION=1` (also `make FRONTEND=freebsd|netbsd|openbsd|solaris|illumos|hurd|aix|zos|qnx ENABLE_ENCRYPTION=1`, which have only been built and tested on a Linux host, never on those systems, and read random bytes from `/dev/urandom`; `make FRONTEND=hpux|irix|nextstep|sco|tru64 ENABLE_ENCRYPTION=1` for the old-compiler Unix command lines (key files only, strict C89, built and tested on a Linux host only; they may have no `/dev/urandom`, so there is `--entropy-file FILE`, random bytes to seed the generator with, which is only as good as the file), `make ENABLE_ENCRYPTION=1 macosx` for the macOS CLI (host-built and tested on Linux only, never on a Mac or with the cross compiler), and `make ENABLE_ENCRYPTION=1 win32-exe win64-exe` for the Windows CLI (Vista or later, random bytes from CNG), whose checks ran under Wine in both bitnesses, with archives exchanged with the Linux CLI in both directions, but never on real Windows, and whose password prompt on a real console is untested);
  builds without encryption continue to write format 7 and report an unsupported version for
  format 8. `boltpack create --encrypt` seals names,
  types, times, sizes, data and the table of entries: with a password it uses Argon2id (64 MiB, 3 passes by default;
  `--kdf-profile fast|E1|strong`) and XChaCha20-Poly1305; with a key file (`boltpack keygen`) Ascon-AEAD128
  (NIST SP 800-232), or XChaCha20-Poly1305 with `--cipher xchacha`. Secrets are never taken from the command line
  (`--password-file`, `--password-fd`, `--password-env`, `--key-file`, `--key-fd`, or a prompt without echo).
  `list`, `info`, `test`, `extract`, `create` (also with `-v` volume sets) and `add` work on encrypted archives;
  `delete` does not, and the target profiles are not available for them. Compression is stored, BoltLite, BoltLZ (the default) or Fluff. Exit status 3 means a secret is
  needed or wrong; status 4 means a secret was given for an archive that is not encrypted (refused unless
  `--allow-plaintext`). The Ascon suite's keys, verifier and nonces come from the Ascon designers' own pseudo-random
  function, Ascon-Prf (`ascon-c`, not part of NIST SP 800-232), which the C code reproduces on all 1,025 of the designers'
  test vectors and against their reference code; the hedged nonce over a 32 KiB block takes 1,029 permutations. Errors
  -18 to -22 were added to `bp_types.h`. An independent Python implementation of the
  format, written from [docs/encryption.md](docs/encryption.md) alone, and the C code agree byte for byte on
  twelve golden archives and on 80 tamper cases; the CLI has 181 checks, run natively and under AddressSanitizer and
  UBSan; the cryptographic layer passes the NIST/LWC, RFC 7693, RFC 9106 and XChaCha20-Poly1305 known-answer vectors, and
  its S2 half (not the archive code) also ran on an emulated 8086 (DOSBox-X) and on emulated 68000 and 68030 machines (Hatari). **Status and limits.** The wire format is frozen for S1 and S2. Incompatible changes require a new version.
  Independent security review is pending. The number of entries, name lengths and compressed sizes
  stay visible; the Ascon suite gives 128-bit security even with a 256-bit key file; a whole set cannot be detected rolling back to an older valid version of itself; a set copied and
  then appended to in two places must be archived again; passwords outside a pinned Latin/Greek/Cyrillic subset of
  Unicode normalisation may not open an archive on another system. See the
  [format 8 platform list](docs/encryption.md#a2-building) for frontend coverage.
  Vendored code: Monocypher 4.0.3 (BSD-2-Clause or CC0-1.0) and
  the ascon-c reference (CC0-1.0).
- `boltpack-recover` supports format 8 with `ENABLE_ENCRYPTION=1` on Linux
  and 32- and 64-bit Windows. Recovery files protect encrypted volume bytes
  without the key. Analyze can report frame damage without exposing entry
  names. With the secret, extract can salvage authenticated blocks and
  rebuild can seal verified entries into a fresh encrypted set.
  [Recovery guide](docs/recovery.md#format-8-encrypted-archives)
- BoltLZ on the 68000 and 68008 uses a shift-and-add hash in the encoder.
  In Hatari at 8 MHz, the assembly encoder's throughput rose from 40.2 to
  42.6 KiB/s in Fast mode and from 18.0 to 18.6 KiB/s in Balanced mode
  over 21 mixed 32 KiB blocks. Existing BoltLZ readers can decode the output.
- Amiga and Atari ST GUIs write and read archive sets on several disks. The
  Amiga has a Disks menu (880K Amiga, 1.76M Amiga HD, 720K PC, 1.44M PC); the
  Atari ST steps through 360K, 720K, 800K and 1.44M with Compression > Disks
  or Ctrl+D. With a size chosen, Create New writes the archive as volumes of at
  most that many bytes (usable bytes on a freshly formatted disk: an Amiga OFS
  880K disk holds 840,000 bytes of file but not 850,000), asks for an empty
  disk before every volume after the first, and names them as the CLIs do
  (`ARCHIVE.000`, `ARCHIVE.001`, ... and `ARCHIVE.BLT`, the last one). Open,
  Validate and Extract ask for the disk of any volume they need, so a set made
  by a GUI or any CLI opens from its last disk. The GUIs now read every archive
  through the volume source and keep no file open between operations, so a disk
  can be swapped at any time. On the Amiga a path such as `Empty:archive.bolt`
  is turned into the drive (`DF0:`) before a set is read or written, so the
  system does not ask for the old disk by name. Checked in Hatari (a set of
  three 350,000-byte volumes made by the GUI restores with the Linux CLI, and
  a set made by the Linux CLI extracts in the GUI) with every volume on one
  hard drive: no diskette was swapped in an emulator. The disk prompts (create,
  extract, a wrong disk, Cancel, opening from the last disk) run in a host test
  (`make gui-volume-test`). The Amiga GUI is built but not driven in an
  emulator; only its drive lookup was run in FS-UAE.
- Amiga and Atari ST GUIs: a "Light (faster boltlz)" item in the Compression
  menu selects BoltLZ Fast (level 1): in the Amiga CLI on an emulated A500+ the
  Calgary corpus compresses 1.58 times as fast (14.2 against 9.0 KB/s) for
  output 7.1% larger (52.6% against 49.2%); extraction is unchanged. The core
  already had the level (`bp_archive_t.method_level`); the 68k frontends never
  set it. Archives are ordinary BoltLZ streams, readable by any BoltPack.
- Amiga and Atari ST (GUIs and CLIs): Fluff now runs at level 3 instead of the
  codec's default 8 (`src/frontend/common/bp_68k_levels.h`). Measured in FS-UAE
  on five Calgary files, Fluff on a 68000 runs at 1.1 to 1.4 KB/s at every
  level, so the high levels buy nothing: level 3 is 19% faster than 8 for
  output 1% larger (27.3% against 27.0%); level 1 is no faster and 8% larger,
  so Fluff has no "light" setting. Checked: the Amiga default now gives the
  size of an x86 level 3 archive plus the Amiga metadata entry.
- 68k builds with the assembly (Atari, Amiga, Classic Mac 68k, X68000 and the
  Linux m68k program) use a hand-written CRC-32 (`src/core/crc32_m68k.S`),
  switched on together with `BOLTLZ_M68K_ASM=1`. It reads four bytes per round
  through byte-swapped slicing tables (5 KB, built on first use) instead of one
  byte through a 1 KB table, so it needs no 22-cycle shift by eight, and has a
  68000 variant (aligned reads) and a 68020-and-later variant (scaled index
  addressing), chosen by the CPU flag like the BoltLZ assembly. Checksums and
  archives are unchanged. On an emulated 68000 it runs at about 64 cycles per
  byte instead of 135 (2 MB in 18.9 s instead of 39.9 s), and 2.2 times as fast
  on a 68020. The block and entry checksums are most of the time the Amiga CLI
  spends outside the codec: in FS-UAE (A500+, 68000, 4 MB Fast RAM, assembly
  build) compression of the Calgary corpus files is 12 to 27% faster and
  extraction 43 to 60% faster (`book1`: 119.6 s to 106.9 s to compress, 38.9 s
  to 26.2 s to extract). `make crc32-m68k-qemu-test` checks both variants
  against a bitwise CRC under qemu-user (every length to 700 at 8 alignments,
  chained calls, over 65536 loop rounds); the Amiga CLI, the Hatari FAT12
  transfer test on TOS 1.62 and `make m68k-qemu-asm-test` pass with it. The
  Sinclair QL build keeps the C loop (its c68 toolchain cannot assemble it).
  Measured in emulators only.
- The READMEs and notes above said the assembly makes BoltLZ compression and
  decompression "about twice as fast". That holds for the codec on the Atari;
  measured end to end in the Amiga CLI (before the CRC change) it was about
  1.5 times for compression and 1.2 times for extraction, because the
  checksums and file I/O are not part of the codec.

## 1.12 — Archive format 7, volume sets and optimal Fluff level 9

- Bolt Mini is bumped to version 1.4: its core reads and writes archive
  format 7 (see below), so mini archives no longer exchange with format 6
  frontends.

- Fluff levels 1 and 2 use a new fast parser. Level 1 encodes about twice as
  fast as before (54 MB/s against 27 MB/s on a five-file Silesia sample) and
  compresses about 1.3 points worse (30.9% against 29.5%); level 2 matches the
  old level 1's ratio at 1.4 times its speed. Levels 3-8, including the default
  level 8, produce the same bytes as before, and the decoder and the format are
  unchanged.
- Fluff level 9 (`--best`) uses a price-based optimal parser in builds with the
  fast-Fluff encoder. It finds the cheapest sequence of literals, matches and
  repeat distances over a 4096-byte window, pricing each token from the FSE
  tables (the previous block's, refined with the current block's counts). On
  the Silesia corpus the output is 3.8% smaller (59,990,583 bytes against
  62,350,401 with one thread, 256 KiB blocks); encoding takes about twice as
  long with one thread and 1.65 times as long with the automatic threads.
  Decoding is unchanged, the format is unchanged and older decoders read the
  archives. Other builds, including the retro ones, keep the previous level 9
  parser; `-DFLUFF_NO_OPTIMAL` disables it.
- `-l N` and the `--light`, `--standard` and `--best` presets are honoured when
  Fluff compresses with threads (`-j`, and the automatic parallel mode for
  large files); the parallel encoder had been using level 8 whatever was asked.

- The mini core (`src/core/mini/archiver.c`) reads and writes archive format
  7, so the 16-bit DOS, Win16, OS/2 16-bit, CP/M-86 and Linux mini CLIs
  exchange archives with the Linux and DOS CLIs again, and no longer with
  format 6 frontends. The 16-bit DOS CLI also writes and reads volume sets:
  `bpmini c -v 1.44M --pause A:\BACKUP.BLT DOCS` writes `BACKUP.000`,
  `BACKUP.001`, ... `BACKUP.BLT`, and `l`, `t`, `i` and `x` accept any volume,
  asking for missing disks at the console. The other mini CLIs read and write
  single-volume archives and report a volume set as such.
- 16-bit DOS and Win16 mini CLIs: files of 32 KiB or more can be archived with
  the default 32 KiB blocks. A full block made the 16-bit `read()` count
  negative, so `bpmini c` failed with "I/O error" on any such file.
- Format 7 writer: an entry that fits in one block is compressed before its
  header is written, recorded as Stored when compression does not help, and
  given the smallest standard block size that holds it. Small files in an
  archive made with the 64-bit default (Fluff, 256 KiB blocks) can therefore
  be extracted by the mini CLIs, which have no Fluff and allow 32 KiB blocks.
  Larger entries keep the requested method and block size.
- DOS CLI: with long file names (LFN) enabled, extraction no longer fails with
  "staged output path changed" and no longer leaves `BPxxxxxx.TMP` files
  behind, and add/delete no longer report "archive changed while opening".
  DJGPP invents inode numbers when DOS gives no starting cluster, and an open
  handle and its path can then report different inodes and creation times.
  The checks now compare the stage path with itself, verify its size, and
  ignore invented inode numbers and the creation time where a handle is
  compared with a path.
- DOS CLI: extraction on a DOS without long file names no longer refuses
  lower-case 8.3 names. The DOS CLI stores names in lower case there (as
  DJGPP reports them), so it could not extract its own archives; `-o` with a
  lower-case directory name was refused for the same reason.
- Multi-volume archives (archive format 7: the Linux CLI, the POSIX CLIs built
  from it, and the 32-bit DOS CLI). `boltpack create -v 1.44M backup.bolt docs`
  splits an archive over
  volumes of at most the given size, named `backup.000`, `backup.001`, ... with
  the last one `backup.bolt`, for diskettes, CDs or other media. Sizes use
  K, M, G (x1000) or Ki, Mi, Gi (x1024), so `1.44M`, `720K` and `700M` fit
  their media. `--pause` asks for new media before each volume. The set is
  written in one pass with no temporary copy, so it can go straight onto
  removable media. List, test, extract and info accept any volume of a set
  and ask for missing ones when run from a terminal; otherwise extraction
  checks that every volume is present before writing anything. Each volume
  records its set and number, so a wrong or damaged disk is recognised when it
  is opened. A block at the end of a volume is cut to fill it, so volumes are
  full to within a few hundred bytes and the block size is independent of the
  volume size. Add and delete work on single-volume archives only. On DOS a
  diskette set is typically `boltpack c -v 1.44M --pause A:\BACKUP.BLT DOCS`,
  giving `BACKUP.000`, `BACKUP.001`, ... `BACKUP.BLT`; DOS volumes are limited
  to 2 GiB.
- Archive format 7 ([specification 2.0](docs/specification-2.0.md)) replaces
  format 6 in these CLIs, for single-volume archives too. They read and write
  format 7 only. Every CLI and GUI now uses the format 7 core,
  `src/core/archiver.c`; the format 6 core was removed (archives from older
  releases need an older release to extract). The Windows, macOS, Haiku,
  OS/2, Plan 9, Amiga, Atari, X68000, QL, RISC OS, Win16 and Linux mini CLIs
  also take `-v SIZE` and `--pause`; the GUIs read one volume at a time and
  tell the user to use the CLI for a set.

- Amiga CLI and GUI: when `BP_TZ_OFFSET` is not set, the time zone now comes
  from the Locale preferences (AmigaOS 2.1 and later), so file times are
  stored instead of being recorded as unknown. `locale.library` is opened only
  when needed, so AmigaOS 2.04 is still supported.
- Amiga GUI: fixed a garbled window title after opening an archive; protection
  bit and comment metadata entries are no longer listed as extra files; the
  progress counter no longer exceeds the file total; the partial-preservation
  requester now says which information was not kept.
- Archive information in the Amiga, Linux and FLTK (Linux/Windows) frontends
  no longer counts metadata entries as files. It reports them separately, for
  example `22 (11 files, 0 directories, 11 metadata)`. The Linux CLI list
  summary and the FLTK status bar count files the same way, and the FLTK GUIs
  show `-` instead of 1970-01-01 for unknown modification times. The core adds
  `bp_archive_info_ex()`, which also returns the number of metadata entries;
  `bp_archive_info_t` is unchanged.
- Atari GUI: Create no longer fails on Hatari with a Windows host GEMDOS
  drive. The unfinished file's date is now checked after it is closed, because
  such drives may report a stale date while the file is open. If Create still
  fails, the alert names the unfinished file that was kept. Long alerts are
  wrapped to fit the GEM alert box, the window title no longer uses a
  temporary buffer, and the progress counter and archive information count
  files instead of entries, so metadata is no longer counted as files.
- Release packages: text files are converted for the target system. DOS,
  Windows, OS/2 and Atari packages use CRLF line endings; DOS and OS/2 use code
  page 437 and the Atari package plain ASCII, with characters the target lacks
  transliterated (an em dash becomes `--`) instead of the whole file staying
  UTF-8. Packages for 8.3 systems (DOS, Windows 3.x, 16-bit OS/2, Atari) name
  the release notes `RELNOTES.TXT`. The Atari package has its own README, and
  the generic README no longer lists options that do not exist. The Windows
  CLI packages no longer contain a stray object file, and the WebAssembly
  package now includes `boltpack.wasm`, without which it could not run.
- BoltLZ is faster on Motorola 68000-family builds (Atari, Amiga, Classic Mac
  68k, X68000). On an emulated 8 MHz 68000, default-level compression is 1.9x
  faster (3.3 to 6.5 KB/s on mixed Silesia data), fast-level compression 2.8x
  and decompression 1.4x. The encoder avoids the 68000's missing 32-bit
  multiply and odd-address word access, and hashes each position once.
  Compressed output is up to 0.25% larger; the archive format is unchanged
  and other CPUs compile to the same code as before.
- Optional hand-written 68000 assembly for the BoltLZ encoder and decoder
  loops (`make atari amiga macos9-68k BOLTLZ_M68K_ASM=1`). Its output, result
  codes and error handling are identical to the C code. On an emulated 8 MHz
  68000, default-level compression is a further 1.9x faster and
  decompression 2.0x (64 to 131 KB/s on mixed data); on a 32 MHz 68030 1.7x
  and 1.8x, and 2.0x and 2.1x with a `-m68020` build.
  `make atari-hatari-boltlz-asm-test` compares it with the C code in Hatari.
  Off by default in `make`; the release packages ship it (see below).
- The assembly builds are the default in the Atari, Amiga, Sinclair QL, Sharp
  X68000 and Classic Mac 68k packages. The programs in the package root are
  the 68000 assembly builds, which run on every CPU of the family. The Atari
  and Amiga packages add a `68020` folder with both programs built for 68020
  to 68060 (they do not start on a 68000), and every package keeps the plain C
  build in a `C_BUILD` folder as a fallback; archives are identical with all
  of them. Built with `make atari-optimized`, `amiga-optimized`,
  `macos9-68k-optimized`, `ql-optimized` and `x68k-optimized`.
- New packages for Windows on ARM64 (`boltpack-VERSION-win-arm64-ARM64.zip`,
  the command-line program built with llvm-mingw by `make win-arm64`),
  FreeBSD (built against the FreeBSD 14.5 userland) and NetBSD (built against
  NetBSD 11.1), cross-compiled with clang and the systems' own sysroots
  (`make freebsd FREEBSD_SYSROOT=...`, `make netbsd NETBSD_SYSROOT=...`).
  These three are built and linked but have not been run: there is no ARM64
  Windows, FreeBSD or NetBSD machine or emulator here. The FreeBSD and NetBSD
  builds needed a fix in `bp_net.c`, whose POSIX feature macros hid
  `IFF_BROADCAST`; the BSD targets had never been built before.
- New statically linked Linux package for 32-bit PowerPC
  (`boltpack-VERSION-linux-ppc-PPC.tar.gz`, `make ppc`), for G3/G4-class
  big-endian systems. Tested under qemu-ppc like the other CPUs: BoltLite and
  Fluff archives have exactly the same size as x86, BoltLZ is 85 bytes
  different (big-endian), archives are exchanged both ways and the unit
  suites pass. Not run on real hardware.
- New statically linked Linux package for LoongArch 64-bit
  (`boltpack-VERSION-linux-loongarch64-LoongArch64.tar.gz`, `make loongarch64`).
  The archive format's creator CPU codes (specification 2.0, section 6.2) gain
  `0x17` for LoongArch (64-bit); the Linux CLI names it "LoongArch 64" and
  older releases show "Unknown" for it but read the archives normally. Tested
  under qemu-loongarch64: every codec gives archives of exactly the same size
  as x86 (BoltLZ included), archives are exchanged both ways and the unit
  suites pass. Not run on real hardware.
- New statically linked Linux package for 64-bit big-endian PowerPC (ppc64,
  ELFv1: POWER and G5-class systems; `boltpack-VERSION-linux-ppc64-PPC64.tar.gz`,
  `make ppc64`). Tested under qemu-ppc64: BoltLite and Fluff archives have
  exactly the same size as x86, BoltLZ is 85 bytes different (big-endian),
  archives are exchanged both ways and the unit suites pass. Not run on real
  hardware.
- New statically linked Linux packages for PA-RISC (`make hppa`,
  `boltpack-VERSION-linux-hppa-PA-RISC.tar.gz`), SuperH SH-4 (`make sh4`,
  `-linux-sh4-SH4`) and little-endian MIPS64 (`make mips64el`,
  `-linux-mips64el-MIPS64el`), tested under qemu-user: BoltLite and Fluff
  archives have exactly the same size as x86, BoltLZ is identical on SH-4 and
  MIPS64el and 85 bytes different on big-endian PA-RISC, archives are exchanged
  both ways and the unit suites pass. Not run on real hardware.
- New statically linked Linux packages for SPARC64, Motorola 68k (68020 or
  later with an MMU) and DEC Alpha (EV56 or later) (`make sparc64`, `m68k`,
  `alpha`): `boltpack-VERSION-linux-sparc64-SPARC64`, `-m68k-M68K` and
  `-alpha-Alpha.tar.gz`. Tested under qemu-user: BoltLite and Fluff archives
  have exactly the same size as x86, BoltLZ is 85 bytes different on SPARC64
  (big-endian, like s390x and MIPS), identical on Alpha and 0.16% larger on
  m68k (the 68k encoder path, as on Atari and Amiga), archives are exchanged
  both ways, and the unit suites pass. The m68k package ships the 68020-60
  assembly BoltLZ build as `boltpack` (plain C build in `C_BUILD`, built with
  `make m68k-optimized`); under qemu-m68k it writes archives of exactly the
  same size as the C build and exchanges them with it and with the host
  (`make m68k-qemu-asm-test`). The BoltLZ unit test now skips its
  frozen-baseline byte comparison on 68k builds, which use that different
  encoder. Not run on real hardware.
- New statically linked Linux packages for MIPS (`make mips`, `mipsel`,
  `mips64`; `mips64el` has a target but no package yet): MIPS32 big-endian and
  little-endian and MIPS64 big-endian, `boltpack-VERSION-linux-mips-MIPS32`,
  `-mipsel-MIPS32el` and `-mips64-MIPS64.tar.gz`. They need MIPS32r2 or later
  (MIPS64r2 for the 64-bit one) and, being static, run on glibc, musl (OpenWrt)
  and uClibc systems. Tested under qemu-user: BoltLite and Fluff archives have
  exactly the same size as x86, BoltLZ on the big-endian builds is 85 bytes
  different from x86 (1,054,170 against 1,054,255; the little-endian build
  matches), archives are exchanged both ways, the unit suites pass and the
  level 9 stream matches x86. Not run on real hardware.
- New statically linked Linux package for ARMv5 and later with software
  floating point (armel, `boltpack-VERSION-linux-armel-ARMv5.tar.gz`, `make
  armel`). The existing ARM 32-bit package targets ARMv7 and does not run on
  the Raspberry Pi 1 and Zero (ARMv6) or on older ARMv5 NAS boxes and
  routers; this one does, on soft-float and hard-float systems alike. Tested
  under qemu-arm on emulated ARMv5 and ARMv6 CPUs: every codec gives archives
  of exactly the same size as x86, archives are exchanged both ways, the unit
  suites pass and the level 9 stream matches x86. Not run on real hardware.
- New Linux packages for 64-bit little-endian PowerPC (ppc64le, POWER8 and
  later, `boltpack-VERSION-linux-ppc64le-PowerPC.tar.gz`) and IBM Z (s390x,
  big-endian, `boltpack-VERSION-linux-s390x-IBM-Z.tar.gz`), built with
  `make ppc64le` and `make s390x` (or `./build.sh ppc64le`, `./build.sh
  s390x`) and including the level 9 optimal parser. Tested under qemu-user:
  BoltLite and Fluff (levels 3, 8 and 9) give archives of exactly the same
  size as x86, BoltLZ on s390x gives valid archives a few bytes different
  from x86 (1,054,170 against 1,054,255 bytes on a 1.6 MB sample), archives
  are exchanged both ways with the x86 build, the unit suites pass (Fluff,
  BoltLZ, archive, compress, code page) and the level 9 stream matches the
  x86 one bit for bit on both CPUs. Not run on real hardware. s390x is the
  first big-endian 64-bit target tested; qemu-s390x's `fstat` omits the
  nanoseconds that `lstat` reports, so the create-time "source changed" check
  needs a build without nanosecond comparison to run there (a real kernel is
  consistent).
- The 16-bit DOS, Windows 3.x and OS/2 1.x packages likewise ship the build
  with the 8086 assembly BoltLite decoder as `bpmini.exe`, which extracts and
  tests faster, with the plain C build in `C_BUILD`
  (`make dos16-optimized win16-optimized os2-16-optimized`); archives are
  identical. The new CP/M-86 package (`boltpack-VERSION-cpm86-x86.zip`) ships
  `BPMINI.CMD` with the same 8086 decoder (plain C build in `C_BUILD`), built
  with the CP/M-86 Open Watcom fork. `make cpm86-boltlite-asm-test` passes in
  the emu2-cpm86 emulator (C and assembly archives match, and the Linux CLI
  reads them), but it has not been run on real hardware. The new RISC OS package (`boltpack-VERSION-riscos-ARM.zip`) does
  the same with the ARM assembly BoltLZ match scan (`make riscos-optimized`),
  about three times faster at compression in the RPCEmu emulator. It was
  tested there (RISC OS 5.30: create, test and extract with both builds,
  archives exchanged with the Linux CLI) but not on real hardware.
- RISC OS: the plain C build (`make riscos`) crashed on start with
  "undefined instruction" because it lacked the ARM flags the optimized build
  used (`-marm -mcpu=arm610 -mlibscl`); both builds now share them.
- Classic Mac 68k has three packages: `boltpack-VERSION-mac68k.hqx` is the
  68000 assembly build for any 68k Mac, `mac68k-68020.hqx` the build for 68020
  and later, and `mac68k-c.hqx` the plain C build.
- Sinclair QL: the c68 compiler's `MC68000` macro now selects the 68000
  BoltLZ code, which the QL build had missed. At original QL speed (sQLux
  68008 timing) BoltLZ compression is 2.2x faster (0.56 to 1.25 KB/s on mixed
  data); decompression is unchanged, as c68 keeps the default decoder.
- Sinclair QL: the package's `boltpack` is an assembly-optimized build (the
  plain C build is `C_BUILD/boltpack`, `c_build_boltpack` in the UQLX
  container), built with `make ql-optimized`. c68's assembler cannot read GNU syntax, so
  `src/core/boltlz_m68k_c68.s` carries the same position-independent machine
  code as data words; `scripts/gen_boltlz_m68k_c68.py` regenerates it and
  `make boltlz-m68k-c68-sync-test` checks it. At original QL speed BoltLZ
  compresses at about 7 KB/s and decompresses at about 49 KB/s (from 0.56
  and 14 KB/s in 1.11). `make ql-sqlux-boltlz-asm-test` compares it with the
  C build in sQLux; its compressed output is identical to the Atari builds.
- Sharp X68000: built for the first time with a real Human68k toolchain
  (elf2x68k, `m68k-xelf-gcc`, now the Makefile default) and run in the run68
  emulator: create, test, list and extraction work and Linux verifies the
  archives. Fixed a missing `fileno` prototype and a progress message that
  reported every file as "(stored)" because it read the FAT metadata entry
  instead of the file's. Its 68000 BoltLZ C path is active automatically.
  `scripts/install-x68k-tools.sh` installs the toolchain and a run68 with a
  fix for its 16-bit `CMPA.W` comparison
  (`scripts/patches/run68x-cmpa-w.patch`), which had made correct compiled
  code appear to fail. Not yet run on a real X68000.
- Sharp X68000: the package has an X68000 README, ASCII text with CRLF line
  endings. Its `boltpack.x` is the assembly-optimized build (`make
  x68k-optimized`; the C build is in `C_BUILD`), whose output in run68 is
  identical to the Atari builds.
  `make x68k-run68-boltlz-asm-test` compares it with the C build.

## 1.11 — Native metadata preservation and usable application transfers

- Archive format remains at version 6. Bolt Mini remains at version 1.3;
  no mini codec or format changes.

- Added a usable round-trip acceptance gate (`make usable-roundtrip-test`),
  with explicit pass/fail/unavailable reporting and retained evidence. It runs
  restored Linux applications with all codecs, a DOS16 program on FAT12, and
  optional Atari and Amiga application checks through existing emulator runners.
  The combined 2026-11-13 run passed Linux, DOS16, Atari TOS 1.62 and Amiga
  checks on the host and in emulators; physical hardware remains unqualified.

- Added same-system transfer and hardware-testing guides describing what each
  frontend preserves, known limitations and how to verify native systems.

- 64-bit Linux, Windows, macOS, Haiku and Plan 9 CLI builds, and the POSIX
  wrappers built on the Linux frontend, now default to Fluff with 256 KiB
  blocks. 32-bit builds keep BoltLZ. `-2` selects BoltLZ and `-b` sets the block
  size. Target profiles that exclude Fluff keep their own codec rules.
- Linux and Windows FLTK GUIs enable multithreaded Fluff by default on
  systems with more than one hardware thread. Saved settings take precedence.
- New native attribute container (metadata namespace `0xFD`, see the
  specification section 2.3.1.2). The macOS CLI stores extended attributes
  other than the resource fork and Finder info, such as Finder tags and
  download URLs, and restores them on macOS. Other readers skip the entry and
  report it as unsupported metadata; archive edits keep it. Archive format 6 is
  unchanged. The container has been exercised only on a Linux host with a
  shim, not on a Mac.
- The macOS CLI reports every attribute, resource fork and Finder info it
  cannot store or restore, with the item, the reason and `errno`, plus a
  one-line summary. `BOLTPACK_DEBUG=1` traces each attribute. Directory Finder
  info is now restored, and a partial result caused only by the Classic
  creation date not being restored is explained.
- Linux: `create` and `add` now store `user.*` extended attributes and POSIX ACLs
  in the native attribute container and record hard links; `extract` restores
  them (hard links only to an identical file it extracted itself). `--security-attrs`
  adds `security.*` and `trusted.*` (file capabilities, SELinux labels). Items that
  cannot be archived (FIFOs, sockets, devices) are now named in a warning instead of
  being skipped silently. Target profiles and Interchange Profile 1 carry none of
  this.
- The Linux FLTK GUI now preserves Linux extended attributes, POSIX ACLs,
  hard links, modes and symbolic links during creation and extraction,
  including selected and flattened extraction. Security attributes are
  controlled by a session-only option.
- Sinclair QL: a file's QDOS type and dataspace (what an executable needs to run)
  are now stored in a small `BP_OS_QL` metadata entry and restored on extraction.
  The QL tool also could not archive any file that has a header on sQLux (its size
  check counted the host file's header bytes and the create aborted); that is fixed.
  Verified in sQLux, not on a real QL.
- Windows CLI: directory symlinks and junctions are no longer followed. A link
  that pointed back up the tree made the whole create fail, and a link to a folder
  outside the tree archived that folder's files. Each link is now reported and
  skipped.
- The Atari CLI and GEM GUI now accept Atari ST accented letters in names (for
  example `café.txt`), which TOS stores as exact bytes; before, extraction refused
  them, so a file with an accented name archived on one Atari could not be
  extracted on another. Names other systems produce for an Atari keep the
  stricter ASCII rule. Spaces remain refused because the Atari C library cuts
  names at a space. Checked on TOS 1.06, 1.62 and 2.05 in Hatari.
- The Atari CLI now extracts archives that lack explicit directory entries, such
  as `boltpack c a.blt dir/file` made on Linux; it used to fail with "cannot
  inspect destination".
- QNX, HP-UX, IRIX, NeXTSTEP, SCO, Tru64 and pre-7.3 AIX can extract again.
  Their wrappers extract by pathname, which cannot be made race-safe, so they
  only write into a new directory they create private to the user (`-o DIR`,
  which must not exist) and open it to its normal permissions afterwards. The
  shared source also no longer needs the `openat()` family to compile in that
  mode. Verified on a Linux host only; none of these systems has been built or
  run.
- The NeXTSTEP wrapper no longer requires `statvfs()` for the temporary-space
  check, allowing builds on systems without that interface.
- The macOS source kits now include the shared headers the CLI needs; the
  previous kits stopped at the first `#include`.
- Source kits now include `VERSION`, standalone builds report 1.11, and
  macOS app bundles read their version from `VERSION` instead of an older
  entry in the release notes.
- The macOS CLI now builds for Mac OS X 10.5 and earlier PowerPC systems in
  principle: `src/frontend/posix/legacy_at.h` emulates the `openat()` family
  and `futimens()` with `fchdir()` on single path components, keeping
  extraction anchored to held directory descriptors. The `ppc` kit build
  enables it. It is verified on a Linux host only, not yet on a PowerPC Mac.
- Finder info records written by the macOS CLI now use the same 10-byte layout
  as the Mac OS 9 frontend, so type and creator codes transfer between the two.
  The macOS reader still accepts the older 18-byte records.

## 1.10 — Target profile parity and zstd removal

- Windows and macOS CLIs now support the shared Linux full, Linux mini,
  generic POSIX, Plan 9, and Haiku BFS target profiles, including automatic
  aliases and name reports.
- The Linux and Windows FLTK GUIs expose a single Compatibility Profile
  dropdown with `None`, `Interchange Profile 1`, and all target profiles,
  plus automatic aliases; the last selection is remembered.
- Method 4 (zstd) has been removed. Use Fluff for maximum ratio. Readers
  reject method-4 archives with `BP_ERR_UNSUPPORTED_METHOD`.
- Removing zstd substantially reduces the modern CLI and GUI binary sizes.
- Bolt Mini remains at version 1.3; no mini codec or format changes.

## 1.9 — Parallel BoltLZ compression

- OpenMP-enabled Linux and Windows CLI builds compress independent BoltLZ
  blocks in parallel on sufficiently large files. `-j N` sets the worker limit;
  `--single-thread` forces sequential compression. Small files stay on the
  sequential path.
- Parallel BoltLZ writes blocks in their original order and keeps the existing
  archive format and decoder compatibility.
- Windows installers leave long PATH values unchanged instead of risking
  truncation.
- Bolt Mini remains at version 1.3.

## 1.8 — Fluff compression improvements

- Fluff's encoder improves compression ratio and reduces encoder memory use.
- New archives use Fluff stream versions `0x09`/`0x89`. BoltPack 1.8 reads
  older Fluff streams, while earlier BoltPack versions cannot decode streams
  written by 1.8.
- The decoder continues to support Fluff streams `0x06`, `0x07`/`0x87`, and
  `0x08`/`0x88`.

## 1.7 — Compact BoltLite for constrained targets

- BoltLite uses a compact variable-form bitstream in archive format 5.
- The encoder workspace drops from 29,200 to 18,432 bytes; the decoder needs
  no codec scratch.
- 16-bit mini builds use native 16-bit match positions for blocks up to 32 KiB.
- Previous BoltPack binaries remain the way to extract format-4 archives.

## 1.6 — BoltLZ integration

- BoltLZ is the default method 2 codec, using Balanced mode.
- `-2` / `--boltlz` selects it; `-l 1` selects Fast and `-l 2` Balanced.
- Archives use format 4; readers reject every other archive version.
- Encoder workspace is cached per archive; decoder buffers require no padding.
- Full, mini, GUI and source-kit builds use BoltLZ, compiled with `-O2`.

## v1.5.0 — August 2026

**Version:** 1.5
**Status:** Stable

### License and dependency change

- **Relicensed from GPLv2 to the BSD 2-Clause "Simplified" License.** BoltPack
  code is now BSD-2-Clause; bundled third-party components retain their own
  license notices.

### What's new

- `creator_ver` in new archives: `0x01, 0x05`.
- Mini build (`bpmini`) bumped to 1.3.

---

## v1.4 — July 2026

**Version:** 1.4
**Status:** Stable

### Archive format

**Format version bumped to 3.** v3 archives are not readable by BoltPack 1.3
or earlier. v3 readers cannot read v2 archives (strict version check). The
`creator_ver` bytes in archives written by BoltPack 1.4 are `0x01, 0x04`.

### What's new

#### Archive format v3

- **Per-block CRC-32** — every compressed block now carries a 4-byte CRC-32
  field. The block header grows from 8 to 12 bytes (`comp_size + orig_size +
  block_crc`). Readers verify the CRC before decompressing; a mismatch is
  reported as `BP_ERR_CHECKSUM`. This makes corruption detectable at the
  earliest possible point in the read path rather than only at the whole-entry
  checksum.
- **`total_orig` in file-table header** — the 8-byte table header grows to 16
  bytes by appending the sum of all `original_size` values. Listing and info
  commands read total uncompressed size directly from the table header without
  scanning every entry record.
- **Unix permission bits in entry flags** — the entry `flags` field (previously
  reserved) now carries bit 15 (`BP_ENTRY_FLAG_MODE_VALID`) and bits 0–11
  (`BP_ENTRY_FLAG_MODE_MASK`) for the 12-bit Unix permission field
  (`st_mode & 0x0FFF`). On the Linux frontend, permissions are stored at create
  time and restored with `chmod` at extract time. Unknown flag bits are accepted
  silently for forward compatibility. New `bp_archive_add_entry_ex` and
  `bp_archive_pack_entry_ex` API variants let frontends set flags without
  modifying existing call sites.
- **`archive_size` is now normative for v3** — a v3 reader must verify that the
  stored `archive_size` matches the actual file size; mismatch → `BP_ERR_TRUNCATED`.
  Writers must store the correct total file size. (v2: informational only.)

#### CRC-32 as the only checksum

Adler-32 (`checksum_type = 0`) is fully retired. Writers have not emitted it
since v1.2, and v3 now makes `checksum_type = 1` (CRC-32) mandatory. Readers
encountering `checksum_type != 1` on a v3 archive return `BP_ERR_CORRUPT`.
The `BP_ENABLE_ADLER32` build flag is retained for unit-testing the function
itself.

#### zstd multi-threaded compression

The Linux CLI and Linux/Windows FLTK GUI frontends now run zstd compression
with multiple threads when `-j N` is given alongside `-Z`. The sequential
path is unchanged. No archive-format impact.

#### Mini build (bpmini 1.2)

- Lazy allocation of the BoltLite work buffer (16-bit path, 29 200 bytes) and
  LZO work buffer (32-bit path, 64 KB): memory is malloc'd on the first
  create call and cached for process lifetime. Extract, list, test, and info
  operations no longer pay for compression scratch at startup.
- Per-entry extract buffers hoisted to once-per-run: two malloc/free pairs per
  run instead of two per entry, eliminating far-heap churn on DOS.
- DOS-16 and Win16 frontends: full list, info, test, extract, create, append,
  and delete command set aligned with the full build's CLI conventions.
- Watcom builds: `-zm` flag added for function-level segments so `option
  eliminate` can strip dead functions. linuxmini binary stripped of unwind
  tables, symbol tables, and build-id.

#### Correctness and internal quality

- **Append bug fix** — an off-by-one in `bp_archive_open_append` caused the
  last byte of the old file table to be included in the first new data block,
  corrupting archives created via append on v2 archives with certain table
  alignments.
- **Codec reentrancy** — Fluff, zstd, and miniLZO compression contexts are now
  fully allocated per-call; no static state remains in the codec layer, making
  the core safe for process-level concurrent use (one archive per thread).
- **Security fixes** — path traversal checks tightened; symlink target
  validation added (`bp_symlink_target_is_safe`); integer overflow guards added
  to block-size arithmetic in the decompression path.
- **Layering cleanup** — archiver internal helpers moved out of `archiver.h`
  into a private header; public surface area of `bp_archive_t` reduced.
- **zstd error strings** moved out of the vendored `lib/zstd/zstd.c` into the
  wrapper (`zstd_wrap.c`) so the vendored file tracks upstream cleanly.
- **stderr fallback removed from core** — the archiver core no longer writes to
  `stderr` directly; all diagnostics go through the `bp_log_fn` callback.
  Frontends that do not set a log callback silently discard diagnostic messages.

### Codec table

| Method | Name   | Intended use                                   |
| ------ | ------ | ---------------------------------------------- |
| 0      | Stored | Incompressible data or raw fallback            |
| 1      | BoltLite   | Small-memory and 16-bit compatible compression |

## v1.3 — July 2026

**Version:** 1.3
**Status:** Stable

### What's new

- **LAN send/receive** — transfer archives directly between machines on the
  local network without a shared filesystem or external service.
  - `boltpack listen` starts a receiver; `boltpack scan` lists active receivers.
  - `--send HOST` streams a newly created archive to a named or IP-addressed
    receiver immediately after the create step.
  - Discovery uses UDP broadcast so receivers are found by friendly name; no
    manual IP entry required on typical home/office networks.
  - Broadcast is sent on every network interface, fixing discovery when a
    multi-homed host or VPN adapter is present.
- **Receiver options:**
  - `--name NAME` — advertise a friendly name (listen) or identify the sender
    (send); defaults to the system hostname.
  - `--auto` / `--prompt` — accept all incoming transfers silently, or prompt
    before each one (default: prompt).
  - `--autoextract` — unpack the received archive into files immediately rather
    than saving the `.bolt` file.
  - `--autoverify` — re-read and verify the saved `.bolt` from disk after
    download completes.
  - `--timeout N` — scan wait time in seconds (default: 2).
  - `-o PATH` — save received archives (or extracted files) to a specific
    directory; the directory is created automatically if it does not exist.
- **GUI integration** (FLTK frontends, Linux and Windows):
  - Create dialog gains a **Send over network** action alongside the existing
    **Save** action; choosing it opens a receiver picker populated by a live
    LAN scan.
  - The receiver picker shows each host's friendly name, IP address, and
    accept mode.
- **Platform coverage** — LAN networking is enabled on all 32-bit and 64-bit
  targets that have a POSIX socket layer or WinSock2: Linux (x86-64, ARM,
  ARM64, RISC-V), musl static, macOS, Haiku, FreeBSD, NetBSD, illumos, GNU
  Hurd, Windows (CLI and FLTK GUI), and all tier-3/tier-4 cross targets.
  16-bit and bare-metal targets are not affected.
- **Bug fix** — `boltpack listen -o DIR` in save mode (no `--autoextract`) now
  creates the output directory if it does not already exist, rather than
  failing silently and discarding the received archive.

### Archive format

Format version remains **2** (no archive-format changes in this release). The
`creator_ver` bytes in archives written by BoltPack 1.3 are `0x01, 0x03`.

### Codec table

| Method | Name    | Intended use                                          |
| ------ | ------- | ----------------------------------------------------- |
| 0      | Stored  | Incompressible data or raw fallback                   |
| 1      | BoltLite    | Small-memory and 16-bit compatible compression        |
| 2      | miniLZO | Fast general-purpose compression; current default     |
| 3      | Fluff   | High compression ratio; all full-build targets        |
| 4      | zstd    | Best compression ratio; modern 32/64-bit targets only |

---

## v1.2 — June 2026

**Version:** 1.2
**Status:** Stable

### Changes

- **Archive format version 2** — `BP_FORMAT_VERSION` bumped from 1 to 2. All
  version checks are now strict equality: archives from v1.0 and v1.1 are
  rejected with `BP_ERR_VERSION`, and v1.2 archives are rejected by older
  readers. No backward-compatibility layer.
- **Improved BoltLite codec** (method 1):
  - Sliding window expanded from 2 048 to 4 096 bytes, improving compression
    ratio on most real-world files.
  - Back-distance encoding replaces the old absolute ring-buffer position.
    The decoder now reads matches directly from the output buffer; the scratch
    buffer for decompression is eliminated entirely (was 2 KB minimum).
  - Token format is now a 12+4 bit back-distance/length split (was 11+5
    absolute-position/length). Back-distance range 1–4 096, match length 3–18.
  - Lazy matching and BST-based encoder retained; encoder scratch grows from
    14 900 to 29 200 bytes (fits comfortably in the 16-bit far data segment).
- **Mini build** (`bpmini`) version bumped to 1.1. Shares the improved BoltLite
  codec; decoder scratch eliminated on 16-bit targets as well.
- Archive format version is now **2**; `creator_ver` in new archives: `0x01, 0x02`.

### Codec table

| Method | Name    | Intended use                                          |
| ------ | ------- | ----------------------------------------------------- |
| 0      | Stored  | Incompressible data or raw fallback                   |
| 1      | BoltLite    | Small-memory and 16-bit compatible compression        |
| 2      | miniLZO | Fast general-purpose compression; current default     |
| 3      | Fluff   | High compression ratio; all full-build targets        |
| 4      | zstd    | Best compression ratio; modern 32/64-bit targets only |

---

## v1.1 — June 2026

**Version:** 1.1  
**Status:** Stable

### What's new

- **Method 4: zstd (Zstandard)** — best compression ratio in BoltPack, enabled
  by default on all modern 32/64-bit targets (Linux, macOS, Windows, ARM64,
  RISC-V). Vintage/16-bit targets return `BP_ERR_UNSUPPORTED_METHOD` when
  encountering a method-4 archive.
- New CLI flag `-Z` / `--zstd` selects zstd; combines with `-l 1`–`-l 9` to
  map to zstd native levels 1, 2, 3, 5, 7, 9, 12, 15, 19.
- Block size auto-set to 256 KB when `-Z` is used without `-b`.
- GUI compression dialog (FLTK frontends) shows a "zstd" radio button on builds
  with `BOLTPACK_ZSTD`, with Fast / Normal / Best level selector.
- zstd 1.5.7 vendored as `lib/zstd/` (single-file amalgamation, BSD 2-Clause).

### Archive format

Format version remains **1** (archive-level major version unchanged). The new
method value `4` fits within the existing single-byte `method` field and is
defined in the v1.0 specification. A BoltPack 1.0 reader encountering a method-4
archive returns the already-defined `BP_ERR_UNSUPPORTED_METHOD` error code.

The `creator_ver` bytes in new archives written by BoltPack 1.1 are
`0x01, 0x01`.

### Compression summary

| Method | Name    | Intended use                                          |
| ------ | ------- | ----------------------------------------------------- |
| 0      | Stored  | Incompressible data or raw fallback                   |
| 1      | BoltLite    | Small-memory and 16-bit compatible compression        |
| 2      | miniLZO | Fast general-purpose compression; current default     |
| 3      | Fluff   | High compression ratio; all full-build targets        |
| 4      | zstd    | Best compression ratio; modern 32/64-bit targets only |

---

## v1.0 — April 2026

**Version:** 1.0  
**Status:** Stable

## Highlights

BoltPack 1.0 is the first stable release of the archive format and reference
implementation.

- Stable archive format version 1 with little-endian headers, UTF-8 archive
  paths, Adler-32 checksums, and block-based storage.
- Four archive methods:
  - Method 0: Stored
  - Method 1: BoltLite
  - Method 2: miniLZO
  - Method 3: Fluff
- Full frontend and core support for modern and vintage targets, including the
  16-bit mini build path.
- FLTK GUI frontend for Linux x86-64, Windows 32-bit, and Windows 64-bit.
- Windows Total Commander WCX plugin plus the `boltpack-config.exe`
  configuration utility.
- Canonical documentation set for format, algorithms, architecture,
  portability, and frontend behavior.

## Compression Summary

BoltPack 1.0 ships the following compression choices:

| Method | Name    | Intended use                                      |
| ------ | ------- | ------------------------------------------------- |
| 0      | Stored  | Incompressible data or raw fallback               |
| 1      | BoltLite    | Small-memory and 16-bit compatible compression    |
| 2      | miniLZO | Fast general-purpose compression; current default |
| 3      | Fluff   | Best compression ratio in the full build          |

The archive layer applies the 99% threshold per block, so a block may be stored
raw even when the entry method remains 1, 2, or 3.

## CLI Notes

Current CLI frontends use these method-selection conventions unless a specific
platform documents a smaller subset:

- no compression flag: miniLZO default
- `-0`: stored
- `-1`: BoltLite
- `-F`: Fluff

Typical usage:

```sh
boltpack c archive.bolt files...
boltpack c -0 archive.bolt files...
boltpack c -1 archive.bolt files...
boltpack c -F archive.bolt files...

boltpack x archive.bolt
boltpack x -o outdir archive.bolt
boltpack l archive.bolt
boltpack i archive.bolt
boltpack t archive.bolt
```

## Platform Scope

BoltPack targets modern Unix-like systems, Windows, macOS, classic Mac OS,
Amiga, Atari, DOS, RISC OS, Haiku, Plan 9, and several additional native or
cross-compiled targets. The project is structured so the portable core remains
strict ANSI C89 while platform-specific I/O and UI concerns stay inside the
frontends.

## Documentation

The product documentation is centered on these canonical files under `docs/`:

- `specification-1.0.md`
- `format.md`
- `algorithms.md`
- `architecture.md`
- `portability.md`
- `frontends.md`

Support documentation remains available where it adds value without duplicating
the canonical set:

- `docs/BUILD.md`
- `docs/mini.md`
- `docs/README.md`

Process documentation now lives outside `docs/`, primarily in `dev/`.

## Validation

Relevant repository checks for the stable release include:

```sh
make
python3 test/check_boltpack.py
python3 test/test_roundtrip.py
python3 test/test_fluff.py
python3 test/test_format.py
```

## Known Constraints

- No multithreading.
- No archive encryption.
- No solid archive mode.
- Frontends may expose only a subset of supported methods where platform
  constraints require it.

## Mac OS 9 68k Fixes

- The `macos9-68k` HQX package now writes classic BinHex CRC values using raw
  `crc_hqx(...)` results with no two-zero-byte finalization. That matches the
  de facto behavior used by classic decoders and fixes the deterministic `bad
crc` failures seen with the previous flushed-CRC variant.
- The Retro68 Mac OS 9 68k frontend now builds against the shared core archive
  and compression headers directly instead of relying on drift-prone local
  copies. The stale local header/types had diverged far enough to produce bogus
  `BP_ERR_IO` failures when creating directory entries in new archives.
- Mac 68k diagnostic logging now preserves the sign of BoltPack error codes, so
  `-1` is logged as `-1` instead of `1`.

## Version History

### 1.4

- Archive format version bumped to 3 (strict; v1.3 and earlier archives rejected).
- Per-block CRC-32 in block headers (12-byte v3 block headers).
- 16-byte file-table header with `total_orig` sum field.
- Unix permission bits in entry `flags`; stored and restored on Linux.
- `archive_size` field is normative for v3 (reader must verify).
- Adler-32 fully retired; `checksum_type = 1` (CRC-32) mandatory in v3.
- zstd multi-threaded compression on Linux CLI and FLTK GUI.
- Mini build bumped to 1.2: lazy work-buffer allocation, hoisted extract buffers, DOS/Win16 frontend completions.
- Append bug fix, codec reentrancy, security fixes, layering cleanup.
- `creator_ver` in new archives: `0x01, 0x04`.

### 1.3

- LAN send/receive added (`listen`, `scan`, `--send`). Enabled on all 32-bit+ POSIX and Windows targets.
- FLTK GUI gains Send over network action on Linux and Windows.
- `creator_ver` in new archives: `0x01, 0x03`.

### 1.2

- Archive format version bumped to 2 (strict; v1.0/v1.1 archives rejected).
- BoltLite codec improved: 4 096-byte sliding window, back-distance encoding, decoder scratch eliminated.
- Mini build bumped to 1.1; shares improved BoltLite codec.
- `creator_ver` in new archives: `0x01, 0x02`.

### 1.1

- Method 4 (zstd 1.5.7) added. Enabled by default on modern targets.
- GUI compression dialogs updated with zstd option.
- `creator_ver` in new archives: `0x01, 0x01`.

### 1.0

- First stable BoltPack archive format release.
- Stable four-method numbering finalized as stored, BoltLite, miniLZO, Fluff.
- Fluff v0x05 documented as the current native high-ratio codec.
- FLTK GUI frontend ships for Linux x86-64, Windows 32-bit, and Windows 64-bit.
- Pre-built binaries available for 18 platforms including Amiga 68k, Atari TOS,
  Classic Mac OS 9 68k, Haiku, MS-DOS (16-bit and 32-bit), GNU Hurd, WebAssembly,
  and all major Linux ABI variants.
- Documentation consolidated around canonical product docs plus narrow support
  docs.
