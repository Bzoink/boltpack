# BoltPack

![BoltPack](resources/pics/boltpack_logo_wb.png)

[![CI](https://github.com/Bzoink/boltpack/actions/workflows/ci.yml/badge.svg)](https://github.com/Bzoink/boltpack/actions/workflows/ci.yml)
[![License: BSD-2-Clause](https://img.shields.io/badge/License-BSD--2--Clause-blue.svg)](LICENSE.md)
[![Latest Release](https://img.shields.io/github/v/release/Bzoink/boltpack?label=download)](https://github.com/Bzoink/boltpack/releases/latest)

Lightweight file archiver designed for maximum portability — from an 8088 PC
running DOS to a modern x86-64 Linux box, including AmigaOS, Atari TOS,
Classic Mac OS, RISC OS, Haiku, Plan 9, z/OS, and many more.

The portable archive core and baseline codecs use strict ANSI C89. Optional
modern builds add the C11/OpenMP Fluff encoder; frontends use the language and
system APIs of each platform.

BoltPack is intended to run on real vintage hardware as well as modern systems,
to ease data transfer and archival between platforms.

> **On AI assistance:** this project was written with substantial help from AI
> tooling. Without it, the 40-platform scope would not have been reachable for a
> single author. The archive format, architecture, and portability rules are the
> author's; much of the implementation work was AI-assisted.

## Downloads

Pre-built binaries for the current release (**v1.13**) are below. Every release
also ships [SHA256SUMS.txt](https://github.com/Bzoink/boltpack/releases/download/v1.13/SHA256SUMS.txt) for verification.
This release includes BoltPack Mini 1.5. See the [1.13 release notes](RELEASE-NOTES.md#113--boltpack-micro-encrypted-archives-and-destination-checks)
for the changes in this version.

The Atari, Amiga, Classic Mac 68k, QL, X68000, RISC OS, DOS 16-bit, Windows 3.x,
OS/2 1.x, CP/M-86 and Linux m68k programs are the assembly-optimized builds; each package also
holds the plain C build (a `C_BUILD` folder, or `mac68k-c.hqx` on the Mac) as a
fallback, and the Atari, Amiga and Mac packages have a 68020 version.

| Platform                      | Download                                                                                                                                   |
| ----------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------ |
| Linux x86-64                  | [boltpack-1.13-linux-x86-64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-x86-64.tar.gz)             |
| Linux x86-64 static (musl)    | [boltpack-1.13-musl-x86-64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-musl-x86-64.tar.gz)               |
| Linux x86-64 GUI (FLTK)       | [boltpack-1.13-linux-gui-x86-64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-gui-x86-64.tar.gz)     |
| macOS Intel + Apple Silicon   | [boltpack-1.13-macosx-universal.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-macosx-universal.tar.gz)     |
| Linux x86 32-bit              | [boltpack-1.13-linux-x86-x86.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-x86-x86.tar.gz)           |
| Linux ARM64                   | [boltpack-1.13-linux-arm64-ARM.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-arm64-ARM.tar.gz)       |
| Linux ARM32                   | [boltpack-1.13-linux-arm32-arm.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-arm32-arm.tar.gz)       |
| Linux ARMv5/ARMv6 (armel)     | [boltpack-1.13-linux-armel-ARMv5.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-armel-ARMv5.tar.gz) |
| Linux MIPS32 (mips)           | [boltpack-1.13-linux-mips-MIPS32.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-mips-MIPS32.tar.gz) |
| Linux MIPS32 LE (mipsel)      | [boltpack-1.13-linux-mipsel-MIPS32el.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-mipsel-MIPS32el.tar.gz) |
| Linux MIPS64 (mips64)         | [boltpack-1.13-linux-mips64-MIPS64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-mips64-MIPS64.tar.gz) |
| Linux MIPS64 LE (mips64el)    | [boltpack-1.13-linux-mips64el-MIPS64el.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-mips64el-MIPS64el.tar.gz) |
| Linux SPARC64                 | [boltpack-1.13-linux-sparc64-SPARC64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-sparc64-SPARC64.tar.gz) |
| Linux m68k (68020+, assembly) | [boltpack-1.13-linux-m68k-M68K.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-m68k-M68K.tar.gz) |
| Linux PowerPC 32-bit (ppc)    | [boltpack-1.13-linux-ppc-PPC.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-ppc-PPC.tar.gz) |
| Linux PowerPC 64 BE (ppc64)   | [boltpack-1.13-linux-ppc64-PPC64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-ppc64-PPC64.tar.gz) |
| Linux LoongArch64             | [boltpack-1.13-linux-loongarch64-LoongArch64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-loongarch64-LoongArch64.tar.gz) |
| Linux Alpha                   | [boltpack-1.13-linux-alpha-Alpha.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-alpha-Alpha.tar.gz) |
| Linux PA-RISC (hppa)          | [boltpack-1.13-linux-hppa-PA-RISC.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-hppa-PA-RISC.tar.gz) |
| Linux SuperH SH-4 (sh4)       | [boltpack-1.13-linux-sh4-SH4.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-sh4-SH4.tar.gz) |
| FreeBSD x86-64                | [boltpack-1.13-freebsd-x86-64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-freebsd-x86-64.tar.gz) |
| NetBSD x86-64                 | [boltpack-1.13-netbsd-x86-64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-netbsd-x86-64.tar.gz) |
| Linux RISC-V 64               | [boltpack-1.13-riscv-riscv64.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-riscv-riscv64.tar.gz)           |
| Linux PowerPC 64 (ppc64le)    | [boltpack-1.13-linux-ppc64le-PowerPC.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-ppc64le-PowerPC.tar.gz) |
| Linux IBM Z (s390x)           | [boltpack-1.13-linux-s390x-IBM-Z.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux-s390x-IBM-Z.tar.gz) |
| Windows 64-bit installer      | [boltpack-1.13-win64-setup.exe](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-win64-setup.exe)                     |
| Windows 64-bit CLI            | [boltpack-1.13-win64-x86-64.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-win64-x86-64.zip)                   |
| Windows ARM64 CLI             | [boltpack-1.13-win-arm64-ARM64.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-win-arm64-ARM64.zip) |
| Windows 64-bit GUI (FLTK)     | [boltpack-1.13-win64-fltk-gui-x86-64.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-win64-fltk-gui-x86-64.zip) |
| Windows 32-bit installer      | [boltpack-1.13-win32-setup.exe](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-win32-setup.exe)                     |
| Windows 32-bit CLI            | [boltpack-1.13-win32-x86.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-win32-x86.zip)                         |
| Windows 32-bit GUI (FLTK)     | [boltpack-1.13-win32-fltk-gui-x86.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-win32-fltk-gui-x86.zip)       |
| Total Commander plugin 64-bit | [boltpack-1.13-totalcmd-plugin-win64.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-totalcmd-plugin-win64.zip) |
| Total Commander plugin 32-bit | [boltpack-1.13-totalcmd-plugin-win32.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-totalcmd-plugin-win32.zip) |
| Windows 3.x 16-bit (Mini + Micro)     | [boltpack-1.13-win16-x86.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-win16-x86.zip)                         |
| MS-DOS 16-bit (Mini + Micro)          | [boltpack-1.13-dos16-x86.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-dos16-x86.zip)                         |
| CP/M-86 (Mini + Micro)                | [boltpack-1.13-cpm86-x86.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-cpm86-x86.zip) |
| OS/2 1.x 16-bit (Mini + Micro)        | [boltpack-1.13-os2-16-x86.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-os2-16-x86.zip)                       |
| Amiga 68k (CLI + GUI)         | [boltpack-1.13-amiga-m68k.lha](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-amiga-m68k.lha)                       |
| Atari TOS + GEM GUI           | [boltpack-1.13-atari-m68k.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-atari-m68k.zip)                       |
| Classic Mac 68k               | [boltpack-1.13-mac68k.hqx](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-mac68k.hqx) |
| Sinclair QL                   | [boltpack-1.13-ql-M68K.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-ql-M68K.zip) |
| Sharp X68000                  | [boltpack-1.13-x68k-m68k.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-x68k-m68k.zip) |
| RISC OS (ARM)                 | [boltpack-1.13-riscos-ARM.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-riscos-ARM.zip) |
| WebAssembly                   | [boltpack-1.13-wasm-wasm32.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-wasm-wasm32.zip)                     |
| Linux Mini (32-bit) | [boltpack-1.13-linux32mini-x86.tar.gz](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-linux32mini-x86.tar.gz) |
| Commodore 64 Micro | [boltpack-1.13-micro-c64.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-micro-c64.zip) |
| CP/M-80 Micro | [boltpack-1.13-micro-cpm80.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-micro-cpm80.zip) |
| Apple II ProDOS Micro | [boltpack-1.13-micro-apple2.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-micro-apple2.zip) |
| Atari 800 Micro | [boltpack-1.13-micro-atari800.zip](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-micro-atari800.zip) |

The [complete source archive](https://github.com/Bzoink/boltpack/releases/download/v1.13/boltpack-1.13-source.tar.gz) contains the source tree used for the release builds.

Source kits for legacy targets and platforms that require a native build
(Classic Mac OS, Solaris, IRIX, HP-UX, AIX, OpenBSD, RISC OS, MorphOS, AROS,
Sinclair QL, Sharp X68000, Haiku, and others) are attached to the same
[release](https://github.com/Bzoink/boltpack/releases/latest).

Verify a download against the release checksums:

```sh
sha256sum -c SHA256SUMS.txt --ignore-missing
```

## Quick Start

```sh
make
./build/linux/boltpack c archive.bolt myfiles/    # create
./build/linux/boltpack l archive.bolt             # list
./build/linux/boltpack x archive.bolt             # extract
```

For maximum compression on a modern machine:

```sh
make modern
./build/linux/boltpack c -F --best archive.bolt myfiles/
```

To split an archive over diskettes, CDs or other media (Linux CLI):

```sh
./build/linux/boltpack c -v 1.44M backup.bolt myfiles/   # backup.000 ... backup.bolt
./build/linux/boltpack x backup.bolt                     # asks for missing volumes
```

Sizes use K, M, G (x1000) or Ki, Mi, Gi (x1024); `--pause` asks for new media
before each volume. Full CLIs with volume support and the DOS16, Win16 and
Linux Mini CLIs accept these options. On DOS16, for example, use
`bpmini c -v 1.44M --pause A:\BACKUP.BLT DOCS`. Use a CLI with volume
support to read a complete set. See the [frontend guide](docs/frontends.md#volume-sets-on-the-other-clis)
for platform limits.

Run `boltpack help` for the full command list, or `boltpack help advanced` for
expert tuning switches.

**Opt-in encryption.** `make ENABLE_ENCRYPTION=1` builds the
Linux CLI with password- and key-protected archives (`boltpack create --encrypt ...`,
format 8). Other supported builds and their test coverage are listed in the
[encryption guide](docs/encryption.md). The format 8 wire layout is frozen
for both suites. Independent security review is pending.

## BoltPack Micro

The initial experimental Micro targets are the Commodore 64, Z80 CP/M-80,
Apple II with ProDOS, and Atari 800. Each build includes `BPMK` to create
Stored archives by default or BoltLite archives with `-z`, and `BPMX` to
extract both methods. Micro 1.2 adds relative paths and explicit directory
records; readers continue to accept flat Micro 1.1 archives.

BoltPack frontends recognize Micro archives by their header. The 32-bit and
64-bit frontends can also create them.

- **Command line** uses `create --micro` or `c --micro`. Use `-0` for Stored
  or `-1` for BoltLite. The 32-bit Linux `bpmini` uses `c --micro` with
  `-m0` or `-m1`. Use a new archive filename on Plan 9 and Sinclair QL.
- **16-bit DOS, Windows 3.x, OS/2 1.x, and CP/M-86** use a separate
  `BPMICRO` program. Use
  `BPMICRO C -m1 TRANSFER.BLM FILE.TXT` to create a BoltLite archive.
  Stored (`-m0`) is the default. Use `BPMICRO X TRANSFER.BLM` to extract,
  `L` to list, `T` to test, or `I` for information. The two programs
  identify the archive format by its header and point to each other when needed.
- **Desktop apps** create Micro when you save with a `.blm` extension. Use
  a new filename on Classic Mac OS.
- **Total Commander** can create Micro through the BoltPack packer plugin
  when you name the new archive with a `.blm` extension.

```sh
./build/linux/boltpack create --micro transfer.blm HELLO.TXT NOTES.TXT
./build/linux/boltpack list transfer.blm
./build/linux/boltpack test transfer.blm
./build/linux/boltpack extract -o received transfer.blm
```

The `create --micro` command defaults to BoltLite and 8 KiB blocks. It
accepts `512`, `1k`, `2k`, `4k`, or `8k` with `-b`. Use the joined form,
such as `-b2k`, in `bpmini`. The full Linux CLI traverses directory inputs
recursively and stores empty directories. Linux Mini takes individual
regular files. Paths must be valid UTF-8, safe, at most 63 bytes, and unique
ignoring ASCII case. Micro omits links, metadata and resource forks. It uses
a single plain archive. Create a new archive to change the set of files.

For transfers to 8-bit systems, use `--target-profile` with `create` in the
Linux, Windows, or macOS CLI. The Linux and Windows FLTK apps offer the same
targets in the compatibility profile list.

| Profile | Block size | Archive paths |
| --- | --- | --- |
| `c64` | 8 KiB | Flat names, up to 16 ASCII letters, digits, periods, hyphens, or underscores |
| `cpm80` | 8 KiB | Flat CP/M 8.3 names |
| `apple2` | 4 KiB | ProDOS folders and files, up to 15 characters per component |
| `atari800` | 8 KiB | Flat Atari DOS 8.3 names starting with a letter |

These profiles select Micro and use BoltLite level 2 by default. The CLI
accepts `-0` for Stored, `-l 1` for faster BoltLite creation, and `-b` for
smaller blocks. Names that collide ignoring ASCII case are refused. ProDOS
and Atari DOS paths are stored in uppercase.

```sh
boltpack create --target-profile=apple2 TRANSFER.BLM DOCUMENTS
boltpack create --target-profile=cpm80 -0 TRANSFER.BLM README.TXT
```

`make dos16`, `make win16`, `make os2-16`, and `make cpm86` build both
programs for their respective platform. `BPMICRO` uses local 8.3 file names
and creates new files only. On DOS, `BPMICRO X TRANSFER.BLM OUT` extracts
into an existing directory. DOS16 and CP/M-86 have been tested in DOSBox-X
and emu2.

Run `make micro-binaries` to build all four 8-bit targets, or use one of the
targets below.
The builds need Python 3 and the compiler indicated for each platform.

| Platform | Make target | Compiler | Binaries |
| --- | --- | --- | --- |
| Commodore 64 | `micro-c64` | cc65 | `build/micro/c64/BPMK.prg` and `BPMX.prg` |
| CP/M-80 (Z80) | `micro-cpm80` | SDCC | `build/micro/cpm80/BPMK.COM` and `BPMX.COM` |
| Apple II (ProDOS) | `micro-apple2` | cc65 | `build/micro/apple2/BPMK.as` and `BPMX.as` |
| Atari 800 | `micro-atari800` | cc65 | `build/micro/atari800/BPMK.xex` and `BPMX.xex` |

Import the Apple II AppleSingle files with a ProDOS disk tool that preserves
the embedded BIN type and load address. With their disk names set to
`BPMK` and `BPMX`, start them with `BRUN BPMK` or `BRUN BPMX` from
BASIC.SYSTEM.

Both programs have been exercised in VICE, RunCPM, LinApple (Apple IIe with
ProDOS 2.4.3), and Atari800 (Atari 800 with Atari DOS 2.0S). Real-hardware
validation is pending.

## Compression Methods

| Flag | Method | ID  | Description                                               |
| ---- | ------ | --- | --------------------------------------------------------- |
| `-2` | BoltLZ | 2   | Fast general-purpose compression                |
| `-0` | Stored | 0   | No compression; raw byte copy                             |
| `-1` | BoltLite   | 1   | Small-memory LZ77; suited for 16-bit targets              |
| `-F` | Fluff  | 3   | Default on 64-bit CLIs; LZ77 + FSE/tANS                   |

64-bit CLIs default to Fluff with 256 KiB blocks; 32-bit CLIs keep BoltLZ.
Target profiles can select different defaults. Use `-2` to select BoltLZ.

BoltLZ defaults to Balanced; `-l 1` selects Fast and `-l 2` selects Balanced.
Fluff supports levels 1–9 (the default is 8; `--best` is 9). When `-F` is used
without `-b`, block size is set to 256 KB automatically. Level 9 in builds with
the fast-Fluff encoder uses an optimal parser that compresses about 4% smaller
and takes about twice as long; archives remain readable by every build.

On OpenMP-enabled Linux and Windows CLI builds, BoltLZ and Fluff
automatically use multiple processors for sufficiently large workloads. Use
`--single-thread` to force serial compression, `-j N` to set the worker count,
and `-g N` to tune Fluff grouping (see `boltpack help advanced`). Linux FLTK,
Windows FLTK, macOS Cocoa, and Haiku GUIs expose a **Use Multi-threaded Fluff**
toggle.

## Platform Support

BoltPack targets over 40 platforms across 12 CPU families (x86, ARM, PowerPC,
68k, MIPS, RISC-V, s390x, SPARC, Alpha, PA-RISC, SuperH and LoongArch):

**Linux** · **Windows** · **macOS** · **Classic Mac OS** · **AmigaOS** ·
**Atari TOS/MiNT** · **MS-DOS** · **CP/M-86** · **OS/2** · **RISC OS** ·
**Haiku/BeOS** · **Plan 9** · **FreeBSD** · **NetBSD** · **OpenBSD** ·
**Solaris/Illumos** · **IRIX** · **HP-UX** · **AIX** · **Tru64** ·
**NeXTSTEP/OPENSTEP** · **QNX** · **Hurd** · **OpenVMS** · **z/OS** ·
**MorphOS** · **AROS** · **AmigaOS 4** · **Sinclair QL** · **Sharp X68000** ·
**WebAssembly** · and more

See [docs/portability.md](docs/portability.md) for the full platform table, CPU
families, compiler requirements, and C89 coding constraints.

## Building

```sh
make            # Linux x86-64 (default)
make modern     # OpenMP-enabled parallel compression
make arm64      # Linux ARM64
make musl       # static binary (musl libc)
make linux-gui  # FLTK GUI
make win32      # Windows 32-bit (cross-compiled from Linux)
make win64      # Windows 64-bit (cross-compiled from Linux)
make cross-all  # all cross-compilation targets
make clean
```

See [docs/BUILD.md](docs/BUILD.md) for native build instructions across all
platforms and cross-compilation details.

## Testing

```sh
make test                                    # unit tests + CLI integration tests
make unit-test                               # unit tests only
make usable-roundtrip-test                    # restored applications and failure preservation (Linux)
python3 test/check_boltpack.py --verbose     # integration tests, verbose
```

## Documentation

| File                                                   | Purpose                                                   |
| ------------------------------------------------------ | --------------------------------------------------------- |
| [docs/architecture.md](docs/architecture.md)           | Layer boundaries, core interfaces, and error codes        |
| [docs/specification-2.0.md](docs/specification-2.0.md) | Standard archive format 7, including volume sets         |
| [docs/micro-format-1.2.md](docs/micro-format-1.2.md)   | Micro 1.2 and compatibility with Micro 1.1               |
| [docs/format.md](docs/format.md)                       | Archive formats and how to open older archives          |
| [docs/encryption.md](docs/encryption.md)               | Opt-in encrypted archives (format 8): use, limits, specification |
| [docs/algorithms.md](docs/algorithms.md)               | BoltLite, BoltLZ, and Fluff implementation details            |
| [docs/portability.md](docs/portability.md)             | Supported platforms, C89 constraints, and toolchain notes |
| [docs/frontends.md](docs/frontends.md)                 | Frontend responsibilities and platform integration guide  |
| [docs/BUILD.md](docs/BUILD.md)                         | Native build procedures and platform-specific caveats     |
| [docs/mini.md](docs/mini.md)                           | 16-bit mini variant architecture and capability limits    |

[docs/README.md](docs/README.md) is the documentation index.
[RELEASE-NOTES.md](RELEASE-NOTES.md) records what changed in each version.

## Repository Layout

```text
src/core/        Portable C89 core; optional Fluff C11/OpenMP
src/core/mini/   16-bit mini variant core
src/frontend/    One frontend per platform
docs/            Full documentation set
test/            Unit tests, integration tests, and fixtures
scripts/         Build, packaging, and release scripts
packaging/       Installer and package definitions
encodings/       Codepage conversion tables
magic/           file(1) magic definitions for .bolt archives
templates/       SDK and frontend templates
```

## Contributing

Bug reports, portability fixes, and new platform frontends are welcome. See
[CONTRIBUTING.md](CONTRIBUTING.md) for build and test steps, the non-negotiable
C89 rules for `src/core/`, and pull request expectations.

To report a security issue, see [SECURITY.md](SECURITY.md) — please do not open
a public issue for vulnerabilities.

## Credits

See [CONTRIBUTORS.md](CONTRIBUTORS.md) for the project author and attributions
for the third-party algorithms and libraries incorporated into BoltPack.

## License

BoltPack is licensed under the **BSD 2-Clause "Simplified" License** — see
[LICENSE.md](LICENSE.md).
