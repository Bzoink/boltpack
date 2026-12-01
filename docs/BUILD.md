# BoltPack Native Build Guide

BoltPack has native frontends for dozens of operating systems and CPU families.
This guide covers repository build targets and the source kits used when a
native toolchain is required.

## Quick Start

`build.sh` uses Bash and checks for GNU Make before dispatching a target.
Install the compiler or SDK required by the target you select. The
`scripts/create-packages.sh` packaging script also requires `tar` and `zip`.
When `iconv` is unavailable it keeps documentation in UTF-8. When `lha` is
unavailable it packages Amiga builds as ZIP.

### Linux build

From the full repository checkout, the default `make` target builds the Linux
CLI. Select a named target (for example `make arm64` or `make haiku`) for a
cross-build when its toolchain is installed.

```bash
tar xzf boltpack-source.tar.gz
cd boltpack
make
```

### OpenMP-Enabled Parallel Compression Builds

On Linux hosts with OpenMP available, these targets enable the optional
parallel compression paths. The `BOLTPACK_FAST_FLUFF` build switch controls
parallel Fluff and BoltLZ:

```bash
make modern
make arm64
make win32
make win64
make linux-gui                          # add ENABLE_ENCRYPTION=1 for encrypted archives (see docs/encryption.md)
make win32-fltk-gui                      # add ENABLE_ENCRYPTION=1 for encrypted archives (see docs/encryption.md)
make win64-fltk-gui
make haiku-gui
make macosx-gui                         # add ENABLE_ENCRYPTION=1 for encrypted archives (see docs/encryption.md); on a Mac use scripts/macos/build-native.sh
```

`make modern` builds the Linux x86-64 CLI with OpenMP enabled. `make arm64`
does the same for the dedicated Linux ARM64 CLI build. On supported Linux and
Windows CLI builds, BoltLZ and Fluff automatically use multiple workers
for sufficiently large workloads. `--single-thread` forces serial compression;
`boltpack help advanced` lists `-j N` for the worker count and `-g N` for Fluff
grouping.

`make win32` and `make win64` build the Windows CLI with the same OpenMP
support. Builds without OpenMP keep compression serial and omit threading
controls from advanced CLI help.

The Linux/Windows FLTK, macOS Cocoa, and Haiku GUI targets surface parallel
Fluff as a `Use Multi-threaded Fluff` toggle. Their OpenMP builds also provide
the parallel BoltLZ path where enabled by the frontend. The macOS GUI target
requires an osxcross or native macOS toolchain with OpenMP support, and
`make haiku-gui` still requires the Haiku cross SDK.

For the generic Makefile build, set `ENABLE_FAST_FLUFF=0` to omit the C11/
OpenMP encoder. This switch does not apply to target-specific recipes that
explicitly set their feature flags; check the target recipe when building
outside the generic Linux CLI target.

### Other platforms

Platform-specific targets and native build instructions are listed in
[`frontends.md`](frontends.md) and [`portability.md`](portability.md). No
`build/Makefile.*` files are shipped for Plan 9, z/OS, or OpenVMS.

### BoltPack Micro for 8-bit systems

`make micro-binaries` builds the creator (`BPMK`) and extractor (`BPMX`)
for all four platforms. Each build uses Python 3 and the compiler below.

| Target | Compiler | Outputs under `build/micro/` |
| --- | --- | --- |
| `make micro-c64` | cc65 | `c64/BPMK.prg`, `c64/BPMX.prg` |
| `make micro-cpm80` | SDCC and sdasz80 | `cpm80/BPMK.COM`, `cpm80/BPMX.COM` |
| `make micro-apple2` | cc65 | `apple2/BPMK.as`, `apple2/BPMX.as` |
| `make micro-atari800` | cc65 | `atari800/BPMK.xex`, `atari800/BPMX.xex` |

Import the AppleSingle `.as` files onto a ProDOS disk with a tool that
preserves the BIN file type and load address. Start the resulting binaries
with `BRUN BPMK` or `BRUN BPMX` from BASIC.SYSTEM. The Apple II build accepts
blocks up to 4 KiB. The other three builds accept up to 8 KiB.

See the [Micro frontend guide](frontends.md#micro-archives) for usage and
the [target profiles](target-compatibility-profiles.md#8-bit-micro-profiles)
for host-side archive creation.

### Cross-building for Windows ARM64, FreeBSD and NetBSD

Windows on ARM64: download an llvm-mingw release (the x86-64 Linux host build)
and run `PATH=<llvm-mingw>/bin:$PATH make win-arm64` or `LLVM_MINGW_ROOT=...
./build.sh win-arm64`. FreeBSD and NetBSD need a sysroot: extract `./lib`,
`./usr/lib`, `./usr/include` and `./usr/libdata` from FreeBSD's `base.txz`
(for example 14.5-RELEASE) or from NetBSD's `base.tar.xz` and `comp.tar.xz`,
then `make freebsd FREEBSD_SYSROOT=<dir>` or `make netbsd NETBSD_SYSROOT=<dir>`
(clang and `lld` are used). None of these results can be run on Linux.

### Other CPUs under qemu-user

Debian 13 packages cross compilers as `gcc-<arch>-linux-gnu` (`sudo apt install
gcc-powerpc64le-linux-gnu gcc-s390x-linux-gnu gcc-arm-linux-gnueabi
gcc-mips-linux-gnu gcc-mipsel-linux-gnu gcc-mips64-linux-gnuabi64
gcc-sparc64-linux-gnu gcc-m68k-linux-gnu gcc-alpha-linux-gnu
gcc-powerpc-linux-gnu gcc-hppa-linux-gnu gcc-sh4-linux-gnu gcc-mips64el-linux-gnuabi64
gcc-powerpc64-linux-gnu gcc-loongarch64-linux-gnu`) and `qemu-user` runs the
results, for example `QEMU_LD_PREFIX=/usr/s390x-linux-gnu qemu-s390x
build/linux-s390x/boltpack`. `make ppc64le` and `make s390x` build the CLI;
the unit tests compile with the same compilers (`test_fluff.c` includes
`fluff.c`, so do not link it twice). qemu-s390x 10.0 reports file times
without nanoseconds from `fstat`, so `boltpack c` there stops with "source
changed during archive creation"; build a copy of `src/frontend/linux/main.c`
without `BP_STAT_HAS_NSEC` to test creation, extraction needs nothing.

`make m68k` builds the C version for Linux on 68020 and later, and `make
m68k-optimized` the same program with the BoltLZ assembly in
`src/core/boltlz_m68k.S` and the CRC-32 assembly in `src/core/crc32_m68k.S`;
`make m68k-qemu-asm-test` compares the two under qemu-m68k, and `make
crc32-m68k-qemu-test` checks the CRC-32 routine alone for the 68000 and the
68020 variants. The release package ships the assembly build.

### Total Commander WCX Unicode runtime check

With the Win64 MinGW cross compiler and Wine installed, load the WCX DLL through
its exported API and verify supplementary-Unicode archive paths and entry names:

```bash
make WINE=/usr/lib/wine/wine64 win64-wcx-wine-test
```

The fixture checks `OpenArchiveW`, `ReadHeaderExW`, `ProcessFileW`,
`PackFilesW` creation and append, and `DeleteFilesW` against exact payload
bytes. It checks deletion on Linux-created and WCX-created archives. With a
non-UTF-8 Windows ANSI code page, it also verifies that the legacy ANSI header
API refuses an unrepresentable entry name. The fixture is not a Total
Commander host test.

The plugin with encrypted-archive support (see [encryption.md](encryption.md))
is built with `make ENABLE_ENCRYPTION=1 win64-wcx win32-wcx`; the plain build is
unchanged. `make win64-wcx-enc-test` builds a test variant of it (no password
window) and runs `test/check_wcx_enc_wine.py` under Wine against the Linux
program. It needs a Wine prefix that works (`WINEPREFIX=...` if the default one
does not), and it never ran in a real Total Commander.

### .NET GUI profile preflight check

The host-side .NET GUI profile test compiles the WinForms sources and invokes
the production Windows-name and create-preflight methods. On Debian, install
Mono and its WinForms assemblies with:

```bash
sudo apt install mono-mcs mono-runtime \
  libmono-system-windows-forms4.0-cil libmono-system-drawing4.0-cil
```

Then run `make win-gui-net-profile-host-test`. The test does not run the GUI;
the .NET Framework 4.8 project build and Windows WinForms runtime require a
Windows environment and remain separate qualification steps. If Mono is
installed outside `PATH`, pass its compiler and runtime using `MCS` and
`MONO` make variables.

### Recovery tool

`boltpack-recover` (damaged-archive recovery, see [recovery.md](recovery.md)) is
built separately and is not part of the default target:

```sh
make recover                  # build/recover/boltpack-recover
make win-recover              # Win32 and Win64 builds with MinGW
make recover-test             # recovery suite on Linux (builds the CLI if missing)
make recover-sidecar-test     # protect / check / repair
make win-recover-test         # the same suites for both Windows builds, under Wine
```

### Opt-in encryption

Encrypted archives (format 8, [encryption.md](encryption.md)) are built only on request and are not part of the default
target:

```sh
make ENABLE_ENCRYPTION=1      # build/linux/boltpack with --encrypt, keygen and password/key options
make FRONTEND=freebsd ENABLE_ENCRYPTION=1   # the same for a POSIX wrapper: freebsd netbsd openbsd solaris illumos hurd aix zos qnx (built and checked on a Linux host only)
make FRONTEND=hpux ENABLE_ENCRYPTION=1     # hpux irix nextstep sco tru64: the key-file-only build (ENC_S1=0, no C99 needed); make s2only-cli-test runs its checks on a Linux host
make ENABLE_ENCRYPTION=1 macosx             # the macOS CLI with OSXCross (never run here); make macosx-enc-host-test builds its POSIX parts on Linux and runs the CLI checks
make ENABLE_ENCRYPTION=1 win64-exe          # the Windows CLI with MinGW-w64 (win32-exe for 32 bit); needs Windows Vista or later, links bcrypt
make win64-enc-test                         # its CLI checks under Wine, with archives exchanged with the Linux CLI (win32-enc-test for 32 bit)
make crypto-test              # crypto layer, format 8 reader/writer, dispatcher and CLI checks
make enc-cli-test             # only the CLI checks: native, plain and AddressSanitizer builds
```

The independent Python checks need Python 3 with the `cryptography` package and OpenSSL 3.2 or later (for Argon2id); without
them `make crypto-test` says what it skipped and the comparison with the oracle does not run. Suite S1 includes Monocypher (`src/core/crypto/vendor/monocypher`), which is C99; the encrypting build therefore needs a
C99 compiler for those two files (`bp_s1.c`, `monocypher.c`) while the rest stays C89. Changing `ENABLE_ENCRYPTION`
rebuilds everything. `make crypto-dos-test` and `make crypto-hatari-test` run the S2 crypto layer on emulated 8086 and 68000
hardware and need DOSBox-X, Open Watcom or Hatari; they are not part of `crypto-test`.

### For Compile Packages

When a target is not part of the aggregate Linux-hosted build workflow, create
compile packages from the main tree:

```bash
bash scripts/create-source-kits.sh
```

You can also create one family at a time:

```bash
bash scripts/create-source-kits.sh macos
bash scripts/create-source-kits.sh classic-mac
bash scripts/create-source-kits.sh native-unix
bash scripts/create-source-kits.sh special-sdk
```

These packages are emitted directly under `dist/` with names like:

- `dist/boltpack-<version>-source-macosx-ppc.tar.gz`
- `dist/boltpack-<version>-source-macos9-ppc.tar.gz`
- `dist/boltpack-<version>-source-openbsd.tar.gz`

Each compile package includes the matching family helper plus the main
documentation files `docs/BUILD.md`, `docs/frontends.md`, and
`docs/portability.md`. There is no separate platform-specific README.
Depending on the family, the helper lives under `scripts/macos/`,
`scripts/native-unix/`, or `scripts/special-sdk/`. The Classic Mac OS 9 kit
ships with build notes only because the expected workflow is still a native
CodeWarrior project on the target Mac.

#### macOS compile packages

When the practical workflow is to carry source to a Mac and build there
natively, create the target-specific macOS kits from the main tree:

```bash
bash scripts/create-source-kits.sh macos
```

This creates:

- `dist/boltpack-<version>-source-macosx-ppc.tar.gz`
- `dist/boltpack-<version>-source-macosx-legacy-gui.tar.gz`
- `dist/boltpack-<version>-source-macosx-intel.tar.gz`
- `dist/boltpack-<version>-source-macosx-arm64.tar.gz`

Each source kit includes the shared helper `scripts/macos/build-native.sh`, a
root-level `build-notes.md`, and the main documentation files. There is no
separate macOS kit README. The pre-10.9 Cocoa app lives in the separate
`source-macosx-legacy-gui` kit. The modern 10.9+ Cocoa GUI sources remain in
`source-macosx-intel` and `source-macosx-arm64`.

Build on the Mac with:

```sh
sh scripts/macos/build-native.sh ppc
sh scripts/macos/build-native.sh legacy-ppc
sh scripts/macos/build-native.sh legacy-intel
sh scripts/macos/build-native.sh intel
sh scripts/macos/build-native.sh arm64
sh scripts/macos/build-native.sh all
sh scripts/macos/build-native.sh legacy-all
```

Target summary:

- `ppc`: PowerPC Mac OS X 10.4 or 10.5. Produces
  `build/macosx-ppc/boltpack`. CLI only; no Cocoa GUI sources are included in
  that kit.
- `legacy-ppc`: PowerPC Mac OS X 10.5. Produces
  `build/macosx-legacy-gui-ppc/BoltPack.app` from the legacy Cocoa frontend.
- `legacy-intel`: Intel Mac OS X 10.5 through 10.8. Produces
  `build/macosx-legacy-gui-intel/BoltPack.app`. The default build uses `i386`
  so one app can run across the full 10.5-10.8 Intel range.
- `intel`: Intel Mac OS X / macOS 10.9+. Produces
  `build/macosx-intel/boltpack` and `build/macosx-gui-intel/BoltPack.app`. Set
  `BUILD_GUI=0` to skip the modern GUI and build only the CLI.
- `arm64`: Apple Silicon macOS 11+. Produces
  `build/macosx-arm64/boltpack` and `build/macosx-gui-arm64/BoltPack.app`.
- `all`: Builds every target in sequence. This is mainly useful on newer Macs
  with a toolchain that supports the required `-arch` values.
- `legacy-all`: Builds both legacy GUI targets in sequence.

The modern Intel and Apple Silicon Cocoa GUI builds compile
`src/core/fluff_fast.c` with
`-DBOLTPACK_FAST_FLUFF -fopenmp`, so the `Use Multi-threaded Fluff` toggle is
available when the host toolchain provides OpenMP. The same OpenMP build also
enables parallel BoltLZ in frontends that set its worker policy.

Useful environment overrides:

- `CC` chooses the C compiler for CLI builds.
- `OBJC` chooses the Objective-C compiler for Cocoa GUI builds.
- `CFLAGS` adds extra CLI compiler flags.
- `GUI_CFLAGS` adds extra Cocoa GUI compiler flags.
- `LEGACY_GUI_CFLAGS` adds extra legacy Cocoa GUI compiler flags.
- `LEGACY_INTEL_ARCH` chooses the Intel arch for the legacy GUI build.
- `BUILD_GUI=0` skips the Cocoa GUI on Intel or ARM64 builds.

On older Macs, use the matching native target directly instead of `all`.

#### Classic Mac OS compile packages

The Retro68 68k application can be built from either the shared core or the
checked-in self-contained source kit. The synchronization target verifies the
copied core inventory and byte identity before building:

```bash
make macos9-core-sync-test
make macos9-68k
make macos9-68k-kit
make macos9-ppc-xcoff
```

`macos9-68k-kit` compiles from `src/frontend/macos9/68k/Source`. Each target
produces its own packaged MacBinary application and HFS disk image under its
build directory, alongside resource-fork artifacts. The final Rez step reads
the `.r` resource source directly; passing the intermediate raw `.rsrc` fork
omitted the GUI resources. A build check now verifies `APPL/BoPk` against
`kCreatorCode` and requires the GUI, code, and sizing resource types in the
MacBinary resource fork. This verifies package construction, not runtime
behavior on Mac OS 9. The local package audit is at
`build/macos-classic-qemu/resource-package-20261101/run.json`.
`macos9-ppc-xcoff` uses the Retro68 PowerPC compiler and Universal import
libraries to build `build/macos9-ppc/BoltPack.xcoff`. This checks frontend
compilation and linking only: Retro68 emits XCOFF, not a runnable Mac OS 9
application. Finder resource packaging and target runtime qualification remain
open.

Classic Mac OS 9 PowerPC now has a separate native source kit for CodeWarrior
builds inside the target environment:

```bash
bash scripts/create-source-kits.sh classic-mac
```

This creates:

- `dist/boltpack-<version>-source-macos9-ppc.tar.gz`

The package includes `src/core`, the PowerPC frontend
under `src/frontend/macos9/`, the matching Classic Mac resource source
`src/frontend/macos9/boltpack.r`, and a root-level `build-notes.md` with the
CodeWarrior project settings and library list.

Unpack it on Linux if convenient, then copy the extracted tree to a FAT
transfer image for Mac OS 9. Since the package contains plain source and Rez
files, it does not rely on HFS-specific metadata during transfer.

#### Native-Unix compile packages

OpenBSD, Solaris, IRIX, HP-UX, and AIX now use native compile packages instead
of participating in `./build.sh all`.

Create them with:

```bash
bash scripts/create-source-kits.sh native-unix
```

This creates:

- `dist/boltpack-<version>-source-openbsd.tar.gz`
- `dist/boltpack-<version>-source-solaris.tar.gz`
- `dist/boltpack-<version>-source-irix.tar.gz`
- `dist/boltpack-<version>-source-hpux.tar.gz`
- `dist/boltpack-<version>-source-aix.tar.gz`

Each package also includes a root-level `build-notes.md` with the matching
toolchain requirements and build command.

Build on the target host with:

```sh
sh scripts/native-unix/build-native.sh openbsd
sh scripts/native-unix/build-native.sh solaris
sh scripts/native-unix/build-native.sh irix
sh scripts/native-unix/build-native.sh hpux
sh scripts/native-unix/build-native.sh aix
```

Run each command on its matching operating system. The helper refuses to use
a host compiler to produce an executable labeled for another Unix system.

Useful environment overrides:

- `CC` chooses the C compiler.
- `CFLAGS` adds extra compiler flags.

The default flags are aimed at GCC/Clang-style compilers. On vendor compiler
setups, override both `CC` and `CFLAGS` explicitly.

#### Special-SDK compile packages

AmigaOS 4.x, MorphOS, AROS, RISC OS, Sinclair QL, and Sharp X68000 now use
compile packages instead of participating in `./build.sh all`.

Create them with:

```bash
bash scripts/create-source-kits.sh special-sdk
```

This creates:

- `dist/boltpack-<version>-source-amigaos4.tar.gz`
- `dist/boltpack-<version>-source-morphos.tar.gz`
- `dist/boltpack-<version>-source-aros.tar.gz`
- `dist/boltpack-<version>-source-riscos.tar.gz`
- `dist/boltpack-<version>-source-ql.tar.gz`
- `dist/boltpack-<version>-source-x68k.tar.gz`

Each package also includes a root-level `build-notes.md` with the matching
toolchain requirements and build command.

Build from the extracted kit with:

```sh
sh scripts/special-sdk/build-sdk.sh amigaos4
sh scripts/special-sdk/build-sdk.sh morphos
sh scripts/special-sdk/build-sdk.sh aros
sh scripts/special-sdk/build-sdk.sh riscos
sh scripts/special-sdk/build-sdk.sh ql
sh scripts/special-sdk/build-sdk.sh x68k
sh scripts/special-sdk/build-sdk.sh all
```

Useful environment overrides:

- `CC` chooses the compiler for the selected target.
- `CFLAGS` adds extra compiler flags for the selected target.

The helper follows the current project recipes instead of a simplified generic
front-end build. In particular:

- `amigaos4`, `morphos`, and `aros` kits also include `src/frontend/amiga/`
  because the wrapper `main.c` files include it directly.
- `ql` prefers `qcc` and falls back to `m68k-qdos-gcc` if that is how the SDK
  is exposed.
- `make ql-sqlux-interoperability-test` runs QDOS/Linux create and extraction
  transfers through sQLux, including mini-reader verification, nested output
  paths, explicit `-o`, and stage-name collision preservation. Set `QL_SQLUX`
  and `QL_ROM` when the emulator or Minerva ROM is outside the default ignored
  `build/ql-sdk/` paths.
- `riscos` outputs `build/riscos/boltpack,ff8` and `x68k` outputs
  `build/x68k/boltpack.x`, matching the existing platform conventions.

---

## Detailed Platform Guide

### POSIX Frontends

The root Makefile does not detect the host OS. Select the frontend explicitly with `FRONTEND` and set its output directory:

#### OpenBSD (x86_64)

**Prerequisites:**

- Clang or GCC (built-in, no installation needed)

**Build:**

```bash
cd boltpack
make FRONTEND=openbsd BUILDDIR=build/openbsd TARGET=build/openbsd/boltpack
./build/openbsd/boltpack --help
```

**Install manually:**

```bash
sudo install -m 755 build/openbsd/boltpack /usr/local/bin/boltpack
```

---

#### Solaris / Illumos (x86_64, SPARC)

**Prerequisites:**

- GCC (install via pkgutil or IPS)

```bash
pkgutil -i gcc        # or: pkg install developer/gcc
```

**Build:**

```bash
cd boltpack
make FRONTEND=solaris BUILDDIR=build/solaris TARGET=build/solaris/boltpack
./build/solaris/boltpack --help
```

**For SPARC Solaris:** set `CC` to the SPARC cross-compiler explicitly; the build does not detect the host architecture.

---

#### IRIX (MIPS)

**Prerequisites:**

- GCC cross-compiler for MIPS (mips-sgi-irix6.5)

```bash
# On IRIX natively, or cross from Linux:
# sudo apt install gcc-mips-sgi-irix6
```

**Build:**

```bash
cd boltpack
make FRONTEND=irix BUILDDIR=build/irix TARGET=build/irix/boltpack
./build/irix/boltpack --help
```

---

#### HP-UX (PA-RISC / IA64)

**Prerequisites:**

- GCC (install from HP Porting Centre)

```bash
# Or from AIX ports if available
```

**Build:**

```bash
cd boltpack
make FRONTEND=hpux BUILDDIR=build/hpux TARGET=build/hpux/boltpack
./build/hpux/boltpack --help
```

---

#### AIX (PowerPC)

**Prerequisites:**

- GCC (from AIX Toolbox for Open Source)

```bash
rpm -i gcc-*.rpm
```

**Build:**

```bash
cd boltpack
make FRONTEND=aix BUILDDIR=build/aix TARGET=build/aix/boltpack
./build/aix/boltpack --help
```

---

#### Tru64 UNIX (OSF/1) (Alpha)

**Prerequisites:**

- GCC ports (if available on your system)

**Build:**

```bash
cd boltpack
make FRONTEND=tru64 BUILDDIR=build/tru64 TARGET=build/tru64/boltpack
./build/tru64/boltpack --help
```

---

#### SCO OpenServer / UnixWare (x86)

**Prerequisites:**

- GCC or native cc

**Build:**

```bash
cd boltpack
make FRONTEND=sco BUILDDIR=build/sco TARGET=build/sco/boltpack
./build/sco/boltpack --help
```

---

#### NeXTSTEP / OPENSTEP (68k / x86 / PPC / SPARC)

**Prerequisites:**

- GCC (old ports may be available; NeXT dev tools if not)

**Build:**

```bash
cd boltpack
make FRONTEND=nextstep BUILDDIR=build/nextstep TARGET=build/nextstep/boltpack
./build/nextstep/boltpack --help
```

---

#### QNX Neutrino (x86 / x86_64 / ARM)

**Prerequisites:**

- qcc (Watcom) or GCC ports

**Build:**

```bash
cd boltpack
make FRONTEND=qnx BUILDDIR=build/qnx TARGET=build/qnx/boltpack
./build/qnx/boltpack --help
```

---

#### GNU Hurd (x86 / x86_64)

**Prerequisites:**

- GCC with Hurd support (i386-gnu or x86_64-gnu)

**Build:**

```bash
cd boltpack
make FRONTEND=hurd BUILDDIR=build/hurd TARGET=build/hurd/boltpack
./build/hurd/boltpack --help
```

---

### 16-bit mini frontends

The DOS16, Win16, and OS/2 1.x mini frontends use Open Watcom 2.0. Set
`WATCOM_ROOT` and `WATCOM_BIN` in the Makefile to match the local install, then
build the targets:

```bash
make dos16
make win16
make os2-16
```

These targets and `make cpm86` also build [BPMICRO](mini.md#micro-archives)
alongside the standard Mini executable.

The `-optimized` builds use 8086 assembly for BoltLite, the default mini
codec, and produce the same BoltLite bitstream as the C builds. Release
packages for DOS, Windows 3.x and OS/2 1.x ship them as `bpmini.exe`, with the
C build in a `C_BUILD` folder; `scripts/create-packages.sh` needs both builds.
The same applies to the 68k builds (`atari-optimized`, `amiga-optimized`,
`macos9-68k-optimized`, `ql-optimized`, `x68k-optimized`) and `riscos-optimized`.

| Build command | Executable |
| --- | --- |
| `make dos16-optimized` | `build/dos16-optimized/bpmini.exe` |
| `make os2-16-optimized` | `build/os2-16-optimized/bpmini.exe` |
| `make win16-optimized` | `build/win16-optimized/bpmini.exe` |
| `make cpm86-optimized` | `build/cpm86-optimized/BPMINI.CMD` |

`make dos16-boltlite-asm-test dos16-boltlite-far-test` compares the C and
assembly codecs in DOSBox-X with an emulated 8086. The compact-model test
exercises the decoder entry point used by DOS16 and OS/2 1.x. The
large-model test exercises the far-call entry point used by Win16.

The CP/M-86 targets require the compact-model runtime from the CP/M-86 Open
Watcom fork. Set `CPM86_WATCOM_ROOT` to the toolchain directory (default
`/opt/watcom-cpm86`; it must hold `binl64/`, `h/` and `lib286/cpm86/`). `make
cpm86` builds the C version.
Use `make ENABLE_ENCRYPTION=1 cpm86` for opt-in Ascon support. That build
uses `cstartlm.obj` and `clibl.lib` and writes to `build/cpm86-enc/`.

To build the toolchain on a Linux host, follow the fork's CI workflow
(`.github/workflows/docker-cpm86.yml`): with `OWTOOLS=GCC OWDOCBUILD=0
OWDISTRBUILD=0 OWDOSBOX=dosbox`, run `. ./cmnvars.sh; sh build.sh rel`, then
build the CP/M-86 C library for each model with
`contrib/ravn/watcom-cpm86-libc/build-lib.sh` (`MODEL=s m c l`, as in the
workflow) and copy `lib286/cpm86/*.lib` and `cstart*.obj` to `rel/lib286/cpm86/`;
`rel/` is then the toolchain directory. It needs about 3.5 GB and about 30
minutes on 12 threads. Use commit `5b981ca4dc` (2026-09-08): the fork's master
after its 2026-11-19 upstream merge did not build the linker and its CI failed.
Build `emu2-cpm86` with `make` and pass it as `CPM86_EMULATOR`. [CP/M-86 Open Watcom fork](https://github.com/ravn/open-watcom-v2-ccpm86)

`make cpm86-boltlite-asm-test` compares CP/M-86 archive creation and extraction
under emu2-cpm86 and checks interoperability with the Linux CLI. Set
`CPM86_EMULATOR` if `emu2` is off `PATH`. The test uses the host `script`
command to give emu2 a terminal. [emu2-cpm86](https://github.com/johnsonjh/emu2-cpm86)

`make mini-all` builds all three and the C89 mini compatibility fixture.
These are cross-build commands; Windows 3.x and OS/2 1.x runtime validation
requires their respective guest environments.

---

### Platforms without a root Makefile target

Plan 9 and OpenVMS frontends are present, but the root `Makefile` does not
build them. The Plan 9 manual `6c`/`6l` command is documented under the Plan 9
frontend in `frontends.md` and was built and run on 9front amd64 under QEMU
TCG. Plan 9 extraction requires `-o` naming a new directory; the frontend
creates a private root and writes validated paths relative to it. The host-shim
suite exercises this behavior, but the historical guest run cannot be repeated
here and native extraction remains unqualified. Other CPU targets also remain
unqualified. The z/OS manual build command is also documented there, but it
has not been target-built or runtime-qualified. The build commands in this
guide apply only to targets defined by the root `Makefile`.
- Build on real z/OS host or Hercules emulator
- Binary will not be portable to non-mainframe systems

---

#### OpenVMS (VAX / Alpha / Itanium / x86_64)

**Compiler:** DEC C or VSI C  
**Build Tool:** MMS (OpenVMS Make variant)

**Build on OpenVMS:**

```plaintext
$ MMS /DESCRIP=build:Makefile.openvms

or manually:
$ CC /STANDARD=RELAXED_ANSI /OPTIMIZE=LEVEL=2 src:core:archiver.c
$ CC /STANDARD=RELAXED_ANSI /OPTIMIZE=LEVEL=2 src:core:fluff.c
$ ...
$ LINK archiver.obj, fluff.obj, ... /EXE=boltpack.exe
```

**Notes:**

- OpenVMS uses different file naming conventions: `[DIR.SUBDIR]FILE.EXT`
- Use `/SWITCHES` instead of `-flags`
- Linker command quite different (LINK instead of ld)
- MMS syntax differs from Unix make
- Binary will be OpenVMS-specific

---

## Troubleshooting

### Common Issues

#### "cc: command not found"

- Your system doesn't have a C compiler installed
- Check the Prerequisites section for your OS
- Install GCC or Clang as recommended

#### "Can't find src/core/\*.c"

- Make sure you extracted the source tarball completely
- Check: `ls -la src/core/` should show at least 5+ .c files

#### Compilation errors about ANSI compliance

- Most likely: wrong flags for your compiler
- Try: `CC=gcc make` or `CC=clang make`
- Check the target-specific compiler flags in the root `Makefile`

#### "No such file or directory: src/frontend/PLATFORM/main.c"

- The frontend for your OS may not exist
- Fall back to a generic frontend (if available)
- Or create a simple main.c based on an existing one

#### Linker errors (undefined references)

- Missing system libraries
- On Solaris: add `-lsocket -lnsl` (already in Makefile.solaris)
- On AIX: may need additional AIX-specific libraries
- See `LDFLAGS` in the appropriate Makefile

### Platform-Specific Notes

**OpenBSD:** Uses strict pledge(2) security; some operations may need audit

**Solaris:** May need `/usr/ccs/bin` in PATH for `make` and `ar`

**IRIX:** Some GCC versions have issues with MIPS; try native `cc` if available

**AIX:** Very picky about symbol visibility; may need `#pragma` in frontend code

**z/OS:** Filename encoding and compiler execution mode are unqualified; see
the z/OS frontend notes in `frontends.md` before relying on filename
interoperability.

**OpenVMS:** File naming and linker syntax completely different; expert knowledge needed

---

## Building a Distribution Package

After successful compilation:

```bash
# Copy binary and docs
mkdir -p dist/
cp build/PLATFORM/boltpack dist/
cp docs/README.md dist/
cp docs/format.md dist/

# Create archive
tar czf boltpack-PLATFORM.tar.gz dist/
```

---

## Quick Platform Reference

| Build request | Command | Result |
| ------------- | ------- | ------ |
| Default host build | `make` | Builds the default Linux CLI target |
| Cross-build | `make <target>` | Builds a named target listed by `make help`; requires its toolchain |

---

## Customization

To override compiler or flags:

```bash
# Use a specific compiler
CC=gcc-9 make

# Add extra flags
CFLAGS="-ansi -pedantic -Wall -Wextra -O3" make

# Build with a selected compiler
CC=clang make
```

---

## Adding a New Platform

To add support for a new platform:

1. Add a target to the root `Makefile` and adjust `CC`, `CFLAGS`, and `LDFLAGS`
3. Create `src/frontend/PLATFORM/main.c` (copy from similar OS, adapt I/O)
4. Add the target to `make help`
5. Document the platform in this file (`docs/BUILD.md`)

---

## For More Help

- Check `docs/portability.md` for detailed info on supported platforms
- Check `docs/architecture.md` for build system overview
- Check `src/frontend/PLATFORM/main.c` to understand platform-specific code
- Run `make help` for summary of all build targets
