#!/usr/bin/env python3
"""The encrypting Atari GEM GUI (make ENABLE_ENCRYPTION=1 atari-gui) driven in Hatari with hconsole key presses, like the other
check_hatari_gui_*.py tests: open an encrypted archive made by the Linux program (the key file selector appears), extract it, then
make an encrypted archive with the GUI (Encrypt on with Ctrl+K, the key file selector, the file of random bytes) and check it with
the Linux program.  Experimental; the timing is Hatari's (TOS 1.62, STE).

usage: check_hatari_gui_enc.py --tos TOS162 --gui-prg build/atari-enc/boltpack.prg --linux-cli build/linux-enc/boltpack
"""
import argparse
import os
import random
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CHECKS = 0
FAILED = 0


def check(name, ok, detail=""):
    global CHECKS, FAILED
    CHECKS += 1
    if ok:
        print("  ok    " + name)
    else:
        FAILED += 1
        print("  FAIL  " + name + (": " + str(detail)[:300] if detail else ""))


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--tos", type=Path, required=True)
    ap.add_argument("--hatari", default="hatari")
    ap.add_argument("--hconsole", type=Path, default=Path("/usr/share/hatari/hconsole/hconsole.py"))
    ap.add_argument("--gui-prg", type=Path, default=ROOT / "build/atari-enc/boltpack.prg")
    ap.add_argument("--linux-cli", type=Path, required=True)
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    linux = str(a.linux_cli.resolve())
    root = Path(tempfile.mkdtemp(prefix="atari-gui-enc-"))
    host = root / "host"
    host.mkdir()
    try:
        shutil.copy2(a.gui_prg.resolve(strict=True), host / "BOLTPACK.PRG")
        rnd = random.Random(9)
        data = bytes(rnd.getrandbits(8) for _ in range(5000)) + b"atari gui encrypted text. " * 300
        (host / "IN.BIN").write_bytes(data)
        (host / "ENT.BIN").write_bytes(bytes(rnd.getrandbits(8) for _ in range(128)))
        (host / "KEY.HEX").write_text(os.urandom(32).hex() + "\n")
        (host / "OUT").mkdir()
        (host / "OUT2").mkdir()
        r = subprocess.run([linux, "create", "--encrypt", "--key-file", "KEY.HEX", "CLI.BLT", "IN.BIN"], cwd=host, capture_output=True, text=True)
        check("(setup) the Linux program makes a key archive", r.returncode == 0, r.stderr)
        script = root / "HCONSOLE.TXT"
        script.write_text("\n".join((
            "sleep 20",
            # open: the file selector, then the key file selector
            "keydown 29", "keypress o", "keyup 29", "sleep 3",
            "text CLI.BLT", "keypress 28", "sleep 4",
            "text KEY.HEX", "keypress 28", "sleep 6",
            "screenshot",
            # extract into OUT
            "keydown 29", "keypress e", "keyup 29", "sleep 3",
            "text OUT", "keypress 28", "sleep 25",
            "screenshot",
            "keypress 28", "sleep 2",                 # dismiss the "extraction complete" alert, if shown
            # encrypt on; a Create that stops early (the "key file" is not one) must leave the open archive's key alone
            "keydown 29", "keypress k", "keyup 29", "sleep 1",
            "keydown 29", "keypress n", "keyup 29", "sleep 4",
            "text IN.BIN", "keypress 28", "sleep 3",
            "keypress 28", "sleep 4",                 # Create is the alert's default
            "text IN.BIN", "keypress 28", "sleep 4",  # not a key file
            "keypress 28", "sleep 3",                 # the alert that says so
            "keydown 29", "keypress e", "keyup 29", "sleep 3",   # the open archive still extracts
            "text OUT2", "keypress 28", "sleep 25",
            "screenshot",
            "keypress 28", "sleep 2",
            # create from IN.BIN: file selector, 'create' alert, key file, random bytes, save name
            "keydown 29", "keypress n", "keyup 29", "sleep 4",
            "text IN.BIN", "keypress 28", "sleep 3",
            "keypress 28", "sleep 4",                 # Create is the alert's default
            "text KEY.HEX", "keypress 28", "sleep 4",
            "keypress 28", "sleep 3",                 # the alert that asks for random bytes
            "text ENT.BIN", "keypress 28", "sleep 4",
            "keypress 28", "sleep 40",                # accept the default ARCHIVE.BLT
            "screenshot",
            "keypress 28", "sleep 2",
            "quit", "")), encoding="ascii")
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
        cmd = [sys.executable, str(a.hconsole.resolve(strict=True)), str(script), "--exit", "--", "--machine", "ste", "--tos", str(a.tos),
               "--sound", "off", "--confirm-quit", "off", "--fast-forward", "on", "--fast-boot", "on", "--memsize", "14",
               "--harddrive", str(host), "--auto", r"C:\BOLTPACK.PRG"]
        r = subprocess.run(cmd, cwd=root, env=env, capture_output=True, text=True, timeout=900)
        (root / "hatari.log").write_text(r.stdout + r.stderr)
        check("Hatari ran the script", r.returncode == 0, r.stderr[-300:])
        got = [p for p in (host / "OUT").iterdir() if p.name.upper() == "IN.BIN"]
        check("the GUI asked for the key file and extracted the Linux archive: identical bytes", bool(got) and got[0].read_bytes() == data)
        got2 = [p for p in (host / "OUT2").iterdir() if p.name.upper() == "IN.BIN"]
        check("a Create that stopped early left the open archive's key alone: it still extracts", bool(got2) and got2[0].read_bytes() == data)
        made = [p for p in host.iterdir() if p.name.upper() == "ARCHIVE.BLT"]
        check("the GUI made an encrypted archive", bool(made) and made[0].stat().st_size > 100)
        if made:
            check("... it is format 8", made[0].read_bytes()[4:6] == b"\x08\x00")
            r = subprocess.run([linux, "test", "--key-file", "KEY.HEX", made[0].name], cwd=host, capture_output=True, text=True)
            check("... the Linux program verifies it with the key file", r.returncode == 0, r.stdout + r.stderr)
            xd = root / "lx"
            xd.mkdir()
            r = subprocess.run([linux, "extract", "--key-file", "KEY.HEX", "-o", str(xd), made[0].name], cwd=host, capture_output=True, text=True)
            names = [p for p in xd.iterdir()]
            check("... and extracts identical bytes", r.returncode in (0, 1) and any(p.read_bytes() == data for p in names if p.is_file()), r.stderr)
    finally:
        if a.keep:
            print("kept:", root)
        else:
            shutil.rmtree(root, ignore_errors=True)
    print("check_hatari_gui_enc: %d checks, %d failed" % (CHECKS, FAILED))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
