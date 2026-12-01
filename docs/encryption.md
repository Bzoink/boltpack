# Encrypted archives (archive format 8)

> **Wire format frozen. Encryption is opt-in. Independent security review is pending.**
> Version `0x0008` covers both S1 and S2. Incompatible wire changes require a
> new format version. The [format 8 regression fixtures](#10-test-vectors-and-the-hand-checked-fixture)
> pin the existing byte layout.
>
> Encryption is built only with `make ENABLE_ENCRYPTION=1` and only the
> **Linux command-line program**, the POSIX command lines that wrap it (FreeBSD, NetBSD, OpenBSD, Solaris, illumos,
> Hurd, AIX, z/OS, QNX; HP-UX, IRIX, NeXTSTEP, SCO and Tru64 with key files only), the **macOS command line**, the **Windows command line** (32 and 64 bit), the **Total Commander plugin**, the **Linux FLTK GUI**, the **Windows FLTK GUI**, the **macOS Cocoa GUI** and, with key files only, the **Amiga** and **Atari command lines and GUIs** read and write
> encrypted archives. None of the others has been run on its own system: the POSIX ones and the macOS one are tested on a
> Linux host, the Windows ones and the Total Commander plugin under Wine (see A.2); the Linux GUI is the one tested natively, with its dialogs driven under Xvfb, and the Windows GUI's worker code runs under Wine while its dialogs have never been shown. The macOS GUI and the way it is built on a Mac have **never been compiled on a Mac**. The Amiga and Atari command lines and GUIs have run in emulators (FS-UAE with Kickstart 2.04, Hatari with TOS 1.62), the GUIs with their dialogs driven; they have not run on real hardware. The 32-bit DOS and OS/2 command lines and the Mini builds support the Ascon key-file
> suite. The Linux and Windows recovery tools support both suites. See A.2 for platform details.
>
> The design combines XChaCha20-Poly1305, Argon2id, BLAKE2b and Ascon-AEAD128.
> Suite S2 also uses the designers' published Ascon-Prf, which is outside
> NIST SP 800-232 (section 2). The project has AI-assisted reviews and an
> independent byte-level implementation for compatibility tests.
> Until a qualified cryptographer reviews the design, use additional
> protection for sensitive data. Keep the original files until you have
> restored a test archive.

This document has two parts. **Part A** is for people who use encrypted archives: what they protect, what they do not,
and how to use them. **Part B** is the format specification (format 8), written so that an independent
implementation can be made from it; its section numbers (1 to 10) are the ones cited in the source code.

# Part A: using encrypted archives

## A.1 What you get

- Everything in an entry is sealed with authenticated encryption: names, types, times, sizes, the data itself and
  the table of entries. Any change to an encrypted archive that is not made with the secret is detected when it is
  read (`BP_ERR_CORRUPT`, or `BP_ERR_PASSWORD` for the key header).
- Compression still works (BoltLite, BoltLZ and Fluff), volume sets work, and `add` works.
- Unencrypted archives are unchanged: they stay format 7, and programs that cannot read format 8 keep working with them.

## A.2 Building

```sh
make ENABLE_ENCRYPTION=1                 # the Linux CLI, build/linux/boltpack
make FRONTEND=freebsd ENABLE_ENCRYPTION=1   # a POSIX wrapper of it: freebsd netbsd openbsd solaris illumos hurd aix zos qnx
make ENABLE_ENCRYPTION=1 macosx          # the macOS command line (OSXCross, or natively with MACOSX_CC=cc): build/macosx/boltpack
make ENABLE_ENCRYPTION=1 win64-exe       # the Windows command line (MinGW-w64): build/win64/boltpack.exe; win32-exe for 32 bit
make crypto-test                         # the crypto layer, the format 8 reader and writer, the CLI (needs Python 3)
```

Suite S1 uses Monocypher (C99), so the encrypting build needs a C99 compiler; the default build is unchanged and stays
C89. The POSIX command lines that are thin wrappers around the Linux program take the same switch, with a C99 compiler. They
are tested **on a Linux host only**: each wrapper is built there (with its own operating-system macros) and the CLI checks of A.8 run
against it, and the non-Linux random source (`/dev/urandom`) has a small host test. None of them has been built or run on its own
operating system, and they use `/dev/urandom` instead of `getrandom`/`getentropy`. The wrappers for old compilers (HP-UX, IRIX, NeXTSTEP,
SCO, Tru64, which cannot build suite S1) build the **key-file-only** variant by default (`ENC_S1=0`, written `make FRONTEND=hpux
ENABLE_ENCRYPTION=1`): only suite S2 (Ascon, strict C89), so key files work, with every codec, volume sets and `add`, but a
password, `--cipher xchacha` and a password archive are refused with a message that says so (a build with `ENC_S1=1` and a C99
compiler has both suites; Haiku, with its own `main.c`, has neither yet). `make s2only-cli-test` builds one of them on a Linux host,
runs 54 checks and exchanges archives with the full Linux program in both directions; none of them has been built with the real
compiler or run on the real system. These systems may have no `/dev/urandom` (older HP-UX, IRIX, Tru64, NeXTSTEP): then writing an
encrypted archive, or `keygen`, fails closed with "no random source" and the hint to use `--entropy-file`, and reading, `test` and
`extract` still work. With `--entropy-file FILE` (32 or more random bytes, from dice, a hardware generator, or another machine's
`/dev/urandom`) the program seeds its generator from the file and writes normally; see A.7 item 3 for what that does and does not give
you. The "no device" case was simulated on the Linux host with a build whose device path does not exist; no real system without the
device was used.

**macOS.** The macOS command line (`make ENABLE_ENCRYPTION=1 macosx`, macOS 11 or later) has the same options, prompts and exit
statuses as the Linux one. It has been **built and tested on a Linux host only**: `make macosx-enc-host-test` compiles its `main.c`
with the POSIX parts and the encryption (no Apple frameworks, no extended attributes) and runs all 161 CLI checks against it, and
compiles the Apple-only branches once more as a syntax check. The cross build for macOS itself (OSXCross) was never run, nothing ran
on a Mac, the password prompt on a Mac terminal is untested, and the random source is `/dev/urandom` (no `getentropy` branch was
written, as for the BSDs). Archives made on a Mac carry the same metadata entries (permissions, Finder information, resource forks) as
plain archives, so the entry count is higher than the number of files.

**Windows.** The Windows command line is built with MinGW-w64 and needs Windows Vista or later (the random source is the system
random number generator through CNG, `BCryptGenRandom`). `make win64-enc-test` and `make win32-enc-test` run the CLI checks of A.8
against the executable under **Wine**, through a wrapper script, and also exchange archives with the Linux program in both
directions (a key file, a password with non-ASCII letters and a Fluff archive, created by each and read by the other). They have
**never been run on real Windows**, and what they skip is not tested at all: the password prompt on a real console
(`ReadConsoleW` with echo off, the console mode restored on Ctrl+C: under Wine the input is a pipe, not a console), `--password-fd`
and `--key-fd` with a descriptor other than standard input (`--key-fd 0` with a redirected file is tested), and the file
permissions of `keygen`, and the removal of the staging file when `add` or `delete` is interrupted with Ctrl+C (the staging file is
opened so that it may be deleted while open, which Wine does not check as real Windows does). Details that differ from Linux: a password typed at the console is read as UTF-16 and converted to UTF-8,
so it is the same password whatever the console's code page; key and password files are read in binary mode and their paths may
contain any letters; `--password-env` reads the UTF-16 environment; `keygen` does not set a file mode (there is none), so the key
file has the permissions its folder gives it, which on Windows is often every user of the machine: put it in a folder only you can
read. The Windows program does not archive Unix symlinks, and it stores its own metadata entries beside each file, as for plain
archives. The vendored code and its licences are listed in A.9. The independent Python checks need the `cryptography` package
(ChaCha20-Poly1305) and OpenSSL 3.2 or later (`openssl kdf ARGON2ID`); without them `make crypto-test` says what it skipped.

**Total Commander plugin.** `make ENABLE_ENCRYPTION=1 win64-wcx win32-wcx` builds the plugin (`boltpack.wcx64`, `boltpack.wcx`) with format 8 support; the plain build is unchanged and opens only format 7. The plugin has a **Configure** button (it exports `ConfigurePacker` and reports `PK_CAPS_OPTIONS`) that opens its options: the compression method, a level (0 = the codec's default; BoltLZ: 1 is fast, 2 to 9 balanced; Fluff: 1 to 9) and, in an encrypting build, whether *Encrypt* uses a **password** (asked for in a dialog of the plugin, twice for a new archive; strength fast, standard or strong, that is Argon2id with 19, 64 or 256 MiB) or a **key file** (named in the options; *New key...* writes a random one and never replaces an existing file). The settings are in `HKEY_CURRENT_USER\Software\BoltPack` (`CompressionMethod`, `CompressionLevel`, `EncryptKind`, `KdfProfile`, `KeyFile`), as before, and never contain a password. With `PK_CAPS_ENCRYPT` Total Commander's Pack dialog offers *Encrypt*; the flag (`PK_PACK_ENCRYPT`) makes a new archive encrypted, and its password is always typed (twice) in the plugin's dialog, never taken from Total Commander's store. An existing encrypted archive is appended to whatever the flag says, the password it was made with is the one asked for, and an existing plain archive is never encrypted by adding to it (refused). Opening an encrypted archive asks for the password (a key archive uses the key file of the options, without asking); a password Total Commander has stored for the archive is tried first, through its password-store callback (`PkSetCryptCallback`), without a window; the plugin never saves a password. A cancelled dialog is `E_EABORTED`, a wrong password after three more tries `E_BAD_DATA`, and `DeleteFiles` on an encrypted archive `E_NOT_SUPPORTED` (the archive is untouched). The password is treated as the command line treats a typed one, so an archive made in Total Commander opens on the command line with the same password and the other way round. Extracting one file reads and checks the whole archive, as for plain archives, so unpacking many files from a big encrypted archive is slow; the key derivation runs once each time Total Commander opens the archive (it opens it to list it and again to extract from it, and the keys are forgotten when it is closed, so a password is asked for, or taken from Total Commander's store, and derived each time; a cache across opens is left out on purpose). **Never run in a real Total Commander**: `make win64-wcx-enc-test` runs a test build of the plugin under Wine with a stand-in host (`test/wcx_enc_wine.c`) which supplies the password-store callback and, in place of the password window, a password from the environment (the test build has no window; Wine in this project's test environment cannot create one), 39 checks, in 64 and 32 bit (`make win32-wcx-enc-test` too), with archives exchanged with the Linux CLI in both directions, a non-ASCII password, a wrong or cancelled password, append, refused delete, key files, and the method and level settings. The two dialogs (options, password) have therefore **never been shown, even under Wine**; `make win64-wcx-dialog-test` only checks that their templates are well formed and that no control lies outside the dialog or on another, and these points follow the plugin SDK as far as it could be checked (the constants `PK_CAPS_OPTIONS` 16, `PK_CAPS_ENCRYPT` 512, `PK_PACK_ENCRYPT` 4 and the `PK_CRYPT_*` modes 1 to 6) or from memory (the exported names `PkSetCryptCallback` and `PkSetCryptCallbackW`, the signature `ConfigurePacker(HWND, HINSTANCE)`, and the moment Total Commander calls them): a real Total Commander may behave otherwise. The 32-bit `.wcx` may fail to allocate memory for the *strong* password setting.

**Linux FLTK GUI.** `make ENABLE_ENCRYPTION=1 linux-gui` builds `build/linux-gui-enc/boltpack-gui` with format 8 support (the plain GUI is unchanged). *Opening* an encrypted archive (also by drag and drop or on the command line) asks for the password in a dialog (a wrong one is asked again, up to four times) or, for a key archive, uses the key file named last or asks for one with a file chooser; Information, Validate, Extract All and Extract Selected then work as for any archive. The secret is kept only while that archive is open and wiped when it is closed or another is opened (a failed or cancelled attempt to open another archive, or a cancelled Create, leaves the archive on screen and its secret as they were). The *Create* dialog has an **Encryption (review pending)** section: tick *Encrypt the archive*, choose *Password* (strength fast, standard or strong: Argon2id with 19, 64 or 256 MiB) or *Key file* (a path, *Browse*, or *New...*, which writes a random key and never replaces a file), and after the files and the destination are chosen the password is typed twice in a dialog; it is not stored and nothing about it goes in the settings file (only the kind, the strength and the key file's path are remembered, and whether to encrypt is asked each time). Encrypting turns the compatibility profile off (an encrypted archive has none); Stored, BoltLite, BoltLZ and Fluff all work, with the largest blocks the cipher suite allows. The progress bar moves per file, not per byte, while an encrypted archive is written, so *Cancel* takes effect between files (a single large file cannot be stopped half way), and a multi-threaded Fluff is not used. The archive just made is opened without asking again. The password is treated as the command line treats a typed one, so archives open in both directions with the same password. Not available: adding to or deleting from an encrypted archive (the GUI has neither command), volume sets, and receiving an encrypted archive over the network (the receive window runs on its own thread, has no secret and never uses the open archive's, so it refuses to extract one). The typed password passes through FLTK's input widget, which may keep a copy (its undo buffer) that the program cannot wipe, and through the X server; the program overwrites the widget text in place before the window closes. Tested natively: `make linux-gui-enc-test` runs the GUI's own worker code (create, list, validate, extract) with a preset secret against the command line, in both directions, with a non-ASCII password, key files, wrong secrets and all four codecs, and then drives the real dialogs with `xdotool` under Xvfb (Create with Encrypt ticked and a typed password; opening with a wrong then a right password, then Extract All; opening a second archive and cancelling its password dialog), 49 checks, which also compare what the Information dialog reads with the command line's `info`.

**Windows FLTK GUI.** `make ENABLE_ENCRYPTION=1 win64-fltk-gui` and `win32-fltk-gui` build `build/win64-fltk-gui-enc/boltpack-gui.exe` and `build/win32-fltk-gui-enc/boltpack-gui.exe` (the random bytes come from CNG; the plain GUIs are unchanged). It behaves as the Linux FLTK GUI above: the password dialog and key file on opening (including from the Explorer shell actions that open or extract an archive), the Encryption section of the Create dialog, the secret kept only for the archive on screen, no add or delete, no volume sets, no encrypted archive over the network, per-file progress and Cancel between files while writing. The two GUIs share one source file, `src/frontend/gui_common/gui_enc.h`; the key file *New...* is written with `CreateFileW` (it inherits the permissions of its folder, as `keygen` does on Windows). The shell *Create* actions (the Explorer menu entries that make an archive without a dialog) never encrypt. **Tested only under Wine, and only the code behind the windows:** `make win64-fltk-gui-enc-test` runs the GUI's own create, list, validate, extract and information code, and the network refusal, in a console program (`test/win_gui_enc_fixture.cpp`) against the Linux command line, in both directions, 41 checks, the same as the headless part of the Linux GUI's. **No window of the Windows GUI has been shown**: Wine in this project's test environment cannot create windows, so the password dialog, the Create dialog's Encryption section and the key file choosers are untested; their code and layout are those of the Linux GUI, whose dialogs were driven under Xvfb. `The 32-bit GUI was compiled; the checks ran on the 64-bit one.

**macOS Cocoa GUI (modern, macOS 10.9 or later).** Written without a Mac and **never compiled or run on one**: what was checked here is described below, so that a first build on a Mac can be read against it. Build it on a Mac from the source kit (`source-macosx-arm64` or `source-macosx-intel`, or a checkout) with `ENABLE_ENCRYPTION=1 sh scripts/macos/build-native.sh arm64` (or `intel`); the results are `build/macosx-arm64-enc/boltpack` (the command line, built the same way, which also reads and writes encrypted archives) and `build/macosx-gui-arm64-enc/BoltPack.app` (`-intel-enc` for Intel). Without `ENABLE_ENCRYPTION=1` nothing changes, and the legacy 10.5 GUI and PowerPC have no encryption. With OSXCross, `make ENABLE_ENCRYPTION=1 macosx-gui` is the same. In the app: *opening* an encrypted archive (the Open command, drag and drop, double click) asks for its password in a dialog (a wrong one is asked again, up to four times), or for a key archive uses the key file used last and otherwise asks for one; Validate, Extract and Information then work as usual. The Create dialog (*Compression Settings*) has an *Encrypt the archive (review pending)* check box and a pop-up: password with the Argon2id strength fast, standard or strong, or key file; after the destination is chosen the password is typed twice (never stored; only the choice and the key file's path are remembered in the app's preferences), or for a key file the dialog offers *Choose Key File...* or *Make New Key File...* (a new key is never written over an existing file). Interchange Profile 1 is not available for an encrypted archive; Stored, BoltLite, boltlz and Fluff are. The progress bar moves per file, and Cancel works between files, while an encrypted archive is written. No add or delete (the GUI has neither), no volume sets. The typed password passes through Cocoa's text field and `NSString`, which the program cannot wipe; the secret of the open archive is wiped when it is closed or another is opened or the program ends (a cancelled or failed Create leaves it alone). **What was checked without a Mac:** the plain-C half (`src/frontend/macosx_gui/gui_enc_mac.h`: the secret, the readers and the writer) is built and run on Linux against the command line in both directions, 39 checks, plus a self-test that the open archive's secret survives a cancelled Create (`make macosx-gui-enc-core-test`); the command line built by the kit's own script (on Linux with a stand-in compiler, `-arch` and `-framework` dropped) passes the 181 CLI checks, and the kit test (`test/check_macos_source_kits.py`) checks that a kit builds it from the kit alone; the new Objective-C (the dialogs and their wiring in `main.m`) was only syntax- and name-checked with clang against a hand-written stand-in for the few Cocoa classes it uses, which says nothing about the real SDK's signatures or about how the dialogs look and behave. **What to try on a Mac:** that the build runs; that opening an encrypted archive made by the command line asks for the password, accepts it (also with accented letters), refuses a wrong one and then lists, validates and extracts; that the Create dialog's new controls are all visible and not cut off; that an archive made in the app opens on the command line with the same password (`boltpack list --password-file FILE archive`, the file holding the password and a line ending) and the other way round; that a key file archive works both ways; and that Cancel and a wrong password leave the window usable.

**Amiga and Atari GUIs (68000; key files only).** `make ENABLE_ENCRYPTION=1 amiga-gui` and `atari-gui` build `build/amiga-enc/boltpack-gui` and `build/atari-enc/boltpack.prg` (the plain GUIs are unchanged). These machines get the key-file suite only (Ascon-AEAD128): a password needs Argon2id and 64 MiB of memory, so an archive made with a password is refused with a message ("made with a password: this program reads key-file archives only"). The key is a file made elsewhere (`boltpack keygen`) and copied over; the 68k programs cannot make one. *Opening* an encrypted archive asks for its key file in a file requester (the one used last is tried first; up to four tries; Cancel gives up); Validate, Extract and Information then work as usual. The Compression menu has an *Encrypt (key file)* item (Amiga: Right-Amiga K; Atari: Ctrl-K), exclusive with Interchange Profile 1, and the status line says "encrypted"; *Create* then asks for the key file first and, because these machines have **no source of random numbers**, for a file of at least 32 random bytes made elsewhere (for example `dd if=/dev/urandom bs=64 count=1 of=RANDOM.BIN`), imported once as `--entropy-file` is on the command line; a file with fewer than 20 different values in its first 64 bytes is refused. Use each such file once. A Create that is cancelled or fails never touches the key of the archive that is open on screen (the writer has a key slot of its own). The Disks menu passes its volume sink to the same writer, so a set of disks is written and read encrypted; **that was tested only on the host**, through the shared volume code (`make retro-gui-enc-core-test`, a set written by the tool and verified by the Linux program and the other way round, a missing volume refused), not through the GUIs' menus and not in the emulators. The progress shows no byte movement while an encrypted archive is written. **What ran, in emulators only:** the plain-C half (`src/frontend/common/gui_enc_retro.h`) on emulated 68000s, `make atari-gui-enc-core-test` and `make amiga-gui-enc-core-test` (26 checks each: a Linux key archive listed, read, verified and extracted; a wrong key and a password archive refused; no archive without random bytes; archives made after the entropy file, in all four codecs, verified and extracted by the Linux program; read back on the 68000), the same code on the host without S1 and without an OS random source (`make retro-gui-enc-core-test`: 20 checks, the key-slot self-test, 9 volume-set checks), and the GUIs themselves driven in the emulators, `make atari-gui-enc-test` (Hatari, `hconsole` key presses: open with the key file requester, extract, a Create that stops early leaves the open archive's key alone, make an encrypted archive that the Linux program verifies, 8 checks) and `make amiga-gui-enc-test` (FS-UAE under Xvfb with `xdotool`: a wrong key file refused then the right one, extract, make an encrypted archive that the Linux program verifies, 6 checks). These are emulator runs, not real Amigas or Ataris, and the timing is the emulators'. One thing seen in FS-UAE and not explained: Right-Amiga N (the shortcut of Create New...) opens nothing, in the plain GUI as well; the test opens that menu with the pointer. It may be a key-mapping artifact of the emulator; worth trying on WinUAE or a real machine.

**Amiga and Atari command lines (68000; key files only).** `make ENABLE_ENCRYPTION=1 amiga-cli` and `atari-cli` build `build/amiga-enc/boltpack` and `build/atari-enc/boltpack.tos`; the plain builds are unchanged. They share `src/frontend/common/enc_cli.h` with the Linux program, in a key-file-only variant (C89): `--key-file FILE`, `--entropy-file FILE`, `--allow-plaintext`, `create --encrypt` (`c --encrypt` on these programs), `add` and `list`, `test`, `info`, `extract` on encrypted archives and volume sets, with the same exit statuses (3: the archive needs a key or the key is wrong; 4: a key was given for an archive that is not encrypted; on the Amiga the shell sees them as return codes below WARN). Not there: passwords, `--key-fd`, `--cipher xchacha`, `--kdf-profile`, and `keygen` (these machines have no 256-bit random source: make the key with `boltpack keygen` elsewhere and copy it over). `create` and `add` need `--entropy-file` with at least 32 random bytes (use each file once), or they stop with a message and leave nothing behind. Blocks are 32 KiB; `-b` above that is refused with encryption, and `-F` without `-b` works. `delete` is not supported on encrypted archives, as everywhere. **What ran, in emulators only:** `make atari-cli-enc-test` (Hatari, 64 checks) and `make amiga-cli-enc-test` (FS-UAE, 54 checks; the Amiga shell cannot redirect stderr, so the messages are checked on the Atari only): a Linux key archive and an encrypted volume set listed, tested, extracted; no key and a wrong key (3); a password archive refused; a plain archive with a key (4, and read with `--allow-plaintext`); archives made by the 68000 in BoltLZ, Fluff, stored and as a volume set, verified and extracted by the Linux program; `add`, checked the same way; the refusals leave no file and no staging file behind and do not change the archives they point at. The existing volume-set tests of both command lines pass on the plain and the encrypting builds. These are emulator runs, not real machines. The AmigaOS 4, AROS and MorphOS builds include the Amiga source but have no encryption build.

**32-bit DOS and OS/2 command lines (key files only).** Build DOS with `make ENABLE_ENCRYPTION=1 dos-djgpp`
(`build/dos-djgpp-enc/boltpack.exe`) and OS/2 with `make ENABLE_ENCRYPTION=1 os2-watcom`
(`build/os2-watcom-enc/boltpack.exe`). The `os2` target also accepts the switch with `os2-gcc`
(`build/os2-enc/boltpack.exe`). Use `c --encrypt --key-file FILE --entropy-file RANDOM.BIN` to create
an Ascon-AEAD128 archive or volume set. Use `--key-file` with `l`, `i`, `t` and `x`, and supply a
fresh `--entropy-file` for each create or single-volume add. Make the key and the files of random
bytes on another system. Blocks can be up to 32 KiB. The key and plaintext-refusal exit statuses
are 3 and 4, respectively. Passwords and `keygen` are unavailable in these builds.

The DOS CLI was tested under DOSBox-X with `make dos-djgpp-enc-test CWSDPMI=/path/to/CWSDPMI.EXE`.
The suite exchanges archives and volume sets with Linux, checks raw key and entropy files, and
verifies that refused writes preserve their targets. The OS/2 CLI was cross-built with Open Watcom.
OS/2 runtime testing and the `os2-gcc` build are pending.

**BoltPack Mini.** `make ENABLE_ENCRYPTION=1 linuxmini dos16 win16 os2-16 cpm86`
enables format 8 in the Mini command lines. Each target puts its executable in
its `-enc` build directory. The CP/M-86 target needs the large-model runtime
from its Open Watcom fork. These builds use Ascon-AEAD128 (S2) with 16-bit
limbs. They identify XChaCha20-Poly1305 archives (S1) and report an unsupported
cipher, whether the archive was made with a password or a key file.

Mini uses `--key-file` for `l`, `i`, `t` and `x`. Create takes `--encrypt`,
`--key-file` and a fresh `--entropy-file` containing at least 32 random bytes.
Use 64 hex digits for a key transported on a record-padded CP/M filesystem.
Volume sets follow the existing Mini frontend capabilities. Mini uses its
existing codecs and memory limits and can list an encrypted archive with a
compression method it cannot decode. Format 8 needs enough memory to retain
the authenticated table. See [BoltPack Mini](mini.md) for build and usage details.

**BoltPack Recover.** Build with `make ENABLE_ENCRYPTION=1 recover` on Linux
or `make ENABLE_ENCRYPTION=1 win-recover` for both MinGW Windows builds.
`analyze` can report frame CRCs and lost ranges without a secret. With the
archive secret it can report and extract entries, and rebuild verified
entries under fresh encryption. `protect`, `check` and `repair` work over the
stored volume bytes and need no secret. See [Recovering Damaged Archives](recovery.md)
for the guarantees, limits and tests.

## A.3 Quick start

With a **key file** (no password to remember; protect the file as you would protect the data):

```sh
boltpack keygen backup.key                               # 64 hex digits, mode 0600
boltpack create --encrypt --key-file backup.key backup.bolt documents/
boltpack list    --key-file backup.key backup.bolt
boltpack extract --key-file backup.key backup.bolt
```

With a **password** (asked for twice on a terminal when you create the archive, once when you open it):

```sh
boltpack create --encrypt backup.bolt documents/
boltpack extract backup.bolt                             # asks for the password
```

For scripts, give the secret by file, descriptor or environment variable. **A password or key is never accepted on the
command line**, because other users of the machine can read the command line:

```sh
boltpack create --encrypt --password-file pw.txt backup.bolt documents/
boltpack extract --key-fd 3 backup.bolt 3< backup.key
```

## A.4 Options

| Option | Meaning |
| --- | --- |
| `keygen FILE` | Make a new random 256-bit key: 64 hex digits and a line feed, mode 0600 (on Windows there is no mode: the file has its folder's permissions). It refuses to replace an existing file unless `--force` is given |
| `--password-file FILE` | Read the password from FILE; one trailing line ending (CR LF or LF) is removed, nothing else |
| `--password-fd N` / `--password-env NAME` | Read the password from descriptor N or from an environment variable (an environment can be read by other processes of the same user; prefer a file or descriptor) |
| `--key-file FILE` / `--key-fd N` | Use the key in FILE or on descriptor N: 32 raw bytes, or 64 hex digits followed by optional spaces and a line ending |
| `--allow-plaintext` | With a secret given, also read an archive that is **not** encrypted (see A.5) |
| `--entropy-file FILE` | Seed the random generator with the bytes in FILE (32 or more; up to 64 KiB are read), for `keygen`, `create --encrypt` and `add` on a system with no random-number device. It is refused if it has fewer than 32 bytes or its first bytes show fewer than 20 different values. Use a **fresh file for every key and every archive** (A.7 item 3) |
| `create --encrypt` | Make an encrypted archive. With a password: Argon2id and XChaCha20-Poly1305 (profile E1). With a key: Ascon-AEAD128 (profile E2) |
| `--cipher ascon\|xchacha` | With a key, choose the suite (default `ascon`; `xchacha` allows blocks up to 16 MiB) |
| `--kdf-profile fast\|E1\|strong` | Argon2id cost for a password: `fast` 19 MiB, 2 passes; `E1` (default) 64 MiB, 3 passes; `strong` 256 MiB, 4 passes. One lane |
| `-b`, `--store`, `--boltlite`, `--boltlz`, `--fluff` (`-F`) | As for plain archives. Default block 32 KiB with a key and Ascon, 64 KiB otherwise; Ascon blocks are at most 32 KiB; the default codec is BoltLZ even where plain archives default to Fluff (name `--fluff` to use it). Fluff keeps its 256 KiB history across the blocks of an entry, as in plain archives, so it compresses data repeated across blocks much better than BoltLZ, which compresses every block alone |
| `-v SIZE`, `--volume-size SIZE` | Make a volume set, as for plain archives |

With no secret option given, an encrypted archive asks for the password on the terminal (three tries, no echo). A key
archive without `--key-file` or `--key-fd` fails with exit status 3.

**Exit status.** 3: the archive needs a secret and none or a wrong one was given. 4: a secret was given for an
archive that is not encrypted. 1: any other failure. 0: success.

## A.5 Reading, adding, deleting

- `list`, `info`, `test` and `extract` work as for plain archives. `list` and `info` read only the authenticated
  table; they do not show that every volume is present or intact, but `test` and `extract` open every frame.
- `extract` writes an entry's data while it reads it, and the entry is only known to be genuine when its last checks
  pass (section 8). Data written before a failing check is provisional: the program reports the failure, and entries
  already verified stay, as with plain archives. Run `test` first if you need to know the whole set is intact.
- **A secret given for a plain archive is refused (exit 4)** unless you add `--allow-plaintext`. This is deliberate:
  if someone replaced your encrypted backup with an unencrypted archive, a restore job that gave a password would
  otherwise succeed and look as if it had decrypted something.
- `add` works on encrypted archives of a single volume. It needs the secret, verifies the whole archive first,
  keeps the key header, set ID and salt, and raises the archive's *revision* by one. Whatever fails leaves the
  original untouched (the program works on a copy). Adding a name the archive already has is refused. `--target-profile` and
  the interchange profile are refused. A set may be appended to at most 4,096 times; after that, and at the other key-use limits of section 9.1,
  the program refuses with a "key budget" message and the files must be archived again into a new archive (new
  salt, new nonces).
- **`delete` is not supported** for encrypted archives and fails without changing the archive. To remove files,
  extract, and create a new archive with the files you want to keep.
- Changing the password or key also means creating a new archive.
- Volume sets (`-v`): every volume carries the same key header; `add` to a volume set is refused, as for plain archives. **Creating a
  set under the name of an existing one replaces its volumes one at a time** (as for plain archives): if the program fails part way,
  the folder can hold some new and some old volumes. Create a set in an empty folder or under a new name when the old one matters.
  A directory entry of an archive is created when its entry is reached, before the later checks of the set have passed, so a set that
  fails late can leave an empty directory behind; files are not published before they verify.
- `create` makes an encrypted archive only with `--encrypt`: a password or key option without it is refused (a plain archive is never
  made quietly when a secret was given). `delete` with a password or key on a plain archive is refused (exit status 4) like the
  reading commands, unless `--allow-plaintext` is given.

## A.6 What an attacker sees

The attacker is assumed to hold copies of some or all of the files, to be able to modify, reorder, replace, truncate
or replay them, and to be able to guess passwords offline at the cost of the key derivation. The attacker does not
see your machine's memory, the keyboard, or the key file.

| Item | An encrypted archive shows |
| --- | --- |
| Content of every entry, names, entry types, modes, timestamps, platform codes, checksums | hidden |
| **Number of entries** | **visible** (the number of frames, and the end record) |
| **Length of every name** | **visible** (to the byte) |
| **Whether an entry has data**, **its compressed size**, and the sizes of its blocks | **visible**: this reveals compressibility and fingerprints known files |
| Number and size of volumes, the set ID, the program version and the operating system and CPU that wrote it | visible, in the volume headers |
| That it is BoltPack, that it is encrypted, the cipher suite, the Argon2id cost and the salt | visible; needed to open it |
| Whether two archives contain the same content | hidden when the system's random source works. See the entropy limit below |

An attacker who changes anything under the encryption, swaps, drops or reorders frames, entries or whole volumes, or
mixes volumes of different sets, is detected when the archive is read. An attacker can still delete or corrupt
whole volumes (availability), and can do the following, which **no offline file format can detect**:

- **Roll a whole set back** to an older complete, valid version of itself, or build a valid archive from one copy's
  base and another copy's appended tail. This is why a set that has been copied and then appended to independently in
  two places has used its keys twice over and **must be archived again into a new archive**: the program cannot see it.

## A.7 Limits and cautions

1. **Not reviewed.** See the status box. For the Ascon suite the keys, verifier and nonces come from the Ascon designers'
   own pseudo-random function (Ascon-Prf, section 2), which is not part of the NIST standard, and the way it is used
   here (an input encoding, the master key, the hedged nonce, the pool) has not been checked by a cryptographer. The
   function itself matches the designers' reference code and all 1,025 of its published test vectors, and the designers'
   data limit (2^64 blocks per key) is far above anything this format reaches (section 2); what has not been
   done is a human review of the use. The AI-assisted analyses of the earlier key-prefixed construction found no attack below 2^128
   work, but they concern a design this format no longer uses. Profile E1 (password, XChaCha20-Poly1305, BLAKE2b,
   Argon2id) uses BLAKE2b's standard keyed mode for its subkeys and nonces; its entropy pool uses the Ascon-Prf hash
   described for S2, and a flaw there would weaken salts and nonce hedging, not expose keys. The Ascon suite gives
   128-bit security even with a 256-bit key file.
2. **A key file next to the archive protects nothing.** The key is the whole secret. A password gives you protection that depends on
   its strength: a short or common password is guessed offline at the Argon2id cost per try (about 0.12 s per try
   at the default profile and 0.68 s at `strong`, measured once on the development machine). Profile E2 has **no** key
   stretching, because a key file is random; do not use a typed word as a key.
3. **Randomness.** Every salt, set ID and nonce comes from the operating system's random source (`getrandom`
   on Linux, `BCryptGenRandom` on Windows), mixed into a pool. The program refuses to write when the source fails. Where a build has no good random
   source, imported random bytes can stand in; an archive made with a repeating source seals equal content to equal
   bytes, which tells an attacker that two copies at the same position are equal and lets them test guesses about
   a chosen content. The Linux CLI uses the system source and does not have this limit; the POSIX wrappers use `/dev/urandom`, which is the system source on those systems too but has not been run there.
   **`--entropy-file` is the weak case.** On a system with no random device the generator is seeded from the file you give, and
   everything depends on that file: the program cannot check that it is random (it only rejects a file that is too short or
   plainly not random), and the same file always seeds the same generator. So every key and every archive needs its own fresh file
   of truly random bytes, never one reused, copied around or kept; the process number and the time are mixed in so that two runs
   with one file do not give the same key, but that adds no strength. A key made from a file with less randomness than you
   believe is only that strong, and an archive made twice from one file has repeated salts and nonces. Credit is 8 bits per byte up
   to 256, for at most eight different files per run.
4. **Non-ASCII passwords.** A password is converted to UTF-8 and normalised with a *pinned subset of Unicode NFC*
   (section 5.1a): printable ASCII, Latin, Greek and Cyrillic letters and the combining marks are normalised; other
   characters are used as typed. For text outside that set two spellings that Unicode considers equal give different
   bytes, so such a password may not open the archive on another system. **An archive that must open anywhere should use
   an ASCII password or a key file.** A password is at most 1,024 bytes.
5. **Compress-then-encrypt.** Compression ratios of attacker-influenced data can leak information about secret data
   compressed in the same block stream. BoltPack does not mix the two in any defined way, but you should not put
   attacker-supplied files and secrets in one archive if that matters to you.
6. **Not key-committing.** Neither cipher is key-committing: the format does not prove that no second key opens an
   archive, and the key header verifier is key confirmation, not such a proof.
7. **Reading counts.** The standard limits the data processed per key. The format counts what is *written*
   (about 2^14 complete reads stay below the standard's limit with the 2^40-byte write limit of S2) and cannot count
   how often an archive is read.
8. **Memory and side channels.** The program wipes its working copies of keys where it can, but does not lock memory pages or prevent
   them from being swapped, and passwords handled by the terminal or the shell are outside its control. The Ascon suite's
   keyed hash lacks the side-channel and state-recovery robustness of Ascon-128 (its designers say so); no protection against
   such attacks is claimed.
9. **Hostile key headers.** A key header is untrusted input before the password is checked. The program refuses an
   Argon2id cost above 256 MiB, 8 passes or 4 lanes before any allocation; a header just under these limits still
   costs one key derivation (about 0.7 s and 256 MiB) before the program can tell the password is wrong.
10. **Other programs.** The `ENABLE_ENCRYPTION=1` builds in A.2 read format 8. Frontends without support include the
    native Win32 and .NET GUIs, Haiku CLI and GUI, and the AmigaOS 4, AROS and MorphOS builds.
    The archive code has run on emulated big-endian
    68000 systems under Hatari (Atari, TOS 1.62) and FS-UAE (Amiga, Kickstart 2.04).
    DOS16 and CP/M-86 Mini also exercised the archive code on emulated 8086 processors.
    The S2 crypto layer has run on an emulated 8086 under DOSBox-X (both limb widths) and on an emulated 68000
    and 68030 (big-endian) under Hatari, where the golden key derivations, sealed frames, commitments and entropy pool,
    all computed with Ascon-Prf, pass. The 1,025 Ascon-Prf vectors themselves were run on 32-bit hosts, including builds
    with 16-bit limbs, not in those emulators. Speeds there are emulator figures, not measurements of real hardware.
11. **The archive must not change while it is read.** The reader opens a set's table twice (once to check it against the
    authenticated end record, once to parse it; the second pass must find the tags the first one committed to) and the dispatcher
    between format 7 and format 8 reads the header before the reading begins. A file that is modified while it is read, or a
    medium that gives different bytes on a second read, is outside what the program promises: copy the archive somewhere stable first.

## A.8 What has been tested

From a clean tree, `make crypto-test` runs, among others:

- The cryptographic layer against published known-answer files: the NIST/LWC vectors for Ascon-AEAD128 (1,089 records),
  Ascon-XOF128 (129) and the designers' Ascon-Prf (1,025), the XChaCha20-Poly1305 vector of draft-irtf-cfrg-xchacha-03, the RFC 7693 BLAKE2b
  and RFC 9106 Argon2id vectors, and a differential test of the C89 Ascon port against the upstream reference on random inputs.
- An independent Python implementation of the whole format (`test/bp8_bytes.py`, `test/bp8_crypto.py`), written from
  Part B alone, that writes and reads twelve golden archive sets (the nine smaller ones are stored in
  `test/reference/encryption/archives`; the C writer reproduces every one byte for byte with a fixed entropy source) and 80 tamper and hostile-writer cases, each with the status
  Part B names. The C reader gives the same statuses and entries.
- The C reader, writer, appender, dispatcher, password rules and the CLI, natively, under AddressSanitizer and UBSan,
  with `-m32`, with the S2-only build, with 16-bit-word variants of Ascon, in strict C89 and with an Open Watcom compile.
  `check_enc_cli.py` runs 181 checks on the real program (all secret routes, a typed password on a pseudo-terminal, wrong and
  missing secrets, damaged archives, `add`, volume sets). The same checks (180 under Wine, minus the six that need a Unix terminal,
  descriptors or file modes, which the run lists) pass against the 32-bit and 64-bit Windows executables under Wine, with
  archives created by each program read by the other.
  The plugin has its own checks (`make win64-wcx-enc-test`, `make win32-wcx-enc-test`: 39 each, plus a check of the plain plugin's capabilities and that the release plugin has no test hook; `make win64-wcx-dialog-test`).
  `test/fuzz_enc_volumes.py` (run by hand, under AddressSanitizer) mutates multi-volume sets with valid volume headers; 3,000 iterations
  (9,000 runs of `list`, `test` and `extract`) gave no crash, hang or sanitizer report.

These checks show that the code agrees with this document and with an independent implementation of it. They do not show
that the design is secure.

## A.9 Third-party code

| Code | Use | Licence |
| --- | --- | --- |
| Monocypher 4.0.3 (`src/core/crypto/vendor/monocypher`) | XChaCha20-Poly1305, BLAKE2b, Argon2id (suite S1) | BSD-2-Clause or CC0-1.0, at your choice |
| ascon-c (`src/core/crypto/vendor/ascon-c`, commit 446347f) | the reference the C89 Ascon port is tested against (AEAD and the designers' Ascon-Prf, `ref_prf/`) and the Ascon-Prf known answers; the library itself uses `bp_ascon_c89.c` | CC0-1.0 |

Details and hashes: `src/core/crypto/VENDORED.md`.

# Part B: format 8 specification

Conventions: all integers are little-endian. **CRC-32 is the zlib / IEEE 802.3 CRC-32** (polynomial 0xEDB88320, reflected, initial value and final XOR 0xFFFFFFFF; `crc32("123456789") = CBF43926`), stored as a u32 like any other integer. `‖` is concatenation. `u8`, `u16`, `u32`, `u64` are unsigned. "MUST", "SHOULD" and "MAY" are used as in
specification-2.0.md. Section references like "§2.4" are to [`specification-2.0.md`](specification-2.0.md) (format 7); references like "section 4.3" are to this part. Older comments in the source and the tests call this document "the draft".

## 1. Overview

Format 8 is format 7 with sealed structures. The volume and stream model is
unchanged: volumes 0 … n−1, a header, a body of whole structures, a trailer,
the placement rule (§2.1), set IDs, volume naming (§2.5), the volume trailer
(§2.4) and the end record location rule (§5.2). A format 8 archive differs in
these ways:

1. The volume header has `format_version` `0x0008` (variant 0, version 8, see "Format versions and variants" below); `flags` stay 0 as in format 7 (version 8 itself says "encrypted"; a flag bit would be redundant).
2. The body of every volume starts with a **key header** (section 3).
3. Entry headers, blocks, entry trailers and the file table are **frames**
   (section 4): authenticated-encrypted, with a small plaintext envelope.
4. The end structure carries an authentication tag, an archive revision and a hash of the table (section 7); the table records commit to the frames of their entries (section 6).

Unencrypted archives remain format 7 and are unchanged. A reader that does not
implement format 8 reports `BP_ERR_VERSION` (§10.2), which every shipped
format 7 reader already does.

**Format versions and variants.** `format_version` is a 16-bit value that
readers compare as a whole. Its low byte is the version number within a
variant and its high byte names the variant. High byte `00` is the standard
variant, which holds format 7 (`0x0007`) and this format (`0x0008`). Other
high-byte values are reserved for variants that other documents define; high
byte `01` is reserved for a compact variant for small 8-bit machines
("Micro", `0x0101` and later), whose layout is not defined here. This part
fixes only what a format 8 reader does:

- It accepts `format_version` `0x0008` and no other value.
- Any other value, including every nonzero high byte, is `BP_ERR_VERSION`.
  A format 8 reader MUST NOT read a variant's volume header or body as
  format 8, and a format 8 writer MUST write a zero high byte.
- Variant values use their own numbering. Incompatible changes to either
  suite's wire layout or cryptographic interpretation require a new
  standard format version.

A reader that dispatches on the version (the `archive_any` layer) therefore sends
`0x0008` to the format 8 reader, and everything it does not know to the
format 7 reader, which reports `BP_ERR_VERSION`.

## 2. Suites and profiles

| | Suite S1 | Suite S2 |
| --- | --- | --- |
| `aead` id | 1 | 2 |
| AEAD | XChaCha20-Poly1305 (draft-irtf-cfrg-xchacha-03; RFC 8439 construction) | Ascon-AEAD128 (NIST SP 800-232) |
| Key / nonce / tag | 32 / 24 / 16 bytes | 16 / 16 / 16 bytes |
| Hash `Hu(data, n)` (unkeyed) | BLAKE2b, digest size n | Ascon-XOF128 over `data`, n bytes, for every n (Hash256 is never used, so there is no n = 32 special case) |
| Keyed hash `Hk(key32, label, data, n)` | BLAKE2b with key `key32`, digest size n, over `label ‖ 00 ‖ data` | Ascon-Prf (the designers' PRF, not in SP 800-232) keyed with `key32[0..16)` over `len(label) u8 ‖ label ‖ n u32 ‖ key32[16..32) ‖ data`, n bytes (1 to 64) |

Defined (`kdf`, `aead`) pairs, and no others:

| `kdf` | `aead` | Name | Secret |
| --- | --- | --- | --- |
| 1 (Argon2id) | 1 | **Profile E1** | Password |
| 0 (none) | 2 | **Profile E2** | 32-byte key (key file or 64 hex characters) |
| 0 (none) | 1 | Key file with S1 | 32-byte key |

A reader that does not recognise or does not implement the pair returns
`BP_ERR_UNSUPPORTED_CIPHER` before reading anything else from the archive.
**Every format 8 reader MUST implement S2 with `kdf` 0.** S1 and Argon2id are
optional: a build without S1 refuses every S1 archive with `BP_ERR_UNSUPPORTED_CIPHER`, and a 16-bit build has no S1 and no Argon2id.

**The keyed hash of S2.** SP 800-232 has no MAC, PRF or KDF. For `Hk` S2 uses the Ascon designers' own pseudo-random function, **Ascon-Prf** ([ascon-c](https://github.com/ascon/ascon-c), `crypto_auth/asconprfv13`, pinned to commit 446347f): a 16-byte key, input absorbed 32 bytes per permutation, output squeezed 16 bytes per permutation, 12-round permutation throughout. It is published and analysed by its designers (Dobraunig, Eichlseder, Mendel and Schläffer, ePrint 2021/1574, published at CT-RSA 2024 as "Ascon MAC, PRF, and Short-Input PRF") but is **not standardised**: the repository itself lists it as not standardized yet, and NIST has said it is considering a MAC and a PRF of its own, which may differ. Then

```text
Hk(key32, label, data, n) = Ascon-Prf( key   = key32[0, 16),
                                       input = len(label) u8 ‖ label ‖ n u32 ‖ key32[16, 32) ‖ data,
                                       n bytes )                                         1 <= n <= 64
```

- **One 32-byte key width for both suites.** The first half of the key keys the PRF and the second half is part of its input, so neither half is ignored. The design claims 128-bit security, which is also the width of the Ascon AEAD key: a 256-bit key file gives S2 no more than 128-bit security **claimed**. (S1 uses all 256 bits through BLAKE2b.)
- **The input encoding is unambiguous**: the label length comes first, `n` and the key half have fixed widths, and only `data` is open-ended. `n` is part of the input, so outputs of different lengths are unrelated (the PRF alone would make a short output a prefix of a longer one). The label separates the uses (`bp8/master`, `bp8/seal`, `bp8/nonce-key`, `bp8/hedge`, `bp8/verify`, and `bp8/pool/add`, `bp8/pool/out` for the pool); it is 1 to 64 bytes and, for both suites, contains no 00 byte (S1 hashes `label ‖ 00 ‖ data`, where a 00 inside the label would blur the boundary; the library rejects it for both suites).
- **Outputs are at most 64 bytes** because the reference implementation and its known answers stop there. Nothing beyond what the designers' test vectors cover is used.
- **S1** is unchanged: BLAKE2b's standardised keyed mode (RFC 7693) over `label ‖ 00 ‖ data`, digest size n. `Hu` (unkeyed) is used only for hashes over public values (the `commit` and `table_hash` over frame tags).

*What has been checked, and what has not.* The C code and an independent Python implementation each reproduce all 1,025 known answers of the designers' reference implementation (`test/reference/encryption/LWC_PRF_KAT_128_512.txt`), and the C code agrees with the designers' reference `prf.c` on random keys, inputs, chunked absorbs and split squeezes in all three word-width builds. That shows the **function** is the designers' function. The designers' security claim (section 4.3 of the paper, quoted): Ascon-PRF is "designed to help provide 128-bit security against key recovery, and min(128,t)-bit security against distinguishers and guessing T for a random key and newly queried M, all obeying the data limit of 2^64 per key", where the paper counts the message blocks processed and the blocks output together, a total of 2^64 blocks per key. The paper names, as uses of a PRF, stream ciphers and instantiating SIV (a synthetic IV, which is what the hedged nonce is); it names key derivation from a master key as a use of its *short-input* variant, Ascon-PRFshort, which this format does not use, so deriving keys with Ascon-Prf is this design's own application. It also says that Ascon-PRF, unlike Ascon-128, has no keyed initialisation and finalisation and therefore lacks robustness against side-channel and state-recovery adversaries, and recommends limiting the number of failed tag verifications per key where a MAC is used. **Comparison with this format:** the most data any one S2 key sees is the `k_nonce` of a set, which hashes every sealed plaintext (at most 2^40 bytes, 2^35 blocks, by the budget of section 9.1) and about four more blocks of header per frame (at most 2^24 frames): less than 2^36 blocks, against the limit of 2^64 per key. The key file's secret, used once per archive to derive the master key, sees a few blocks per archive, and each pool state is used once. The limit is not binding and the budget of section 9.1 needs no change. The designers' paper states its claim for one random key. The many-key case is covered by Mennink's analysis of the Ascon-PRF mode ("Understanding the Duplex and Its Security", IACR ToSC 2023(2), ePrint 2022/1340, section 8.3, Corollary 1), which bounds the advantage of a distinguisher that makes N evaluations of the public permutation, against μ independent keys, and queries of total length σ blocks, in the ideal-permutation model, by terms in N, σ and μ whose key-related part is μN/2^128 + μ²/2^129 (with a small multicollision factor, at most 5 for these parameters, in the term 2ν(N+1)/2^c). For the actual parameters it concludes security "as long as N ≪ 2^128/μ" and σ ≪ 2^64, and stresses that this holds when the permutation is assumed to have no weakness. For this format that means: with μ keys in play (about three per archive: master, nonce key and, for a key file, the secret itself once) the cost of finding any one of them from public outputs is about 2^128/μ permutation evaluations, for example about 2^88 for a million million (2^40) keys. This is a proof for the mode, by a recognised cryptographer, and is stronger than the estimate that was made for the key-prefixed CXOF this format first used; it is still a proof in the ideal-permutation model, and it does not cover this format's input encoding or the way the outputs are used. Failed verifications cannot be limited: the stored verifier lets anyone test a key offline, which is why a password archive depends on the Argon2id cost and a key file on its 128-bit randomness. The remaining parts that no specialist has reviewed are the input encoding above, the use of the PRF for the master key, the nonce and the verifier, and the pool built on it. Two rules are part of the format: **the output length and the label are fixed by each use and never taken from untrusted input** (a verifier compares a tag of one fixed length; `n` = 0 is not a valid use and the library refuses it), and a **public output of `Hk` is a pseudorandom-function observation**: the stored verifier and nonces let anyone test a candidate key, so "the master is pseudorandom given its verifier" is not a claim of this format; the claim is that recovering a high-entropy master from them is infeasible (a 16-byte verifier is passed by about 2^128 wrong candidates, so a hit proves nothing without more known outputs). **A review by a qualified cryptographer is pending.**

## 3. Key header (52 bytes)

The first structure of every volume body, at volume offset 32. Identical in
every volume of a set.

| Offset | Size | Field | Meaning |
| --- | --- | --- | --- |
| 0 | 4 | `magic` | `42 4B 45 59` ("BKEY") |
| 4 | 1 | `key_version` | 1 |
| 5 | 1 | `kdf` | 0 none, 1 Argon2id |
| 6 | 1 | `aead` | 1 or 2 |
| 7 | 1 | `slot_count` | MUST be 1 (reserved for key slots) |
| 8 | 4 | `m_cost_kib` | Argon2id memory in KiB; MUST be 0 when `kdf` is 0 |
| 12 | 2 | `t_cost` | Argon2id passes; MUST be 0 when `kdf` is 0 |
| 14 | 1 | `lanes` | Argon2id lanes; MUST be 0 when `kdf` is 0 |
| 15 | 1 | `norm_version` | Secret normalisation: MUST be 1 when `kdf` is 1 (the password is normalised with the pinned NFC table of section 5.1a) and 0 when `kdf` is 0 (key bytes); other values are refused |
| 16 | 16 | `salt` | unique per set (section 9.2) |
| 32 | 16 | `verifier` | see 5.3 |
| 48 | 4 | `header_crc` | CRC-32 of bytes [0, 48) (damage detection only) |

Validation, before any other work: magic, `header_crc`, `key_version`, `slot_count`,
`norm_version`, the defined pair, and for Argon2id the limits of section 8. Statuses, in this order: a wrong magic or `header_crc` is `BP_ERR_CORRUPT`; a `key_version` other than 1 is `BP_ERR_VERSION`; a `slot_count` other than 1 is `BP_ERR_CORRUPT`; an undefined (`kdf`, `aead`) pair is `BP_ERR_UNSUPPORTED_CIPHER`; a `kdf` 0 header with a nonzero cost or `norm_version` field, and a `kdf` 1 header with `norm_version` other than 1, a zero `lanes` or `t_cost`, or `m_cost_kib` below 8 × `lanes` are `BP_ERR_CORRUPT` (no conforming writer produces them); an Argon2id cost above the reader's limits is `BP_ERR_UNSUPPORTED_CIPHER`.
A volume body is the key header plus at least one other structure: a frame, or in the
last volume the end structure alone (the §2.1 rule that a body is never empty applies
to structures after the key header). A writer therefore need not reserve a frame
for the last volume. The first structure of the stream is at
(volume 0, offset 84); the "first record
at (0, 32)" rule of §5.1 becomes (0, 84), and every body's first frame begins at
offset 84.

## 4. Frames

```text
offset  size     field
0       1        kind    1 entry header, 2 block, 3 entry trailer, 4 table chunk
1       1        fflags  bit 0: last block of its entry (kind 2 only); others 0
2       2        zero    MUST be 0 (a reader rejects nonzero before decrypting; they are also in the AAD)
4       4        len     = nl + plaintext_length + 16   (nl = nonce length)
8       nl       nonce
8+nl    len-nl-16  ciphertext
...     16       tag
...     4        fcrc    CRC-32 of every byte of the frame before fcrc
```

Frame size is `8 + len + 4`. Overhead per frame: 52 bytes (S1), 44 (S2). A frame is
one structure for the placement rule (§2.1). `fcrc` covers the envelope, nonce,
ciphertext and tag; it detects damage and lets tools that have no key delimit and
check frames. It is **not** an authenticity check and a reader never treats it
as one.

### 4.1 Plaintext of each kind

| kind | Plaintext |
| --- | --- |
| 1 entry header | `name_len` u16, `name`, `original_size` u64, `method` u8, `block_size` u32, `entry_type` u8, `platform` u8, `mtime` u64, `flags` u16 (the same meanings and constraints as §2.3.1; there is no `header_size`, `checksum_type` or `header_crc`) |
| 2 block | `block_orig_size` u32, `block_comp_size` u32, then `block_comp_size` bytes of block data (raw when the two sizes are equal, §2.3.2); there is no `block_crc` |
| 3 entry trailer | `compressed_size` u64 (sum of the **frame sizes** of the entry's blocks), `block_count` u32, `payload_crc` u32 (CRC-32 of the plaintext payload, as in format 7, so the decode path is still cross-checked). There is no separate keyed payload hash: the per-block tags, the AAD indices and the sealed trailer already authenticate the payload |
| 4 table chunk | whole table records (section 6), at most 1 MiB of plaintext; chunk 0 starts with the 16-byte table header |

The envelope length of a kind 1 frame reveals the length of the entry name (it is
`nonce length + 27 + name_len + 16` (nonce, plaintext, one tag), readable without the key), and a kind 2 frame
exists only for an entry with data, so an entry that has blocks is not a directory. Both are
accepted leakage (Part A, A.6).

The §2.3.2 block rules (full blocks, end-of-volume blocks, raw blocks, size
limits) apply unchanged. Size limits per kind, and the tighter limits of suite S2,
are in section 8.1.

### 4.2 Associated data

```text
AAD = "bp8/aad\0" ‖ aead u8 ‖ set_id (8 bytes as stored) ‖ envelope (the 8 bytes: kind, fflags,
      two zero bytes, len u32) ‖ extra
```

| kind | `extra` |
| --- | --- |
| 1 entry header | empty |
| 2 block | `entry_id` (16 bytes) ‖ `block_index` u32 (0-based, in the entry) |
| 3 entry trailer | `entry_id` ‖ `block_count` u32 |
| 4 table chunk | `chunk_index` u32 ‖ `chunk_count` u32 ‖ `revision` u32 |
| 5 end structure | the 48 end record bytes ‖ `table_hash` (16 bytes), with the envelope of section 7 (`kind` 5, `len` = nonce length + 16); there is no sealed plaintext (it is empty) and no `entry_id` or index |

`entry_id` is the first 16 bytes of the entry header frame's nonce. Volume
numbers are not in the AAD, so a writer can split a payload at a volume end
(§2.3.2) without changing a sealed frame.

**Indices are derived from the keyless frame walk, never read from sealed
plaintext.** A reader walks the frame envelopes (kind, `len`, `fcrc`) before it
opens any frame and takes:

- `block_index`: the ordinal, from 0, of a kind 2 frame among the kind 2 frames
  that follow its entry's kind 1 frame;
- `block_count` (kind 3): the number of kind 2 frames between the entry's kind 1
  and kind 3 frames;
- `chunk_index` and `chunk_count` (kind 4): the ordinal and the number of the
  kind 4 frames from (`table_volume`, `table_offset`) up to where the end
  structure begins;
- `revision` (kind 4): the `revision` field of the end record, which the reader has
  already authenticated (section 8 order of checks).

The trailer's sealed `block_count` and `compressed_size` are then consistency
checks against the walk, not inputs to the AAD: nothing in the AAD needs a value
that exists only inside sealed plaintext.

### 4.3 Nonces

The nonce of every frame, and of the end record, is

```text
nonce = Hk(k_nonce, "bp8/hedge", E ‖ ctr u64 ‖ len(AAD) u32 ‖ AAD ‖ plaintext, nl)
```

`E` is 32 bytes drawn from the writer's entropy pool for this frame, `ctr` a
per-process 64-bit counter (little-endian in the hash input) that starts at 0, is
used by the frame being sealed and is incremented by 1 after each sealed frame;
it is never reset and never stored; it **never wraps**: a writer whose counter is at its maximum (2^64 - 1) refuses to seal (`BP_CRYPTO_E_LIMIT`; far beyond the 2^32-frame budget of 9.1, so unreachable in practice). It is one counter for the whole process: all
key sets and all copies of the key state in that process share it. The nonce is stored in
the frame; readers do not recompute it. No nonce is ever derived from a position
or offset. Two different (AAD, plaintext) pairs get the same nonce only with probability about
`q^2 / 2^129` over `q` seals (2^-81 at the 2^24-frame S2 budget); the claim is never "cannot collide".

**What the nonce reveals.** The stored nonce is a *deterministic public commitment* to (E, ctr, AAD,
plaintext) under `k_nonce`. Keying stops an *offline* guess: without `k_nonce` nobody can recompute it.
It does not stop an *online* comparison when `E` repeats: an attacker who can restart a writer with the same
`E` and `ctr` (a replayed entropy source, tiers 2 and 3) and make it seal chosen candidate plaintexts at the
same position and AAD recovers the plaintext of a target frame by comparing stored nonces, at the cost of one
writer run per candidate and no cryptography. This follows from the accepted equality leak of a replayed entropy source
and is blocked only by a fresh `E` on every seal, which is why the OS tier is the recommended one. A writer seals a piece only after its extent is decided and never
seals a buffer twice. A writer whose pool is not seeded (section 9.2) MUST NOT
write.

## 5. Keys

### 5.1 Master key

```text
kdf 1:  master = Argon2id(password, salt, m_cost_kib, t_cost, lanes, outlen 32)
                  (RFC 9106, version 0x13, no secret, no associated data)
kdf 0:  master = Hk(secret32, "bp8/master", salt, 32)      (the 32-byte key is the key of the hash)
```

The password is UTF-8, NFC-normalised (section 5.1a). `secret32` is the 32-byte key.

### 5.1a Password to bytes (`norm_version` 1)

The Argon2id input is the password as bytes, produced by these rules. The reference is `test/bp8_password.py`; the
pinned table is `test/reference/encryption/norm1-table.txt` (generated from Unicode 15.1.0 by `test/gen_norm1.py`); the
vectors are `test/reference/encryption/password-vectors-v1.json` (45 cases, checked by `test/check_password.py`). An
implementation conforms if it reproduces every vector.

1. **Source.** A password prompt gives the line without its line ending. A password **file** gives its bytes with
   **exactly one** trailing line ending removed (CR LF, else LF) and nothing else: a lone CR, a second line ending,
   spaces and tabs all stay part of the password. A password from an **environment variable** is taken as it is, like a typed line
   (no line ending is removed); on Windows the variable is read as UTF-16 and converted to UTF-8.
2. **To Unicode.** UTF-8 is decoded strictly (no overlong forms, no surrogates, nothing above U+10FFFF, no truncated
   sequence). A host that reads the password in a code page (a Windows console, Atari, Shift JIS, Mac Roman, DOS) converts it
   with its own table; a byte the table does not define makes the input invalid. A replacement character is never
   substituted. A host with a code page must test its conversion table against the vectors for the characters it can type.
3. **Invalid input** (the archive is not touched; the status is `BP_ERR_ARG` with the reason): empty (after rule 1), containing U+0000,
   malformed or unconvertible, or longer than **1,024 bytes of UTF-8, checked before and after normalisation** (so an input
   over the limit is refused even if it would compose to something shorter). Other control characters are allowed.
4. **Normalisation.** The text is normalised with a **pinned subset of NFC**: canonical decomposition, canonical ordering of marks and
   canonical composition, using only the table file. The table's *repertoire* is 1,522 characters in 31 ranges: printable
   ASCII, Latin-1 and Latin Extended-A/B letters, the combining marks U+0300 to U+0373, Greek and Cyrillic, Latin Extended
   Additional and Greek Extended, the Kelvin, Ohm and Angstrom signs, and the three "not equal" composites; it is closed under
   canonical decomposition and composition (a generated check fails otherwise). A character **outside** the repertoire is a
   starter that is neither decomposed nor composed, and is passed through unchanged. For any text entirely inside the repertoire
   the result is identical to Unicode 15.1 NFC (the checker proves this on 464,618 cases: every character, every starter with every
   mark, and 300,000 random strings). Outside it, two spellings that Unicode calls equivalent (for example a Hangul syllable and its
   jamo, or a Devanagari letter with a nukta) give different bytes, and the documentation says so: for archives that must open
   on any host, use an ASCII password or a key file.
5. **Output** is the normalised text in UTF-8. A later table is a new `norm_version` (header byte, covered by the verifier).

### 5.2 Subkeys

```text
set8      = the 8 bytes of set_id exactly as stored in the **volume header** (the key header has no set_id
            field; the set ID reaches the keys through `set8` here and is checked through the verifier, 5.3)
            (an opaque identifier: never byte-reversed and never treated as a number)
k_seal    = Hk(master, "bp8/seal", set8, 32)        S1: the 32-byte key
                                                    S2: its first 16 bytes are the AEAD key; the derived
                                                        value itself is the full 32 bytes (the test vectors
                                                        and `derive` outputs give all 32)
k_nonce   = Hk(master, "bp8/nonce-key", set8, 32)
```

### 5.3 Verifier

```text
verifier = Hk(master, "bp8/verify", set8 ‖ key header bytes [0,32), 16)
```

The verifier covers `kdf`, `aead` and every parameter, so a header cannot be
changed to another suite or cost without detection. A reader computes the master
key once, checks the verifier **before any frame is opened**, and reports
`BP_ERR_PASSWORD` if it differs. The verifier is **key confirmation and header binding**: it
confirms one candidate secret against this exact header. It is not a proof that no second
secret opens the whole archive: with a 16-byte output, finding two chosen secrets with the
same verifier costs about 2^64 evaluations, and blind guessing succeeds with probability about
`v / 2^128` over `v` attempts. Neither AEAD is key-committing; this document claims no more.

## 6. File table

The table is the format 7 table (§5.1) carried in table chunks.

- Chunk 0 plaintext starts with the 16-byte format 7 table header (§5.1):
  `table_magic` u32 (`54 42 4C 54`), `entry_count` u32, `total_orig` u64. There
  is no chunk count in it; the chunk count is derived from the frame walk
  (4.2).
- Records are the §5.1 records with these differences: `compressed_size` is the
  sum of the entry's block frame sizes; `header_size` is the entry header
  **frame size** and is a **u32** (a 65,501-byte name gives a frame of 65,580
  bytes for S1, which does not fit the u16 of format 7; S2 names are at most 1,024 bytes, section 8.1);
  `checksum` is the entry's `payload_crc`; `volume` and `offset` locate the
  entry header frame. Each record ends with `commit`, 16 bytes:
  `Hu(tag of the entry header frame ‖ tags of its block frames in order ‖ tag of its
  trailer frame, 16)`: the plain concatenation of the 16-byte tags in that order (frame order in the archive), nothing added between them. A reader recomputes it from the tags it has read (tags are
  visible without the key) and compares; it ties each entry's frames to the
  authenticated table. The fixed tail of a record is 63 bytes (format 7: 45): +2 for the
  wider `header_size`, +16 for `commit`.
- A record is never split across chunks. Chunk plaintext is at most 1 MiB (S1) or 16,384 bytes (S2).
- **An append never reduces the number of table chunks**: the writer keeps the existing chunk
  boundaries (chunks may be left partly filled) and adds records to the last chunk or in new
  chunks. This keeps the budget estimate of 9.1 an upper bound.
- Record locations are strictly increasing (volume, offset); the first is
  (0, 84).
- **The table rules of format 7 apply unchanged** (the shipped reader's `vr_read_table`): a name is valid (§2.3.1) and agrees with the entry type (a directory's ends in a
  slash, a file's and a symlink's do not), `mtime` is zero unless the mtime-valid flag is set, the type is at most 4 (directory), a directory has no data, an entry without
  data has no blocks, a name is not used twice, and a resource fork (type 1) or metadata (type 2) entry **immediately follows its subject and has its name**, with at most one resource
  fork (a file's only) and one portable metadata entry per subject. A reader that finds a violation returns `BP_ERR_CORRUPT`; a writer refuses to write it. Extraction and test apply the
  format 7 policy for sidecars and portable metadata (spec §5.4 and the `bp_metadata` rules) unchanged.
- `table_volume` and `table_offset` locate the first table chunk frame: `table_offset` is the offset of that frame **within the file of `table_volume`** (as in format 7, so at least 84). `table_size` and `table_offset` count **stored frame bytes**
  (each frame from its envelope through its `fcrc`), across volumes, excluding the
  volume headers, key headers and volume trailers that fall between volumes
  (as format 7's `table_size` excludes them). The table
  chunk frames end exactly where `end_nonce` begins.
- `table_crc` is the CRC-32 of those stored bytes, concatenated across volumes.

## 7. End structure

The last structure of the last volume, before the volume trailer. The four parts
below are **one structure** for the placement rule (never split across volumes):

```text
end_nonce   nl bytes   hedged (4.3), over the AAD below
end_tag     16 bytes   AEAD tag of an empty plaintext
table_hash  16 bytes   Hu(tag of each table chunk frame, in order, 16)
end record  48 bytes   the format 7 end record (§5.2) with one change: the u32 at
                       bytes [36,40), `reserved` and zero in format 7, is `revision`
```

`revision` is 0 when a set is created and increases by 1 with every append (9). It is
covered by `end_crc` (bytes [0,40)). `end_tag` is the AEAD seal of the **empty**
plaintext under `k_seal` with

```text
AAD = "bp8/aad\0" ‖ aead u8 ‖ set_id (8 bytes as stored) ‖ envelope (8 bytes) ‖ end record [0,48) ‖ table_hash
envelope = 05 00 00 00 ‖ len u32     len = nl + 16   (as for a frame whose plaintext is empty)
```

that is, the layout of 4.2 with `kind` 5, `fflags` 0, the two zero bytes, `len` =
nonce length + 16 (S1: 40, S2: 32) and `extra` = the 48 end record bytes followed by
`table_hash` (64 bytes). The end structure has no `len` field on disk; the value is the
one a frame with an empty plaintext would carry, so the same rule serves every kind. The
end tag therefore authenticates the locator (`table_volume`, `table_offset`,
`table_size`), `revision`, `entry_count` and the hash of the table's tags before any of
them is used; the table chunks are then checked against `table_hash`, and the entries
against the table's `commit` fields: the chain from the end structure down to every frame
is cryptographic, and CRC-32 values remain only for damage detection. The 48 end record
bytes stay at a fixed distance from the end of the file so that tools can find them without
a key. Without a key a reader checks `end_crc`, `end_magic` and `table_crc`; with the key it
also checks `end_tag` and `table_hash`.

## 8. Reading

Untrusted-input limits (defaults; a caller may lower them):

- Argon2id `m_cost_kib` at most 262,144 (256 MiB), `t_cost` at most 8, `lanes`
  at most 4. Larger values are refused (`BP_ERR_UNSUPPORTED_CIPHER`) before any allocation;
  a caller may raise them explicitly for a known archive. A host that cannot
  supply the memory refuses the same way. Residual: a hostile key header can
  still cost one such KDF run (about 0.7 s and 256 MiB at the top of the range
  on the development machine) before `BP_ERR_PASSWORD`; the header cannot be
  authenticated before the KDF runs.
  A reader on a slow host SHOULD also refuse a cost it estimates it cannot meet in a
  reasonable time (`BP_ERR_UNSUPPORTED_CIPHER` with the estimated time in the message),
  by lowering these limits for its host class; Argon2id is optional, so a build
  without it refuses every `kdf` 1 header.
- Frame `len`: the per-kind limits of 8.1 (the crypto layer enforces them in
  `bp_frame_seal` and `bp_frame_open`); where the reader has the entry's `block_size` a
  kind 2 frame is also bounded by nl + 8 + `block_size` + 16.
- No frame is opened before `fcrc` and the length bounds pass.
- One KDF run per set per process.

Per entry (the last step of the order below): the reader reads the entry's frames from its recorded location in archive order (envelopes, lengths, `fcrc`), derives `block_index` and `block_count` from the walk, and checks that only the last block frame has the last-block flag. A reader that can read an entry twice (a seekable single volume) MAY recompute the `commit` first and open the frames afterwards; a **streaming reader** (the C reader, which must not swap volumes twice) opens the frames as it walks and hashes their tags incrementally. Either way an entry is **reported as successfully read only after** the `commit` has been compared with the table record and the entry trailer has been compared with the record and the computed values, **in that order, before the payload CRC-32 is compared** (so a swapped payload under a duplicated `entry_id` is `BP_ERR_CORRUPT`, not `BP_ERR_CHECKSUM`). Plaintext a streaming reader has already written is provisional, as in format 7: the extraction callback receives the failure status and removes it.

Order of checks (**normative**: a reader performs these checks in this order, and no step may be skipped
or replaced by a later one): volume header and trailer → the key header of the last volume (the one the end structure is in), then
the key header of **every other volume the reader opens**, compared byte for byte with it as each is first opened (a difference is
`BP_ERR_CORRUPT`, damage or tampering, with the volume numbers; a table-only read such as `list` never opens the volumes that hold
only entries, so it does not compare theirs) → one KDF run → verifier compared in
constant time (a mismatch is `BP_ERR_PASSWORD`, "wrong secret, or the key
header was altered") → **the end structure: `end_crc`, `end_magic` and `end_tag`, before
`table_offset`, `table_volume` or `table_size` is used for anything** → table chunks
(read from the authenticated locator; `Hu` of their tags equal to `table_hash`; derived chunk
indices; `revision` into their AAD; `table_crc`) → per entry: the `commit` recomputed from
the entry's frame tags and compared with its table record, the
entry header frame against its table record, each block frame (tag, index, last
flag), the entry trailer against the table record and the computed values. An
entry is published only after its trailer verifies. Name rules (§2.3.1) and
`bp_name_is_safe` apply after decryption.

**What no offline check detects.** A reader cannot tell that it has been given an **older or a divergent**
complete, valid version of a set: a base archive with another copy's appended tail (entries, table and end
structure) grafted on is a valid archive, equal to that other copy. The key set's nonce space is then shared by
both histories without either copy counting the other, so the rekey warning of 9.1 applies to every copy that has
been appended to independently.

### 8.1 Limits by kind and suite

Plaintext length of a frame (the frame `len` is nl + plaintext + 16):

| kind | S1 (`aead` 1) | S2 (`aead` 2, profile E2) |
| --- | --- | --- |
| 1 entry header | at most 27 + 65,501 | at most 27 + 1,024 (`name_len` at most 1,024) |
| 2 block | at most 8 + 16,777,216 | at most 8 + 32,768 (`block_size` at most 32,768) |
| 3 entry trailer | exactly 16 | exactly 16 |
| 4 table chunk | at most 1,048,576 | at most 16,384 |
| 5 end structure | exactly 0 | exactly 0 |

Any other kind is invalid. A frame exceeding its limit is refused before any allocation;
an S2 writer enforces the limits when it writes (an entry with a longer name, or a table
record that does not fit a chunk, is refused with a message naming the limit), and an S2
reader that meets an archive beyond them says so. No S2 frame exceeds about 33 KiB, so a
16-bit reader needs about 66 KiB of working buffer (plaintext and ciphertext); the working
memory has not been measured on a 16-bit build; the figure is arithmetic.

Count and size checks, before any allocation or loop that depends on them:
`entry_count`, `volume_count`, `table_size` and each frame `len` are bounded by the
limits above and by the bytes actually present (numerically: `entry_count` is at most `table_size / 66`, computed in 64 bits, because a record is at least 66 bytes (a 2-byte name length, one name byte, and the 63-byte fixed tail); and
at most the body bytes of the set divided by the smallest entry frames, an entry header plus a trailer frame); `total_orig` and the sum of
`original_size` are added with overflow checks; the number of table chunks is
bounded by `table_size` divided by the smallest chunk frame; a volume whose last 32 bytes are not a valid trailer (bad magic or CRC: junk appended, a cut-off file) is `BP_ERR_TRUNCATED`, as in the shipped format 7 reader; reserved or flag bits set in a valid trailer are `BP_ERR_CORRUPT`; a valid trailer whose `volume_size` differs from the file size (bytes removed from the middle, or a replayed end structure and trailer appended after the real ones) is `BP_ERR_TRUNCATED`; a body length plus
the frame overhead that would exceed 32 bits is refused (`bp_frame_seal` and
`bp_frame_open` do this for the AEAD layer).

Reads that do not walk everything: an indexed read (extract one entry) seeks to the
entry's recorded location and counts its kind 2 frames from the entry header frame
forward, which is all the AAD needs; a table-only read (list) walks only the table
range from the authenticated `table_offset`. Neither needs the other entries. The derived indices only supply the AAD of the frames
that are opened. **An indexed read MUST still verify, exactly as a full read does, the entry's `commit`
against its table record (after the end tag and `table_hash` have verified the table) and the entry
trailer against the table record and the computed values.** The security of the format against
splices rests on that chain, not on the frame tags alone: under a duplicated `entry_id` (two writers with a
replayed entropy source) only the `commit` and the trailer-against-record check stop a swapped payload.

**Publication.** A reader publishes an entry only after its trailer verifies and
never rolls back entries it published earlier: a failure stops the operation and
leaves the verified entries in place, as in format 7 (§5.4). `test` can verify the
whole set before anything is extracted. No format 8 reader promises all-or-nothing
extraction of a set.

**Fields without cryptographic authentication.** The volume header and trailer
(`creator_os`, `creator_cpu`, `creator_ver`, `volume_number`, `volume_size`, the
last-volume flag) and `header_crc`, `fcrc`, `end_crc` and `table_crc` are protected by
CRC-32 only: they detect damage, not tampering. The set ID is bound into every
frame's AAD and the key header into the verifier, so changing either makes frames
fail; the other volume fields are checked for consistency with the walk (a swapped
or wrong volume breaks the placement rule and the frame indices) but are not
authenticated, and `creator_*` is informational. A reader never relies on them for a
security decision.

**Restore with a secret.** When the caller supplies a secret (a password, a key file or a key),
a reader that finds a format 7 (unencrypted) archive MUST refuse it with `BP_ERR_NOT_ENCRYPTED`
unless the caller has explicitly allowed plaintext (a flag, never the default). Otherwise a
complete plaintext replacement of an encrypted backup would satisfy a restore job that believes it
decrypted something. A reader given no secret and an encrypted archive asks for one (or fails if it
cannot), as before.

**What a table-only listing attests.** Listing reads the end structure and the table, which are
authenticated; it does not read the entry frames, so it does not attest that the entries'
volumes are present or intact. Only extraction or `test` opens them.

Status codes: `BP_ERR_NOT_ENCRYPTED` (a secret was supplied but the archive is format 7 and plaintext was
not allowed), `BP_ERR_PASSWORD` (verifier mismatch or no secret given; the format
cannot tell a wrong secret from a key header altered in every copy, because the
fields the KDF needs cannot be authenticated before it runs),
`BP_ERR_UNSUPPORTED_CIPHER` (unknown or unimplemented pair, or a cost above the
reader's limits), `BP_ERR_CORRUPT` (any tag or structure failure after a correct
verifier, and key headers that differ between volumes), the existing `BP_ERR_VERSION`, `BP_ERR_TRUNCATED` and `BP_ERR_VOLUME`. Numbers: `BP_ERR_PASSWORD` -18, `BP_ERR_UNSUPPORTED_CIPHER` -19, `BP_ERR_NOT_ENCRYPTED` -20 (the existing codes keep theirs). The oracle's `NOT_ARCHIVE` is the existing `BP_ERR_MAGIC`. Writer statuses: `BP_ERR_ENTROPY` -21 (the entropy pool is not seeded: a writer MUST NOT write) and `BP_ERR_KEY_BUDGET` -22 (the key-use budget of 9.1 is used up: rewrite the set under a new salt).

## 9. Writing and editing

- A new set gets a new set ID **drawn from the entropy pool** (never zero), a
  fresh salt from the pool, and the same key header in every volume.
- Appending to a single-volume archive (§9.5) requires the secret, keeps the key
  header (so the same suite), set ID and salt, increases `revision` by 1, writes new entry frames with fresh nonces, writes a
  new table (fresh chunk nonces), end structure and trailer.
  An append reads and verifies the whole set first, keeps the key header bytes, set ID and salt, and starts writing the new entry frames where the old table's first chunk frame began (the old table and end structure are overwritten), then writes the table chunks (existing chunks keep their records, new records go into the last chunk or into new chunks, chunk 0's 16-byte header carries the new `entry_count` and `total_orig`), the new end structure with `revision` + 1, and the trailer. Every new frame uses fresh entropy, so the process-wide counter of the appending process starts at 0 again.
- **End-of-volume blocks (informative).** A writer ends a volume early when less than 512 bytes of body remain, and otherwise fills it exactly with a shorter block (its frame is `overhead + 8 + k` bytes for `k` payload bytes); the payload continues in the first block of the next volume, which may be full or short (the §2.3.2 rules). The oracle fills with at least `max(512, overhead + 1)` bytes remaining.
- **Blocks larger than a volume body and compressed blocks (informative).** The end-of-volume rule applies to any block, whatever the block size: when the next block does not fit the space left and at least `max(512, overhead + 1)` bytes remain, or the body is empty, a shorter block fills the volume exactly; when less remains the volume ends early, and a block that then does not fit an empty body is cut the same way. A writer of compressed blocks compresses a block first (a block that saves less than 1% is written raw), and if its frame does not fit it writes a **raw** piece of the bytes that fills the volume exactly and begins the next block with the rest, so no codec history is involved. **Fluff is the exception**, because its encoder and decoder keep a history of the bytes of the entry across blocks: a block is compressed once, whole, by the entry's context, and a block stored raw is still taken into the history (the reader feeds raw blocks to its history, as in format 7). A Fluff block that does not fit is therefore not merged with what follows: a raw piece fills the volume, and the rest of *that* block becomes blocks of its own in the next volume, compressed without history (format 7 does the same), so the context sees every byte exactly once.
- Deleting entries produces a new set (new set ID, new salt, new nonces).
- Changing the secret rewrites the set.

### 9.1 Key-use budget

Every frame sealed under one key set uses a fresh 128-bit (S2) or 192-bit (S1) nonce
value, and NIST SP 800-232 caps the total data processed per key. A writer therefore
refuses to seal further under a key set once any of these would be exceeded, and says that
the set must be rewritten under a new salt:

| | S2 | S1 |
| --- | --- | --- |
| frames sealed | 2^24 | 2^32 |
| bytes sealed (the **full stored size** of each frame, envelope through `fcrc`) | 2^40 | no limit set |
| `revision` | 4,096 | 4,096 |

The counts `frames` and `bytes` come from the archive layer's frame walk (every frame from envelope through `fcrc`; the end structure currently present counts as one frame of the bytes it occupies, and any overestimate of retired end structures is covered by the 16,428-byte charge below). `bp_budget_ok` takes the numbers as given. A total **equal** to a limit is allowed; the budget is exceeded, and sealing refused, only when it would go above it.

The `revision` limit is checked against the **present** revision: an append is refused when the end record's `revision` is
already 4,096 (an append makes it `revision + 1`, so the largest stored value is 4,096). The same function refuses
creating or appending when the present revision is at the cap.

At append the writer takes the frames and bytes from the frame walk of the archive and adds
the frames that earlier appends overwrote: every earlier revision sealed its table chunks and one
end structure, so `revision × (table chunks + 1)` frames, each counted as at most 16,428 bytes for
S2 (the largest table chunk frame). This is an upper bound because an append never reduces the
number of table chunks (6). The bounds sit at least 2^8 below the collision-probability and NIST
limits. `bp_budget_ok` in the crypto layer implements the comparison; the archive layer supplies
the counts.

**Assumptions and what the budget does not cover.**
- **One linear history.** The count assumes one copy of the archive that is appended to in turn. A
  set that has been copied and appended to **independently** in two places (a restored backup, a
  second machine) has sealed more under the same keys than either copy shows; such a set must be
  rewritten under a new salt. The tool cannot detect it, and the documentation says so.
- **Reads count too.** SP 800-232 (section 4.3) counts the data processed in decryption towards the
  per-key limit as well. A format 8 archive cannot count how often it is read. At most 2^40 bytes
  are sealed per key set, so about 2^14 complete reads stay below the 2^54-byte limit; far more than
  that, or reading with a key that is also used elsewhere, is outside what the format can account for.
- **SP 800-232 section 4.3, requirements R1 to R7** (checked against the final standard text, August 2025). R6
  (at most 2^54 bytes processed per key, encryption and decryption together, nonce included) and R7 (update the key
  when the limit is reached) are met by this budget and the rewrite rule. R3 (nonce uniqueness) is violated by design
  on the weak tiers (below). **R1** requires the key to be generated by an approved path (SP 800-133, an approved
  random bit generator of at least 128-bit strength) and not used for other purposes: S2's `k_seal` and `k_nonce`
  come from the unreviewed `Hk`, which is outside that path (a compliance gap that belongs with the missing cryptographic review, not a break).
  R5 (decryption failures at most 2^96 with the full tag) is not a practical limit here.
- **The repetition cap of the standard's misuse bounds.** Section 4.4.3 gives integrity bounds under nonce misuse only
  if each (nonce, AAD) pair is reused at most 2^8 times with the same key. A deterministic writer that re-runs the
  same backup with a replayed entropy source reseals identical frames with no such cap, and the format cannot count
  it across processes: after more than 256 identical re-seals under one key the standard's stated bound formally no
  longer applies. Accepted on tiers 2 and 3; it is a reason to prefer the OS tier and to rewrite under a new salt.
- **Identical repeated seals.** Under a replayed entropy source the same plaintext at the same position
  seals to the same frame (an equality leak, section 4.3); formally that repeats a nonce with
  the same data, which the standard's distinct-nonce condition does not allow. The format accepts this
  on the tiers that have no independent entropy.

### 9.2 The entropy pool (reference algorithm)

The pool is writer-side and is never stored, so two implementations need not share it to read each other's archives; it is
specified here because every nonce, salt and set ID depends on it and so that an independent implementation (and the review
vectors) can be checked. All hashing is the **S2 keyed hash `Hk` (Ascon-Prf, section 2) whatever the archive's suite** (the pool does not use BLAKE2b); its 32-byte state is the key.

```text
state   32 bytes, all zero at start          ctr  u64, 0 at start (counts draws)
source ids: OS 1, HW 2, IMPORT 3, GATHER 4, WEAK 5

add(source, data):    state' = Hk(state, "bp8/pool/add", source u8 ‖ len(data) u32 ‖ data, 32)

draw(n), n <= 32:     block  = Hk(state, "bp8/pool/out", ctr u64 ‖ [32 fresh OS bytes], n + 32)
                      output = block[0, n)           state' = block[n, n + 32)           ctr' = ctr + 1
```

The 32 fresh OS bytes are present only where the build has an OS source (they are absent in the test vectors, which model a pool without one). A draw of n bytes is **one** `Hk` call of n + 32 bytes, so a draw is at most 32 bytes (a longer request is several draws, and the library refuses a single one above 32: no output beyond the 64 bytes the Ascon-Prf known answers cover is used). Drawing 20 bytes is not the same as drawing 10 and then 10.
`import(data)` is `add(IMPORT, data)` with credit bookkeeping, which never changes any output. The `ctr` of a draw never wraps (a draw at the maximum is refused). **Credit** decides only whether
a writer may draw: a draw for a nonce, salt or set ID needs 128 bits of credit and one for a secret key needs 256; the OS source counts 256,
hardware 128, imported bytes 8 bits per byte up to 256 (one credit per distinct buffer, at most eight credited buffers), timing
gathering at most 64 (never towards a secret), weak data 0; where the build has an OS source the pool requires it and fails closed if it fails. The test vector for a pool is: `add(IMPORT, imported)` once, then the draws in order, and the answer is the
**concatenation of the draws' outputs**.

## 10. Test vectors and the hand-checked fixture

The oracle `test/bp8_bytes.py` writes and reads whole sets; `test/check_bp8_bytes.py` regenerates every golden archive in
`test/reference/encryption/archives/` from the specifications in `manifest-v1.json` (12 fixtures, the nine smaller ones stored as files: S1 and S2, kdf 0 and Argon2id,
multi-volume sets with a table spanning volumes and end-of-volume blocks, appends, the longest legal name (S2 1,024, S1 65,501), the maximum
block (S2 32,768, S1 16 MiB), an empty entry and a directory), compares sizes and SHA-256 (and, for the small ones, every byte), runs 80 tamper
and hostile-writer cases (one per link of the chain, each with the status this document names), and compares **every sealed frame and end
structure** with the C crypto layer (`bp_frame_seal`, through `crypto_tool`); the C reader and writer reproduce the same bytes. Writer entropy in the fixtures is
`E = BLAKE2b-256("bp8/fixture-E" ‖ 00 ‖ seed ‖ ctr u64)`, `ctr` the seal counter, so the C writer reproduces the bytes with its test hook.
These fixtures are the compatibility baseline for format 8. Keep their
expected bytes and verify that format 8 readers still open them for each
supported suite. Run `make crypto-test` to check the fixtures and the CLI.

### 10.1 The hand-checked fixture `hand-s2` (555 bytes)

Inputs: suite S2, `kdf` 0, secret = bytes `A0 A1 … BF` (32 bytes), salt = bytes `30 31 … 3F`, set ID `0x1122334455667788` (stored `88 77 66 55 44 33 22 11`),
creator fields `01 01 01 00`, seed `"hand"`, counter 0; one entry `hello.txt` (17 bytes `Hello, BoltPack!\n`, stored, block size 8192, type 0, platform 1,
mtime 1700000000, flags `0xC1A4`). The volume has these parts (offsets within the file; all checked by arithmetic: 84 + 80 + 69 + 60 + 134 + 96 + 32 = 555):

| Offset | Size | Part | Contents |
| --- | --- | --- | --- |
| 0 | 32 | volume header | `42 4F 4C 54` "BOLT", version `08 00`, flags `00 00`, set ID `88 77 66 55 44 33 22 11`, volume 0, creator `01 01 01 00`, 6 zero bytes, CRC-32 `36 F2 B4 E8` |
| 32 | 52 | key header | "BKEY", key_version 1, kdf 0, aead 2, slot_count 1, m 0, t 0, lanes 0, norm_version 0, salt `30…3F`, verifier `5B 68 57 D7 2E 1F D0 49 23 22 D1 E7 FA 51 10 B0`, CRC-32 |
| 84 | 80 | entry header frame | envelope `01 00 00 00 44 00 00 00` (len 68 = 16 + 36 + 16), nonce `6A 0C BB EC BF 11 46 81 76 22 B6 8C 56 ED 21 B8`, 36 ciphertext bytes, 16-byte tag, fcrc |
| 164 | 69 | block frame | envelope `02 01 00 00 39 00 00 00` (last-block flag set, len 57), plaintext `11 00 00 00 11 00 00 00` + the 17 bytes (orig 17, comp 17); AAD tail = entry_id (the header nonce) ‖ block_index 0 |
| 233 | 60 | entry trailer frame | envelope `03 00 00 00 30 00 00 00`, plaintext `compressed_size` 69, `block_count` 1, `payload_crc` `7F 61 17 0D` (the 16 bytes `45 00 00 00 00 00 00 00 01 00 00 00 7F 61 17 0D`); AAD tail = entry_id ‖ block_count 1 |
| 293 | 134 | table chunk frame | envelope `04 00 00 00 7A 00 00 00` (len 122), plaintext 90 bytes: `TBLT`, entry_count 1, total_orig 17, then the record (name_len 9, `hello.txt`, orig 17, comp 69, type 0, platform 1, mtime, volume 0, offset 84, method 0, header_size 80, checksum, flags, commit 16 bytes = `Hu(tag of the 3 entry frames, 16)`); AAD tail = chunk_index 0, chunk_count 1, revision 0 |
| 427 | 96 | end structure | end_nonce 16, end_tag 16, table_hash 16 (`Hu` of the one chunk tag), end record 48: set ID, volume_count 1, table_volume 0, table_crc `1C DF 44 21` (a frame followed by its own CRC-32 always has the CRC-32 `2144DF1C`, so for a table of one chunk this value is a constant), table_offset 293, table_size 134, entry_count 1, revision 0, end_crc, "TLOB" |
| 523 | 32 | volume trailer | set ID, volume 0, flags 1 (last), reserved 0, volume_size 555, CRC-32, "BVOL" |

The fixture's bytes are `test/reference/encryption/archives/hand-s2.vol0.bp8`; the sizes, the record offsets (84 for the entry, 293 for the table) and the
end record fields above are asserted by `check_bp8_bytes.py` (`check_hand_fixture`) from this document's formulas, not from the reader.
