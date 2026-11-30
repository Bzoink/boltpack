#!/usr/bin/env python3
"""The encrypting Linux FLTK GUI (make ENABLE_ENCRYPTION=1 linux-gui).

Part 1, no display: test/linux_gui_enc_fixture.cpp runs the GUI's own list, validate, extract and create worker code with a preset
secret, and the command line checks what it wrote and writes what it reads (a non-ASCII password, a key file, wrong secrets).
Part 2, under Xvfb with xdotool (skipped, and said so, if either is missing): the Create dialog with Encrypt ticked and the password
typed twice, then opening an encrypted archive with a wrong and a right password and extracting it, checked on disk.

usage: check_linux_gui_enc.py --fixture BIN --gui BIN --cli BIN
"""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

PW = "pässwörd-東京"
FAILED = 0
CHECKS = 0
KEYS_ONLY = "--keys-only" in sys.argv    # the retro GUIs have the key-file suite only: no password archives
NO_NETX = "--no-netx" in sys.argv       # the macOS GUI core tool has no network receive entry
WINDOWS = "--windows" in sys.argv       # the fixture is the Windows GUI's, run under Wine: extraction may report a partial result


def check(name, ok, detail=""):
    global FAILED, CHECKS
    CHECKS += 1
    if ok:
        print("  ok    " + name)
    else:
        FAILED += 1
        print("  FAIL  " + name + (": " + str(detail)[:500] if detail else ""))


def run(cmd, **kw):
    r = subprocess.run(cmd, capture_output=True, timeout=300, **kw)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


SCRIPT_CREATE = r'''set -eu
"$1" &
gui_pid=$!
trap 'kill "$gui_pid" 2>/dev/null || true' EXIT
main=$(xdotool search --sync --onlyvisible --name '^BoltPack$' | head -1)
choose_path() {
    title=$1
    path=$2
    dialog=$(xdotool search --sync --onlyvisible --name "^$title$" | head -1)
    xdotool windowfocus --sync "$dialog"
    xdotool key ctrl+l
    sleep 0.3
    xdotool type --clearmodifiers "$path"
    xdotool key Return
    sleep 0.5
    eval "$(xdotool getwindowgeometry --shell "$dialog")"
    xdotool mousemove --window "$dialog" "$((WIDTH - 55))" \
        "$((HEIGHT - 28))" click 1
}
xdotool windowfocus --sync "$main"
xdotool key --window "$main" ctrl+n
create_dialog=$(xdotool search --sync --onlyvisible --name '^Create Archive$' | head -1)
eval "$(xdotool getwindowgeometry --shell "$create_dialog")"
# the Encrypt check box (the Encryption section is the last above the buttons)
xdotool mousemove --window "$create_dialog" 30 "$((HEIGHT - 119))" click 1
sleep 0.3
xdotool mousemove --window "$create_dialog" 105 "$((HEIGHT - 24))" click 1
choice=$(xdotool search --sync --onlyvisible --name '^$' | tail -1)
xdotool windowfocus --sync "$choice"
xdotool key Tab Tab Return
choose_path 'Select files to archive' "$2"
choose_path 'Save archive as' "$3/gui-enc"
pwd_dialog=$(xdotool search --sync --onlyvisible --name '^BoltPack - new password$' | head -1)
xdotool windowfocus --sync "$pwd_dialog"
sleep 0.3
xdotool type --clearmodifiers "$4"
xdotool key Tab
xdotool type --clearmodifiers "$4"
xdotool key Return
for attempt in $(seq 1 200); do
    test -s "$3/gui-enc.blt" && break
    sleep 0.1
done
test -s "$3/gui-enc.blt"
sleep 1
kill -TERM "$gui_pid"
trap - EXIT
wait "$gui_pid" >/dev/null 2>&1 || true
'''

SCRIPT_OPEN = r'''set -eu
"$1" "$2" &
gui_pid=$!
trap 'kill "$gui_pid" 2>/dev/null || true' EXIT
choose_path() {
    title=$1
    path=$2
    dialog=$(xdotool search --sync --onlyvisible --name "^$title$" | head -1)
    xdotool windowfocus --sync "$dialog"
    xdotool key ctrl+l
    sleep 0.3
    xdotool type --clearmodifiers "$path"
    xdotool key Return
    sleep 0.5
    eval "$(xdotool getwindowgeometry --shell "$dialog")"
    xdotool mousemove --window "$dialog" "$((WIDTH - 55))" \
        "$((HEIGHT - 28))" click 1
}
# the password dialog opens before the main window is shown: a wrong password first, then the right one
pwd_dialog=$(xdotool search --sync --onlyvisible --name '^BoltPack - password$' | head -1)
xdotool windowfocus --sync "$pwd_dialog"
sleep 0.3
xdotool type --clearmodifiers "not-the-password"
xdotool key Return
sleep 1.5
pwd_dialog=$(xdotool search --sync --onlyvisible --name '^BoltPack - password$' | head -1)
xdotool windowfocus --sync "$pwd_dialog"
sleep 0.3
xdotool type --clearmodifiers "$4"
xdotool key Return
main=$(xdotool search --sync --onlyvisible --name '^BoltPack$' | head -1)
sleep 1
xdotool windowfocus --sync "$main"
xdotool key --window "$main" ctrl+e
choose_path 'Select destination folder' "$3"
for attempt in $(seq 1 200); do
    test -s "$5" && break
    sleep 0.1
done
test -s "$5"
# the "extraction complete" message: dismiss it
sleep 1
xdotool key Return
sleep 1
# open a second encrypted archive and cancel its password dialog: the first stays open WITH its password
main=$(xdotool search --sync --onlyvisible --name '^BoltPack$' | head -1)
xdotool windowfocus --sync "$main"
xdotool key --window "$main" ctrl+o
choose_path 'Open BoltPack Archive' "$6"
pwd_dialog=$(xdotool search --sync --onlyvisible --name '^BoltPack - password$' | head -1)
xdotool windowfocus --sync "$pwd_dialog"
sleep 0.5
xdotool key Escape
sleep 1
main=$(xdotool search --sync --onlyvisible --name '^BoltPack$' | head -1)
xdotool windowfocus --sync "$main"
xdotool key --window "$main" ctrl+e
choose_path 'Select destination folder' "$7"
for attempt in $(seq 1 200); do
    test -s "$7/a.bin" && break
    sleep 0.1
done
test -s "$7/a.bin"
sleep 1
kill -TERM "$gui_pid"
trap - EXIT
wait "$gui_pid" >/dev/null 2>&1 || true
'''


def part1(fixture, cli, root):
    src = root / "src"
    src.mkdir()
    data = os.urandom(3000) + (b"fixture text, repeated. " * 9000)
    (src / "a.bin").write_bytes(data)
    pwf = root / "pw.txt"
    pwf.write_bytes(PW.encode("utf-8"))                       # the typed text, no line ending
    pwf_nl = root / "pw_nl.txt"
    pwf_nl.write_bytes((PW + "\n").encode("utf-8"))           # for the command line's password file
    keyf = root / "key.hex"
    keyf.write_text(os.urandom(32).hex() + "\n")
    wrongf = root / "wrong.txt"
    wrongf.write_bytes(b"not the password")

    for kind, secret, cli_secret in (("pw", pwf, ["--password-file", str(pwf_nl)]), ("key", keyf, ["--key-file", str(keyf)])):
        if KEYS_ONLY and kind == "pw":
            continue
        for method, mname in ((0, "stored"), (2, "BoltLZ"), (3, "Fluff")):
            arc = root / ("fx-%s-%d.bolt" % (kind, method))
            rc, out, err = run([str(fixture), "create", str(arc), str(src / "a.bin"), kind, str(secret), str(method)])
            check("the GUI creates an encrypted archive (%s, %s)" % (kind, mname), rc == 0 and arc.is_file(), out + err)
            if rc != 0:
                continue
            check("... it is format 8", arc.read_bytes()[4:6] == b"\x08\x00")
            rc, out, err = run([str(cli), "test"] + cli_secret + [str(arc)])
            check("... the command line verifies it (%s, %s)" % (kind, mname), rc == 0, out + err)
            outd = root / ("cli-x-%s-%d" % (kind, method))
            outd.mkdir()
            rc, out, err = run([str(cli), "extract"] + cli_secret + ["-o", str(outd), str(arc)])
            check("... and extracts identical bytes (%s, %s)" % (kind, mname), rc in (0, 1) and (outd / "a.bin").is_file() and
                  (outd / "a.bin").read_bytes() == data, out + err)

    # an archive made by the command line, read by the GUI's code
    for kind, secret, make in (("pw", pwf, ["--encrypt", "--kdf-profile", "fast", "--password-file", str(pwf_nl)]),
                               ("key", keyf, ["--encrypt", "--key-file", str(keyf)])):
        if KEYS_ONLY and kind == "pw":
            continue
        arc = root / ("cli-%s.bolt" % kind)
        rc, out, err = run([str(cli), "create"] + make + [str(arc), "a.bin"], cwd=src)
        check("(setup) the command line makes a %s archive" % kind, rc == 0, out + err)
        rc, out, err = run([str(fixture), "list", str(arc), kind, str(secret)])
        check("the GUI lists a command-line %s archive" % kind, rc == 0 and "entry a.bin %d" % len(data) in out, out + err)
        rc, out, err = run([str(fixture), "test", str(arc), kind, str(secret)])
        check("the GUI validates it (%s)" % kind, rc == 0, out + err)
        rc, out, err = run([str(fixture), "info", str(arc), kind, str(secret)])
        crc, cout, cerr = run([str(cli), "info"] + (["--password-file", str(pwf_nl)] if kind == "pw" else ["--key-file", str(keyf)]) + [str(arc)])
        check("the Information dialog's data (gui_info) is the command line's (%s)" % kind,
              rc == 0 and crc == 0 and "version=8 entries=1 dirs=0 sidecars=0 orig=%d" % len(data) in out and "Format version: 8" in cout and
              "Entries:        1 (1 file, 0 directories)" in cout, out + cout + err)
        if not NO_NETX:
            outn = root / ("gui-net-" + kind)
            outn.mkdir()
            rc, out, err = run([str(fixture), "netx", str(arc), str(outn), kind, str(secret)])
            check("the network receive entry refuses an encrypted archive even when the open archive's secret would fit (%s)" % kind,
                  rc == 1 and "result: -18" in err and not any(outn.iterdir()), out + err)
        outd = root / ("gui-x-" + kind)
        outd.mkdir()
        rc, out, err = run([str(fixture), "x", str(arc), str(outd), kind, str(secret)])
        check("the GUI extracts identical bytes (%s)" % kind, (rc == 0 or (WINDOWS and rc == 1)) and (outd / "a.bin").read_bytes() == data, out + err)
        wrong = wrongf if kind == "pw" else keyf
        if kind == "key":
            wrong = root / "otherkey.hex"
            wrong.write_text(os.urandom(32).hex() + "\n")
        rc, out, err = run([str(fixture), "list", str(arc), kind, str(wrong)])
        check("a wrong %s is refused (BP_ERR_PASSWORD)" % kind, rc == 1 and "entry" not in out, out + err)
        outw = root / ("gui-xw-" + kind)
        outw.mkdir()
        rc, out, err = run([str(fixture), "x", str(arc), str(outw), kind, str(wrong)])
        check("... and nothing is extracted with it (%s)" % kind, rc == 1 and not any(outw.iterdir()), out + err)
    plain = root / "plain.bolt"
    rc, out, err = run([str(cli), "create", str(plain), "a.bin"], cwd=src)
    rc, out, err = run([str(fixture), "list", str(plain), "key" if KEYS_ONLY else "pw", str(keyf if KEYS_ONLY else pwf)])
    check("a plain archive is listed by the same code without using the secret", rc == 0 and "entry a.bin" in out, out + err)
    return data


def part2(gui, cli, root, data):
    for tool in ("xvfb-run", "xdotool"):
        if shutil.which(tool) is None:
            print("SKIPPED: %s is not installed, the dialogs were not driven" % tool)
            return
    env = dict(os.environ)
    env.setdefault("LIBGL_ALWAYS_SOFTWARE", "1")
    cfg = root / "config"
    (cfg / "boltpack").mkdir(parents=True)
    (cfg / "boltpack" / "gui.conf").write_text("method=2\nlevel=1\ninterchange_profile=0\ntarget_profile=0\ntarget_auto_rename=0\n"
                                                "enc_kind=0\nenc_profile=0\n", encoding="ascii")
    env["XDG_CONFIG_HOME"] = str(cfg)
    gsrc = root / "gui-source.txt"
    gtext = b"created through the dialogs\n" * 400
    gsrc.write_bytes(gtext)
    outd = root / "gui-out"
    outd.mkdir()
    secret = "gui-pass-123"
    base = ["xvfb-run", "-a", "-s", "-screen 0 1280x1024x24", "sh", "-c"]
    r = subprocess.run(base + [SCRIPT_CREATE, "gui-enc-test", str(gui), str(gsrc), str(outd), secret], env=env, capture_output=True, timeout=240)
    arc = outd / "gui-enc.blt"
    check("the Create dialog with Encrypt ticked makes an archive", r.returncode == 0 and arc.is_file(), r.stderr.decode("utf-8", "replace")[-400:])
    if not arc.is_file():
        return
    check("... it is a format 8 archive", arc.read_bytes()[4:6] == b"\x08\x00")
    pwf = root / "gui-pw.txt"
    pwf.write_text(secret + "\n")
    rc, out, err = run([str(cli), "test", "--password-file", str(pwf), str(arc)])
    check("... the command line verifies it with the typed password", rc == 0, out + err)
    xo = root / "gui-cli-x"
    xo.mkdir()
    rc, out, err = run([str(cli), "extract", "--password-file", str(pwf), "-o", str(xo), str(arc)])
    check("... and extracts the same bytes", rc in (0, 1) and (xo / "gui-source.txt").read_bytes() == gtext, out + err)
    saved = (cfg / "boltpack" / "gui.conf").read_text()
    check("the settings file keeps the kind and strength but not whether to encrypt", "enc_kind=0" in saved and "enc_profile=0" in saved and "encrypt=" not in saved, saved)
    check("no password is written to the settings file", secret not in saved)

    # open an encrypted archive made by the command line: wrong password, then the right one, then Extract All
    cliarc = root / "cli-open.bolt"
    rc, out, err = run([str(cli), "create", "--encrypt", "--kdf-profile", "fast", "--password-file", str(pwf), str(cliarc), "a.bin"], cwd=root / "src")
    dest = root / "gui-extract"
    dest.mkdir()
    other = root / "cli-other.bolt"
    otherpw = root / "other-pw.txt"
    otherpw.write_text("a-different-password\n")
    rc, out, err = run([str(cli), "create", "--encrypt", "--kdf-profile", "fast", "--password-file", str(otherpw), str(other), "a.bin"], cwd=root / "src")
    dest2 = root / "gui-extract2"
    dest2.mkdir()
    r = subprocess.run(base + [SCRIPT_OPEN, "gui-enc-open", str(gui), str(cliarc), str(dest), secret, str(dest / "a.bin"), str(other), str(dest2)], env=env,
                       capture_output=True, timeout=300)
    check("opening an encrypted archive asks for the password (a wrong one, then the right one) and Extract All writes the file",
          (dest / "a.bin").is_file() and (dest / "a.bin").read_bytes() == data, r.stderr.decode("utf-8", "replace")[-400:])
    check("after a second archive's password dialog is cancelled the first is still open with its password (Extract All still works)",
          r.returncode == 0 and (dest2 / "a.bin").is_file() and (dest2 / "a.bin").read_bytes() == data, r.stderr.decode("utf-8", "replace")[-400:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--fixture", type=pathlib.Path, required=True)
    ap.add_argument("--gui", type=pathlib.Path, required=True)
    ap.add_argument("--cli", type=pathlib.Path, required=True)
    ap.add_argument("--no-gui", action="store_true", help="only the part that needs no display")
    ap.add_argument("--windows", action="store_true", help="the fixture is the Windows GUI's, run under Wine")
    ap.add_argument("--keys-only", action="store_true", help="the fixture has the key-file suite only (the Amiga and Atari GUIs' core)")
    ap.add_argument("--no-netx", action="store_true", help="the fixture has no network receive entry (the macOS GUI core tool)")
    a = ap.parse_args()
    fixture, gui, cli = a.fixture.resolve(), a.gui.resolve(), a.cli.resolve()
    root = pathlib.Path(tempfile.mkdtemp(prefix="bpguienc-"))
    try:
        data = part1(fixture, cli, root)
        if not a.no_gui:
            part2(gui, cli, root, data)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print("check_linux_gui_enc: %d checks, %d failed" % (CHECKS, FAILED))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
