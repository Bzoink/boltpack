#!/bin/sh
# The encrypting Windows CLI (make win64-exe ENABLE_ENCRYPTION=1) under Wine: the checks of check_enc_cli.py run through a
# wrapper script.  Experimental; never run on real Windows.  --windows skips what is Unix only (the pseudo-terminal prompt,
# descriptors, file modes) and says so.
#
# usage: sh test/run_win_enc_test.sh BITS WINE_COMMAND      (BITS is 32 or 64)
set -e
bits=$1
wine=$2
root=$(cd "$(dirname "$0")/.." && pwd)
dir=$root/build/win$bits
exe=$dir/boltpack.exe
prefix=$dir/wineprefix-enc
[ -f "$exe" ] || { echo "run: make win${bits}-exe ENABLE_ENCRYPTION=1 first"; exit 2; }
[ -x "$root/build/linux-plain/boltpack" ] || { echo "run: make enc-cli-test first (it builds the plain Linux CLI used for comparison)"; exit 2; }
if [ ! -d "$prefix" ]; then
    WINEPREFIX=$prefix WINEARCH=win$bits WINEDEBUG=-all wineboot -i >/dev/null 2>&1
fi
wrapper=$dir/boltpack-wine.sh
{
    echo '#!/bin/sh'
    echo "WINEPREFIX='$prefix' WINEDEBUG=-all LC_ALL=C.UTF-8 exec $wine '$exe' \"\$@\""
} > "$wrapper"
chmod +x "$wrapper"
exec python3 -I "$root/test/check_enc_cli.py" --windows --linux-enc "$root/build/linux-enc/boltpack" "$wrapper" "$root/build/linux-plain/boltpack"
