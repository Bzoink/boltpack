#!/bin/sh
# Tests of src/core/crypto and of the format 8 reader, writer and CLI.
#
#   sh test/run_crypto_tests.sh [--quick]     (make crypto-test)
#
# Builds the crypto layer in four variants (native, -m32, ASan+UBSan, and without
# suite S1), runs the C unit tests and the oracle comparison in each, checks that
# the C89 files compile as strict C89, that a release build contains no test
# hooks, and, if valgrind is installed, the secret-taint (constant-time) check.
# Every child process runs under timeout.  Not part of `make all`.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${CRYPTO_BUILD:-$ROOT/build/crypto}
CC=${CC:-gcc}
C=$ROOT/src/core/crypto
QUICK=""
LONG=0
for a in "$@"; do
    [ "$a" = "--quick" ] && QUICK="--quick"
    [ "$a" = "--long" ] && LONG=1      # 10 million differential iterations (about 2 minutes per variant)
done
mkdir -p "$OUT"
fail=0
skips=0
ok()   { echo "  ok    $*"; }
bad()  { echo "  FAIL  $*"; fail=1; }

COMMON="-std=c99 -Wall -Wextra -Wno-unused-function -DBP_CRYPTO_TESTING -I$C -I$C/vendor/ascon-c/ref"
BASE="$C/bp_cutil.c $C/bp_crypto.c $C/bp_entropy.c $C/bp_entropy_os_posix.c $C/bp_ascon_c89.c"
S1SRC="$C/bp_s1.c $C/vendor/monocypher/monocypher.c"

echo "== strict C89 compile of the C89 files (no S1; with and without test hooks)"
for f in bp_cutil.c bp_crypto.c bp_entropy.c bp_ascon_c89.c bp_password.c; do
    for extra in "" "-DBP_CRYPTO_TESTING" "-DBP_ASCON_WORD16" "-DBP_ASCON_WORD16 -DBP_ASCON_LIMB_SHORT"; do
        if timeout 120 $CC -std=c89 -pedantic -Wall -Wextra -Werror -Wno-unused-function $extra \
              -I"$C" -c "$C/$f" -o "$OUT/c89_$f.o" 2>"$OUT/c89.log"; then ok "$f $extra"
        else bad "$f $extra"; cat "$OUT/c89.log"; fi
    done
done
echo "== the format 8 reader compiles as strict C89 (stored-only build and with the codecs' headers absent)"
for extra in "" "-DBP_CRYPTO_TESTING" "-DBP_CRYPTO_S1" "-DBP_ENC_CODECS -DBP_CRYPTO_S1"; do
    if timeout 120 $CC -std=c89 -pedantic -Wall -Wextra -Werror -Wno-unused-function $extra -I"$ROOT/src/core" -I"$C" \
          -c "$ROOT/src/core/archiver_enc.c" -o "$OUT/c89_enc.o" 2>"$OUT/c89.log"; then ok "archiver_enc.c $extra"
    else bad "archiver_enc.c $extra"; cat "$OUT/c89.log"; fi
done
for extra in "" "-DBP_ENC_CODECS"; do
    if timeout 120 $CC -std=c89 -pedantic -Wall -Wextra -Werror -Wno-unused-function $extra -I"$ROOT/src/core" -I"$C" \
          -c "$ROOT/src/core/archive_any.c" -o "$OUT/c89_any.o" 2>"$OUT/c89.log"; then ok "archive_any.c $extra"
    else bad "archive_any.c $extra"; cat "$OUT/c89.log"; fi
done
echo "== the same files compile with BP_CRYPTO_S1 defined (C89 side of the S1 switch)"
timeout 120 $CC -std=c89 -pedantic -Werror -Wno-unused-function -DBP_CRYPTO_S1 -I"$C" -c "$C/bp_crypto.c" -o "$OUT/c89_s1.o" 2>"$OUT/c89.log" && ok "bp_crypto.c -DBP_CRYPTO_S1" || { bad "bp_crypto.c -DBP_CRYPTO_S1"; cat "$OUT/c89.log"; }

echo "== release build has no test hooks"
timeout 120 $CC -std=c99 -O2 -DBP_CRYPTO_S1 -I"$C" -I"$C/vendor/ascon-c/ref" -Wno-unused-function \
    $BASE $S1SRC -x c - -o "$OUT/release_probe" <<'PROBE' 2>"$OUT/rel.log"
#include <stdio.h>
#include "bp_crypto.h"
int main(void) { printf("%d\n", bp_crypto_has_test_hooks()); return 0; }
PROBE
if [ "$(timeout 20 "$OUT/release_probe" 2>/dev/null)" = "0" ]; then ok "bp_crypto_has_test_hooks() == 0"; else bad "release build reports test hooks"; cat "$OUT/rel.log"; fi
if nm "$OUT/release_probe" 2>/dev/null | grep -q "bp_test_\|bp_entropy_test_"; then bad "test symbols in a release build"; else ok "no bp_test_* or bp_entropy_test_* symbols"; fi

echo "== oracle prerequisites"
oracle_ok=1
if python3 -c "import cryptography.hazmat.primitives.ciphers.aead" 2>/dev/null; then ok "python cryptography (ChaCha20-Poly1305)"
else echo "  skipped: python 'cryptography' is not installed; the oracle comparison cannot run"; oracle_ok=0; fi
if timeout 60 openssl kdf -keylen 16 -kdfopt pass:a -kdfopt salt:saltsalt -kdfopt iter:1 -kdfopt memcost:8 -kdfopt lanes:1 -kdfopt threads:1 ARGON2ID >/dev/null 2>&1; then ok "openssl kdf ARGON2ID"
else echo "  skipped: 'openssl kdf ARGON2ID' is not available (OpenSSL 3.2 or later); the oracle comparison cannot run"; oracle_ok=0; fi
[ "$oracle_ok" = 0 ] && skips=1

run_variant() {
    name=$1; shift
    flags=$1; shift
    srcs=$1; shift
    drv=$1; shift
    echo "== variant: $name"
    if timeout 300 $CC $COMMON $flags "$ROOT/test/unit/crypto_tool.c" $srcs -o "$OUT/tool_$name" 2>"$OUT/b.log" &&
       timeout 300 $CC $COMMON $flags "$ROOT/test/unit/test_crypto.c" $srcs -o "$OUT/unit_$name" 2>>"$OUT/b.log"; then ok "built"
    else bad "build"; head -30 "$OUT/b.log"; return; fi
    timeout 600 "$OUT/unit_$name" >"$OUT/unit_$name.log" 2>&1; rc=$?
    r=$(tail -3 "$OUT/unit_$name.log")
    case "$r" in *" 0 failed") [ "$rc" = 0 ] && ok "unit tests: $r" || bad "unit tests: summary says ok but the process exited with status $rc";; *) bad "unit tests (status $rc): $r";; esac
    if [ "$oracle_ok" = 1 ]; then
        timeout 900 python3 -I "$ROOT/test/check_crypto.py" "$OUT/tool_$name" $QUICK $drv >"$OUT/oracle_$name.log" 2>&1; rc=$?
        r=$(tail -3 "$OUT/oracle_$name.log")
        case "$r" in *" 0 failed"*) [ "$rc" = 0 ] && ok "oracle comparison: $r" || { bad "oracle comparison: summary says ok but status $rc"; tail -5 "$OUT/oracle_$name.log"; };; *) bad "oracle comparison (status $rc): $r";; esac
    else echo "  SKIPPED oracle comparison (prerequisites missing)"; fi
    # the password rules in C (decision D19) against the Python reference
    if timeout 300 $CC $COMMON $flags "$ROOT/test/unit/pw_tool.c" "$C/bp_password.c" "$C/bp_cutil.c" -o "$OUT/pw_$name" 2>"$OUT/b.log"; then
        timeout 600 python3 -I "$ROOT/test/check_password_c.py" "$OUT/pw_$name" $QUICK >"$OUT/pw_$name.log" 2>&1; rc=$?
        r=$(tail -2 "$OUT/pw_$name.log" | tr '\n' ' ')
        case "$r" in *" 0 failed"*passed*) [ "$rc" = 0 ] && ok "password rules in C: $r" || bad "password rules in C: summary says ok but status $rc";; *) bad "password rules in C (status $rc): $r"; tail -6 "$OUT/pw_$name.log";; esac
    else bad "build of the password tool"; head -20 "$OUT/b.log"; fi
    # the format 8 reader (phase 3) against the byte oracle: golden archives and the attack battery
    if timeout 300 $CC $COMMON $flags -I"$ROOT/src/core" "$ROOT/test/unit/enc_tool.c" "$ROOT/src/core/archiver_enc.c" $srcs -o "$OUT/enc_$name" 2>"$OUT/b.log"; then
        if [ "$oracle_ok" = 1 ]; then
            timeout 900 python3 -I "$ROOT/test/check_enc_reader.py" "$OUT/enc_$name" $QUICK $drv >"$OUT/enc_$name.log" 2>&1; rc=$?
            r=$(tail -2 "$OUT/enc_$name.log" | tr '\n' ' ')
            case "$r" in *" 0 failed"*passed*) [ "$rc" = 0 ] && ok "format 8 reader: $r" || bad "format 8 reader: summary says ok but status $rc";; *) bad "format 8 reader (status $rc): $r"; tail -6 "$OUT/enc_$name.log";; esac
        else echo "  SKIPPED format 8 reader comparison (prerequisites missing)"; fi
    else bad "build of the format 8 reader tool"; head -20 "$OUT/b.log"; fi
    # the format 8 writer (phase 3b) against the byte oracle: every single-volume golden archive byte for byte
    if timeout 300 $CC $COMMON $flags -I"$ROOT/src/core" "$ROOT/test/unit/enc_write_tool.c" "$ROOT/src/core/archiver_enc.c" $srcs -o "$OUT/encw_$name" 2>"$OUT/b.log"; then
        if [ "$oracle_ok" = 1 ]; then
            timeout 900 python3 -I "$ROOT/test/check_enc_writer.py" "$OUT/encw_$name" "$OUT/enc_$name" $QUICK $drv >"$OUT/encw_$name.log" 2>&1; rc=$?
            r=$(tail -2 "$OUT/encw_$name.log" | tr '\n' ' ')
            case "$r" in *" 0 failed"*passed*) [ "$rc" = 0 ] && ok "format 8 writer: $r" || bad "format 8 writer: summary says ok but status $rc";; *) bad "format 8 writer (status $rc): $r"; tail -6 "$OUT/encw_$name.log";; esac
        else echo "  SKIPPED format 8 writer comparison (prerequisites missing)"; fi
    else bad "build of the format 8 writer tool"; head -20 "$OUT/b.log"; fi
}
cd "$ROOT" || exit 1
run_variant native   "-O2 -DBP_CRYPTO_S1"                                                "$BASE $S1SRC" ""
if printf 'int main(void){return 0;}' | $CC -m32 -x c - -o "$OUT/m32probe" 2>/dev/null; then
    run_variant m32 "-O2 -m32 -DBP_CRYPTO_S1" "$BASE $S1SRC" ""
else echo "== variant: m32"; echo "  SKIPPED (no 32-bit libraries: install gcc-multilib)"; skips=1; fi
# LeakSanitizer needs ptrace; where it cannot run (some sandboxes) it ends every process with
# a fatal error, so probe it and, if it is unusable, run the sanitizers without leak detection
# and say so.
SANFLAGS="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DBP_CRYPTO_S1"
printf '#include <stdlib.h>\nint main(void){free(malloc(8));return 0;}\n' > "$OUT/lsan_probe.c"
if $CC -fsanitize=address "$OUT/lsan_probe.c" -o "$OUT/lsan_probe" 2>/dev/null && timeout 60 "$OUT/lsan_probe" >/dev/null 2>&1; then :
else echo "  note: LeakSanitizer cannot run here; the sanitizer variant runs with detect_leaks=0 (leaks are NOT checked)"; ASAN_OPTIONS="detect_leaks=0"; export ASAN_OPTIONS; skips=1; fi
run_variant san      "$SANFLAGS" "$BASE $S1SRC" ""
run_variant s2only   "-O2"                                                               "$BASE"        "--s2-only"
run_variant w16      "-O2 -DBP_ASCON_WORD16 -DBP_CRYPTO_S1"                              "$BASE $S1SRC" ""
run_variant w16short "-O2 -DBP_ASCON_WORD16 -DBP_ASCON_LIMB_SHORT -DBP_CRYPTO_S1"        "$BASE $S1SRC" ""

echo "== differential test: the C89 Ascon (AEAD, XOF, Prf) against ascon-c ref/aead.c, ref prf and the reference-permutation backend"
N=200000; [ "$LONG" = 1 ] && N=10000000
for v in "w32:" "w16:-DBP_ASCON_WORD16" "w16short:-DBP_ASCON_WORD16 -DBP_ASCON_LIMB_SHORT"; do
    vn=${v%%:*}; vf=${v#*:}
    dfail=0
    timeout 300 $CC -std=c99 -O2 -w -I"$C" -I"$C/vendor/ascon-c/ref" -Dbp_xof_init=ref_xof_init -Dbp_xof_absorb=ref_xof_absorb \
        -Dbp_xof_squeeze=ref_xof_squeeze -Dbp_ascon_aead_seal=ref_aead_seal -Dbp_ascon_aead_open=ref_aead_open \
        -c "$C/bp_ascon_ref.c" -o "$OUT/dref.o" 2>"$OUT/d.log" || dfail=1
    timeout 300 $CC -std=c99 -O2 -w -I"$C/vendor/ascon-c/ref" -c "$C/vendor/ascon-c/ref/aead.c" -o "$OUT/daead.o" 2>>"$OUT/d.log" || dfail=1
    timeout 300 $CC -std=c99 -O2 -w -I"$C/vendor/ascon-c/ref_prf" -c "$C/vendor/ascon-c/ref_prf/prf.c" -o "$OUT/dprf.o" 2>>"$OUT/d.log" || dfail=1
    timeout 300 $CC -std=c99 -O2 -w -I"$C" $vf -c "$C/bp_ascon_c89.c" -o "$OUT/dc89_$vn.o" 2>>"$OUT/d.log" || dfail=1
    timeout 300 $CC -std=c99 -O2 -w -I"$C" -c "$C/bp_cutil.c" -o "$OUT/dcutil.o" 2>>"$OUT/d.log" || dfail=1
    timeout 300 $CC -std=c99 -O2 -w -I"$C" -c "$ROOT/test/unit/ascon_diff.c" -o "$OUT/ddiff.o" 2>>"$OUT/d.log" || dfail=1
    timeout 300 $CC -o "$OUT/ascon_diff_$vn" "$OUT/ddiff.o" "$OUT/dc89_$vn.o" "$OUT/dref.o" "$OUT/daead.o" "$OUT/dprf.o" "$OUT/dcutil.o" 2>>"$OUT/d.log" || dfail=1
    if [ "$dfail" = 1 ]; then bad "differential build ($vn)"; head -10 "$OUT/d.log"; continue; fi
    timeout 1800 "$OUT/ascon_diff_$vn" "$N" >"$OUT/diff_$vn.log" 2>&1; rc=$?
    r=$(tail -1 "$OUT/diff_$vn.log")
    case "$r" in *" 0 failed") [ "$rc" = 0 ] && ok "$vn: $r" || bad "$vn: status $rc";; *) bad "$vn (status $rc): $r";; esac
done

echo "== 16-bit smoke: compile-only with Open Watcom wcc (DOS, compact model, -0), not run"
WCC=${WCC16:-/opt/watcom/binl64/wcc}
if [ -x "$WCC" ]; then
    wfail=0
    for f in bp_cutil bp_crypto bp_entropy bp_ascon_c89 bp_password; do
        for extra in "" "-DBP_CRYPTO_TESTING" "-DBP_ASCON_WORD16"; do
            if WATCOM=/opt/watcom INCLUDE=/opt/watcom/h timeout 120 "$WCC" -bt=dos -mc -0 -za -os -zm -w4 -we -wcd=202 \
                 -DSIZEOF_INT=2 -DSIZEOF_LONG=4 $extra -I"$C" -fo="$OUT/w16_$f.obj" "$C/$f.c" >"$OUT/w16.log" 2>&1; then :
            else wfail=1; echo "  wcc failed on $f $extra"; cat "$OUT/w16.log" | head -10; fi
        done
    done
    for extra in "" "-DBP_CRYPTO_TESTING"; do
        if WATCOM=/opt/watcom INCLUDE=/opt/watcom/h timeout 120 "$WCC" -bt=dos -mc -0 -za -os -zm -w4 -we -wcd=202 \
             -DSIZEOF_INT=2 -DSIZEOF_LONG=4 $extra -I"$ROOT/src/core" -I"$C" -fo="$OUT/w16_enc.obj" "$ROOT/src/core/archiver_enc.c" >"$OUT/w16.log" 2>&1; then :
        else wfail=1; echo "  wcc failed on archiver_enc.c $extra"; head -20 "$OUT/w16.log"; fi
    done
    [ "$wfail" = 0 ] && ok "the five C89 files and archiver_enc.c compile with wcc -bt=dos -mc -0 -za (warnings are errors)" || bad "16-bit compile"
else echo "  SKIPPED ($WCC not found): no 16-bit compiler was run"; skips=1; fi

echo "== constant time (valgrind secret-taint)"
if command -v valgrind >/dev/null 2>&1 && [ -f /usr/include/valgrind/memcheck.h ]; then
    if timeout 300 $CC $COMMON -O1 -g -DBP_CRYPTO_S1 "$ROOT/test/unit/ctgrind_crypto.c" $BASE $S1SRC -o "$OUT/ctgrind" 2>"$OUT/b.log"; then
        if timeout 600 valgrind --error-exitcode=9 -q "$OUT/ctgrind" >"$OUT/ct.log" 2>&1; then ok "no secret-dependent branch or index (compare, derive, seal; both suites)"
        else bad "valgrind reported a secret-dependent branch"; head -20 "$OUT/ct.log"; fi
    else bad "ctgrind build"; head -20 "$OUT/b.log"; fi
else echo "  SKIPPED (valgrind or valgrind/memcheck.h not installed): the constant-time check did not run"; skips=1; fi

echo "== format 8 byte oracle (phase 2): round trips, golden archives, tamper cases, every sealed frame against the C layer"
if [ "$oracle_ok" = 1 ]; then
    timeout 900 python3 -I "$ROOT/test/check_bp8_bytes.py" "$OUT/tool_native" $QUICK >"$OUT/bp8_bytes.log" 2>&1; rc=$?
    r=$(tail -2 "$OUT/bp8_bytes.log" | tr '\n' ' ')
    case "$r" in *" 0 failed"*passed*) [ "$rc" = 0 ] && ok "$r" || bad "bp8 byte oracle: summary says ok but status $rc";; *) bad "bp8 byte oracle (status $rc): $r"; tail -8 "$OUT/bp8_bytes.log";; esac
else echo "  SKIPPED (python 'cryptography' or openssl ARGON2ID missing)"; skips=1; fi

echo "== compressed entries: the C writer and reader built with the codecs (BoltLite, BoltLZ), round trip"
CODECSRC="$ROOT/src/core/archiver.c $ROOT/src/core/compress.c $ROOT/src/core/boltlite.c $ROOT/src/core/fluff.c $ROOT/src/core/bp_codepage.c $ROOT/src/core/boltlz.c"
if [ "$oracle_ok" = 1 ]; then
    for v in native san; do
        if [ "$v" = native ]; then vflags="-O2 -DBP_CRYPTO_S1"; else vflags="$SANFLAGS"; fi
        if timeout 600 $CC -std=c99 -w $vflags -DBP_CRYPTO_TESTING -DBP_ENC_CODECS -I"$ROOT/src/core" -I"$C" -I"$C/vendor/ascon-c/ref" "$ROOT/test/unit/enc_write_tool.c" "$ROOT/src/core/archiver_enc.c" $CODECSRC $BASE $S1SRC -o "$OUT/encw_codecs_$v" 2>"$OUT/b.log" &&
           timeout 600 $CC -std=c99 -w $vflags -DBP_CRYPTO_TESTING -DBP_ENC_CODECS -I"$ROOT/src/core" -I"$C" -I"$C/vendor/ascon-c/ref" "$ROOT/test/unit/enc_tool.c" "$ROOT/src/core/archiver_enc.c" $CODECSRC $BASE $S1SRC -o "$OUT/enc_codecs_$v" 2>>"$OUT/b.log"; then
            timeout 900 python3 -I "$ROOT/test/check_enc_roundtrip.py" "$OUT/encw_codecs_$v" "$OUT/enc_codecs_$v" >"$OUT/roundtrip_$v.log" 2>&1; rc=$?
            r=$(tail -2 "$OUT/roundtrip_$v.log" | tr '\n' ' ')
            case "$r" in *" 0 failed"*passed*) [ "$rc" = 0 ] && ok "$v: $r" || bad "round trip ($v): summary says ok but status $rc";; *) bad "round trip ($v) (status $rc): $r"; tail -6 "$OUT/roundtrip_$v.log";; esac
        else bad "build of the codec-enabled tools ($v)"; head -20 "$OUT/b.log"; fi
        # the writer never asks its input for more than a block holds, even for a file of 4 GiB or more (a heap overflow once)
        if timeout 600 $CC -std=c99 -w $vflags -DBP_CRYPTO_TESTING -DBP_ENC_CODECS -I"$ROOT/src/core" -I"$C" -I"$C/vendor/ascon-c/ref" "$ROOT/test/unit/test_enc_bigread.c" "$ROOT/src/core/archiver_enc.c" $CODECSRC $BASE $S1SRC -o "$OUT/bigread_$v" 2>"$OUT/b.log" &&
           timeout 300 "$OUT/bigread_$v" >"$OUT/bigread_$v.log" 2>&1; then ok "$v: $(tail -1 "$OUT/bigread_$v.log")"
        else bad "large-file read size ($v)"; head -10 "$OUT/b.log"; tail -5 "$OUT/bigread_$v.log"; fi
        # the dispatcher between format 7 and format 8 (archive_any.c), with the format 7 reader alongside
        if timeout 600 $CC -std=c99 -w $vflags -DBP_CRYPTO_TESTING -DBP_ENC_CODECS -DENC_TOOL_ANY -I"$ROOT/src/core" -I"$C" -I"$C/vendor/ascon-c/ref" \
               "$ROOT/test/unit/enc_tool.c" "$ROOT/src/core/archive_any.c" "$ROOT/src/core/archiver_enc.c" $CODECSRC $BASE $S1SRC -o "$OUT/enc_any_$v" 2>"$OUT/b.log"; then
            timeout 900 python3 -I "$ROOT/test/check_any_dispatch.py" "$OUT/enc_any_$v" "$OUT/encw_codecs_$v" >"$OUT/any_$v.log" 2>&1; rc=$?
            r=$(tail -2 "$OUT/any_$v.log" | tr '\n' ' ')
            case "$r" in *" 0 failed"*passed*) [ "$rc" = 0 ] && ok "$v: $r" || bad "dispatcher ($v): summary says ok but status $rc";; *) bad "dispatcher ($v) (status $rc): $r"; tail -6 "$OUT/any_$v.log";; esac
        else bad "build of the dispatcher tool ($v)"; head -20 "$OUT/b.log"; fi
    done
else echo "  SKIPPED (prerequisites missing)"; skips=1; fi

echo "== password rules (draft 5.1a): reference, pinned NFC table and vectors"
if python3 -I test/check_password.py > "$OUT/password.log" 2>&1; then ok "$(tail -1 "$OUT/password.log") ($(grep -E '^vectors' "$OUT/password.log"))"; else cat "$OUT/password.log"; bad "password rules check"; fi

if [ "$fail" != 0 ]; then echo "crypto-test: FAILED"; elif [ "$skips" != 0 ]; then echo "crypto-test: passed, with SKIPPED checks (see above)"; else echo "crypto-test: all passed"; fi
exit $fail
