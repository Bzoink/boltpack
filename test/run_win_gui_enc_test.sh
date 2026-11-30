#!/bin/sh
# The worker code of the encrypting Windows FLTK GUI (make ENABLE_ENCRYPTION=1 win64-fltk-gui-enc-fixture) under Wine, with the
# headless checks of check_linux_gui_enc.py.  The dialogs cannot be shown under Wine here and have never been shown.
#
# usage: sh test/run_win_gui_enc_test.sh WINE_COMMAND
set -e
wine=${1:-wine}
root=$(cd "$(dirname "$0")/.." && pwd)
dir=$root/build/win64-fltk-gui-enc
prefix=$root/build/win64/wineprefix-enc
[ -f "$dir/enc-fixture.exe" ] || { echo "run: make ENABLE_ENCRYPTION=1 win64-fltk-gui win64-fltk-gui-enc-fixture first"; exit 2; }
[ -x "$root/build/linux-enc/boltpack" ] || { echo "run: make enc-cli-test first"; exit 2; }
if [ ! -d "$prefix" ]; then
    WINEPREFIX=$prefix WINEARCH=win64 WINEDEBUG=-all wineboot -i >/dev/null 2>&1
fi
wrapper=$dir/enc-fixture-wine.sh
{
    echo '#!/bin/sh'
    echo "WINEPREFIX='$prefix' WINEDEBUG=-all LC_ALL=C.UTF-8 exec $wine '$dir/enc-fixture.exe' \"\$@\""
} > "$wrapper"
chmod +x "$wrapper"
exec python3 -I "$root/test/check_linux_gui_enc.py" --windows --fixture "$wrapper" --gui /nonexistent --cli "$root/build/linux-enc/boltpack" --no-gui
