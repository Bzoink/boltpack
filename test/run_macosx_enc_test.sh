#!/bin/sh
# The macOS CLI with encryption (experimental), built on a Linux host: src/frontend/macosx/main.c compiled with -U__linux__
# (the POSIX parts, no Apple APIs, as test/check_macosx_host.py does) plus the format 8 code, and the CLI checks of
# check_enc_cli.py run against it.  This shows that the hooks compile and behave like the Linux CLI's; it does NOT run
# anything on macOS (no Apple random source branch, no Terminal prompt, no Keychain, no xattr).
#
# usage: sh test/run_macosx_enc_test.sh          (needs build/linux-plain/boltpack: make enc-cli-test builds it)
set -e
root=$(cd "$(dirname "$0")/.." && pwd)
out=$root/build/macosx-enc-host
cc=${CC:-cc}
c=$root/src/core/crypto
mkdir -p "$out"
for f in bp_cutil bp_crypto bp_entropy bp_entropy_os_posix bp_ascon_c89 bp_password bp_s1; do
    $cc -std=c99 -O2 -DBP_CRYPTO_S1 -I"$c" -c -o "$out/$f.o" "$c/$f.c"
done
$cc -std=c99 -O2 -c -o "$out/monocypher.o" "$c/vendor/monocypher/monocypher.c"
defs="-DBP_VERSION_MAJOR=1 -DBP_VERSION_MINOR=12 -DBOLTPACK_ENCRYPTION -DBP_CRYPTO_S1 -DBP_ENC_CODECS"
for f in archive_any archiver_enc; do
    $cc -ansi -pedantic -O2 $defs -I"$root/src/core" -c -o "$out/$f.o" "$root/src/core/$f.c"
done
$cc -U__linux__ -ansi -pedantic -Wall -Wextra -Wno-unused-function -Wno-overlength-strings -O2 $defs -I"$root/src/core" \
    "$root/src/core/archiver.c" "$root/src/core/compress.c" "$root/src/core/boltlite.c" "$root/src/core/fluff.c" \
    "$root/src/core/bp_codepage.c" "$root/src/frontend/macosx/main.c" "$root/src/core/boltlz.c" \
    "$out/archive_any.o" "$out/archiver_enc.o" "$out/bp_cutil.o" "$out/bp_crypto.o" "$out/bp_entropy.o" \
    "$out/bp_entropy_os_posix.o" "$out/bp_ascon_c89.o" "$out/bp_password.o" "$out/bp_s1.o" "$out/monocypher.o" \
    -o "$out/boltpack"
# the Apple-only branches of main.c still have to compile with the encryption header (syntax only, against the stubs)
$cc -fsyntax-only -U__linux__ -D__APPLE__ -D_GNU_SOURCE -ansi -pedantic -Wno-overlength-strings $defs \
    -I"$root/test/macosx_stubs" -I"$root/test/macosx_shim" -I"$root/src/core" "$root/src/frontend/macosx/main.c"
[ -x "$root/build/linux-plain/boltpack" ] || { echo "run: make enc-cli-test first (it builds the plain Linux CLI used for comparison)"; exit 2; }
exec python3 -I "$root/test/check_enc_cli.py" "$out/boltpack" "$root/build/linux-plain/boltpack"
