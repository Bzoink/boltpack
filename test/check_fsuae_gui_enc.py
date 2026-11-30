#!/usr/bin/env python3
"""The encrypting Amiga GUI (make ENABLE_ENCRYPTION=1 amiga-gui) driven in FS-UAE (Kickstart 2.04, Workbench) with xdotool key
presses and mouse movements on a private Xvfb display: the Right-Amiga shortcuts of the menus (FS-UAE maps Right Amiga to the host's
right Super key), the ASL file requesters, and the pointer for the one menu without a usable shortcut.  It opens an encrypted archive
made by the Linux program (a wrong key file is refused, then the right one is chosen), extracts it, and makes an encrypted archive
(Encrypt on with Right-Amiga K, the key file, the file of random bytes the machine has to be given), which the Linux program then
checks.  Experimental; the timing is the emulator's.  Needs FS-UAE, Xvfb, xdotool, Pillow (screenshots, kept with --keep) and xdftool.

usage: check_fsuae_gui_enc.py --rom KICK204 --workbench WB204.adf --gui build/amiga-enc/boltpack-gui --linux-cli build/linux-enc/boltpack
"""
import argparse
import os
import random
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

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


def free_display():
    for n in range(90, 140):
        if not Path("/tmp/.X11-unix/X%d" % n).exists() and not Path("/tmp/.X%d-lock" % n).exists():
            return ":%d" % n
    raise RuntimeError("no free X display")


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--rom", type=Path, required=True)
    ap.add_argument("--workbench", type=Path, required=True)
    ap.add_argument("--gui", type=Path, required=True)
    ap.add_argument("--linux-cli", type=Path, required=True)
    ap.add_argument("--xdftool", default="xdftool")
    ap.add_argument("--fs-uae", default="fs-uae")
    ap.add_argument("--keep", action="store_true", help="keep the files and screenshots")
    a = ap.parse_args()
    for tool in ("Xvfb", "xdotool", a.fs_uae):
        if shutil.which(tool) is None:
            print("SKIPPED: %s is not installed" % tool)
            return 0
    try:
        from PIL import ImageGrab
    except ImportError:
        print("SKIPPED: Pillow is not installed")
        return 0
    xdftool = shutil.which(a.xdftool) or a.xdftool
    linux = str(a.linux_cli.resolve())
    root = Path(tempfile.mkdtemp(prefix="amiga-gui-enc-"))
    drive = root / "drive"
    drive.mkdir()
    xv = guest = None
    try:
        shutil.copy(a.gui.resolve(strict=True), drive / "boltpack-gui")
        rnd = random.Random(3)
        data = bytes(rnd.getrandbits(8) for _ in range(5000)) + b"amiga gui text. " * 300
        (drive / "IN.BIN").write_bytes(data)
        (drive / "SRC.BIN").write_bytes(data)
        (drive / "ENT.BIN").write_bytes(bytes(rnd.getrandbits(8) for _ in range(128)))
        (drive / "KEY.HEX").write_text(os.urandom(32).hex() + "\n")
        (drive / "WRONG.HEX").write_text(os.urandom(32).hex() + "\n")
        r = subprocess.run([linux, "create", "--encrypt", "--key-file", "KEY.HEX", "CLI.BLT", "IN.BIN"], cwd=drive, capture_output=True, text=True)
        check("(setup) the Linux program makes a key archive", r.returncode == 0, r.stderr)
        os.remove(drive / "IN.BIN")                       # so that the GUI's extraction is what brings it back
        wb = root / "workbench.adf"
        shutil.copy(a.workbench.resolve(strict=True), wb)
        startup = root / "startup"
        startup.write_text("\n".join(["C:SetPatch >NIL: QUIET", "C:MakeDir RAM:ENV >NIL:", "C:Assign ENV: RAM:ENV", "C:Assign T: RAM:",
                                      "C:Stack 262144", "CD DH0:", "C:LoadWB", "DH0:boltpack-gui", ""]), encoding="latin-1")
        subprocess.run([xdftool, str(wb), "delete", "S/Startup-Sequence"], capture_output=True)
        subprocess.run([xdftool, str(wb), "write", str(startup), "S/Startup-Sequence"], capture_output=True, check=True)
        (root / "home" / "Desktop").mkdir(parents=True)
        display = free_display()
        xv = subprocess.Popen(["Xvfb", display, "-screen", "0", "1024x768x24"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(2)
        env = dict(os.environ, DISPLAY=display, HOME=str(root / "home"), SDL_AUDIODRIVER="dummy", LIBGL_ALWAYS_SOFTWARE="1")
        cmd = [a.fs_uae, "--amiga_model=A500+", "--kickstart_file=" + str(a.rom.resolve()), "--floppy_drive_0=" + str(wb),
               "--hard_drive_0=" + str(drive), "--floppy_drive_speed=800", "--warp_mode=1", "--fullscreen=0", "--chip_memory=2048",
               "--fast_memory=8192", "--writable_floppy_images=1", "--window_width=800", "--window_height=600"]
        guest = subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)

        def shot(name):
            if a.keep:
                ImageGrab.grab(xdisplay=display).save(root / (name + ".png"))

        def xk(*args):
            subprocess.run(["xdotool"] + list(args), env=env)

        def amiga(k, side="Super_R"):
            xk("keydown", side)
            time.sleep(0.3)
            xk("key", k)
            time.sleep(0.3)
            xk("keyup", side)
            time.sleep(0.3)

        def typ(t):
            xk("type", "--delay", "150", t)

        def ok_button():                              # the Left-Amiga V shortcut of an EasyRequest's first gadget
            amiga("v", "Super_L")

        time.sleep(25)
        shot("start")
        # open: the file requester, a wrong key file, then the right one
        amiga("o"); time.sleep(4)
        typ("CLI.BLT"); xk("key", "Return"); time.sleep(6); shot("key1")
        typ("WRONG.HEX"); xk("key", "Return"); time.sleep(8); shot("key2")
        typ("KEY.HEX"); xk("key", "Return"); time.sleep(8); shot("opened")
        # validate, extract into the current drawer (the requester's Return), dismiss the alerts
        amiga("t"); time.sleep(6); shot("validated")
        ok_button(); time.sleep(2)
        amiga("e"); time.sleep(4)
        xk("key", "Return"); time.sleep(10); shot("extracted")
        ok_button(); time.sleep(2)
        # Encrypt on, then Create New... from the menu with the pointer: the first click grabs it
        amiga("k"); time.sleep(2); shot("encrypt-on")
        xk("mousemove", "512", "400"); xk("click", "1"); time.sleep(1)
        xk("mousemove_relative", "--", "-300", "-300"); time.sleep(1)
        xk("mousedown", "3"); time.sleep(1)
        xk("mousemove_relative", "--", "130", "0"); time.sleep(1)
        xk("mousemove_relative", "--", "0", "30"); time.sleep(1)
        xk("mouseup", "3"); time.sleep(3)
        typ("SRC.BIN"); xk("key", "Return"); time.sleep(5); shot("c-key")
        typ("KEY.HEX"); xk("key", "Return"); time.sleep(5)
        ok_button(); time.sleep(3); shot("c-entropy")
        typ("ENT.BIN"); xk("key", "Return"); time.sleep(6); shot("c-save")
        xk("key", "Return"); time.sleep(40); shot("created")
        x = drive / "IN.BIN"
        check("the GUI asked for the key file (refusing a wrong one) and extracted the Linux archive: identical bytes",
              x.is_file() and x.read_bytes() == data)
        made = [p for p in drive.iterdir() if p.name.lower() == "archive.bolt"]
        check("the GUI made an encrypted archive", bool(made) and made[0].stat().st_size > 100)
        if made:
            check("... it is format 8", made[0].read_bytes()[4:6] == b"\x08\x00")
            r = subprocess.run([linux, "test", "--key-file", "KEY.HEX", made[0].name], cwd=drive, capture_output=True, text=True)
            check("... the Linux program verifies it with the key file", r.returncode == 0, r.stdout + r.stderr)
            xd = root / "lx"
            xd.mkdir()
            r = subprocess.run([linux, "extract", "--key-file", "KEY.HEX", "-o", str(xd), made[0].name], cwd=drive, capture_output=True, text=True)
            check("... and extracts identical bytes", r.returncode in (0, 1) and any(p.read_bytes() == data for p in xd.iterdir() if p.is_file()), r.stderr)
    finally:
        if guest is not None and guest.poll() is None:
            os.killpg(guest.pid, signal.SIGTERM)
            try:
                guest.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(guest.pid, signal.SIGKILL)
        if xv is not None:
            xv.terminate()
        if a.keep:
            print("kept:", root)
        else:
            shutil.rmtree(root, ignore_errors=True)
    print("check_fsuae_gui_enc: %d checks, %d failed" % (CHECKS, FAILED))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
