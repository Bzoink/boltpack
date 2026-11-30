#!/usr/bin/env python3
"""The core of the encrypting Amiga and Atari GUIs on emulated 68000 hardware.

Builds test/retro_gui_enc_tool.c (it includes src/frontend/common/gui_enc_retro.h, the code the two GUIs use for encrypted archives:
key file only, suite S2, no OS random source) for the 68000 and runs it in FS-UAE (Amiga, Kickstart 2.04) or Hatari (Atari, TOS):
it reads an archive the Linux program made with a key file (list, info, test, extract), refuses a wrong key and an archive made with
a password, makes archives itself after importing a file of random bytes (the way the GUIs ask for one: BP_ERR_ENTROPY), and reads
them back.  The host then checks the files: the extracted bytes, and the Linux program verifies and extracts the archives the
emulated machine made.  This is also the first run of the archive layer (archiver_enc.c) on big-endian hardware (emulated).

It tests the plain-C half; the windows and requesters of the GUIs are not driven.

usage: check_retro_gui_enc.py --platform atari --tos TOS162 --linux-cli build/linux-enc/boltpack
       check_retro_gui_enc.py --platform amiga --rom KICK204 --workbench WB204.adf --linux-cli build/linux-enc/boltpack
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

ROOT = Path(__file__).resolve().parent.parent
C = ROOT / "src" / "core" / "crypto"
CORE = ["archiver.c", "compress.c", "boltlite.c", "fluff.c", "bp_codepage.c", "boltlz.c", "archive_any.c", "archiver_enc.c"]
CRYPTO = ["bp_cutil.c", "bp_crypto.c", "bp_entropy.c", "bp_entropy_os_none.c", "bp_ascon_c89.c", "bp_password.c"]
FAILED = 0
CHECKS = 0


def check(name, ok, detail=""):
    global FAILED, CHECKS
    CHECKS += 1
    if ok:
        print("  ok    " + name)
    else:
        FAILED += 1
        print("  FAIL  " + name + (": " + str(detail)[:400] if detail else ""))


def build(platform, out):
    srcs = [ROOT / "test/retro_gui_enc_tool.c"] + [ROOT / "src/core" / f for f in CORE] + [C / f for f in CRYPTO]
    srcs[srcs.index(ROOT / "src/core/boltlz.c")] = ROOT / "src/core/boltlz.c"
    if platform == "atari":
        cc = ["m68k-atari-mint-gcc", "-m68000"]
    else:
        cc = ["/opt/amiga/bin/m68k-amigaos-gcc", "-noixemul", "-m68000"]
    cmd = cc + ["-O2", "-Wall", "-Wno-unused-function", "-DBP_ENC_CODECS", "-DBOLTPACK_ENCRYPTION", "-I" + str(ROOT / "src/core")] + \
        [str(s) for s in srcs] + ["-lm", "-o", str(out)]
    subprocess.run(cmd, check=True, timeout=900)


def run_atari(drive, tos, hatari, timeout):
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    argv = [hatari, "--machine", "ste", "--tos", str(tos), "--sound", "off", "--confirm-quit", "off", "--fast-forward", "on",
            "--fast-boot", "on", "--memsize", "14", "--harddrive", str(drive), "--auto", r"C:\CHECK.TOS", "--run-vbls", "20000000"]
    proc = subprocess.Popen(argv, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=env)
    try:
        deadline = time.time() + timeout
        out = drive / "BPR_OUT.TXT"
        while time.time() < deadline:
            if out.exists() and "script done" in out.read_text(errors="replace"):
                break
            if proc.poll() is not None:
                break
            time.sleep(1)
    finally:
        proc.kill()
        proc.wait()


def run_amiga(root, drive, rom, workbench, xdftool, fsuae, timeout):
    system_disk = root / "workbench.adf"
    shutil.copyfile(workbench, system_disk)
    startup = root / "startup"
    startup.write_text("\n".join(["C:SetPatch >NIL: QUIET", "C:MakeDir RAM:ENV >NIL:", "C:Assign ENV: RAM:ENV", "C:Assign T: RAM:",
                                  "C:Stack 262144", "C:FailAt 100", "CD DH0:", "DH0:CHECK script >DH0:RUN.LOG", "C:Echo $RC >DH0:RUN.RC", "C:Wait 3",
                                  "C:Echo FINISHED >DH0:DONE.TXT", ""]), encoding="latin-1")
    subprocess.run([xdftool, str(system_disk), "delete", "S/Startup-Sequence"], capture_output=True)
    subprocess.run([xdftool, str(system_disk), "write", str(startup), "S/Startup-Sequence"], capture_output=True, check=True)
    (root / "home" / "Desktop").mkdir(parents=True)
    env = dict(os.environ, HOME=str(root / "home"), LIBGL_ALWAYS_SOFTWARE="1", SDL_AUDIODRIVER="dummy")
    cmd = ["xvfb-run", "-a", "-s", "-screen 0 1024x768x24", fsuae, "--amiga_model=A500+", "--kickstart_file=" + str(rom),
           "--floppy_drive_0=" + str(system_disk), "--hard_drive_0=" + str(drive), "--floppy_drive_speed=800", "--warp_mode=1",
           "--fullscreen=0", "--chip_memory=2048", "--fast_memory=8192", "--writable_floppy_images=1"]
    log = open(root / "fsuae.log", "wb")
    guest = subprocess.Popen(cmd, env=env, stdout=log, stderr=subprocess.STDOUT, start_new_session=True)
    try:
        deadline = time.monotonic() + timeout
        while not (drive / "DONE.TXT").is_file():
            if guest.poll() is not None or time.monotonic() >= deadline:
                break
            time.sleep(0.5)
    finally:
        if guest.poll() is None:
            os.killpg(guest.pid, signal.SIGTERM)
        try:
            guest.wait(timeout=5)
        except subprocess.TimeoutExpired:
            os.killpg(guest.pid, signal.SIGKILL)
            guest.wait()


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--platform", choices=("atari", "amiga"), required=True)
    ap.add_argument("--linux-cli", type=Path, required=True, help="a Linux program built with ENABLE_ENCRYPTION=1")
    ap.add_argument("--tos", type=Path)
    ap.add_argument("--hatari", default="hatari")
    ap.add_argument("--rom", type=Path)
    ap.add_argument("--workbench", type=Path)
    ap.add_argument("--xdftool", default="xdftool")
    ap.add_argument("--fs-uae", default="fs-uae")
    ap.add_argument("--timeout", type=int, default=1800)
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    linux = str(a.linux_cli.resolve())
    root = Path(tempfile.mkdtemp(prefix="bpretro-"))
    drive = root / "drive"
    drive.mkdir()
    try:
        tool_name = "CHECK.TOS" if a.platform == "atari" else "CHECK"
        build(a.platform, drive / tool_name)
        (drive / "OUT").mkdir()
        rnd = random.Random(5)
        data = bytes(rnd.getrandbits(8) for _ in range(6000)) + b"retro gui text, repeated. " * 800
        (drive / "IN.BIN").write_bytes(data)
        (drive / "ENT.BIN").write_bytes(bytes(rnd.getrandbits(8) for _ in range(256)))
        key = os.urandom(32).hex()
        (drive / "KEY.HEX").write_text(key + "\n")
        (drive / "WRONG.HEX").write_text(os.urandom(32).hex() + "\n")
        (drive / "PWF.TXT").write_text("a password\n")

        def cli(*args, **kw):
            return subprocess.run([linux] + list(args), capture_output=True, text=True, cwd=drive, timeout=300, **kw)

        r = cli("create", "--encrypt", "--key-file", "KEY.HEX", "CLI.BLT", "IN.BIN")
        check("(setup) the Linux program makes a key archive", r.returncode == 0, r.stderr)
        r = cli("create", "--encrypt", "--kdf-profile", "fast", "--password-file", "PWF.TXT", "PW.BLT", "IN.BIN")
        check("(setup) the Linux program makes a password archive", r.returncode == 0, r.stderr)
        (drive / "BPR_CMDS.TXT").write_text("\n".join([
            "list CLI.BLT key KEY.HEX", "info CLI.BLT key KEY.HEX", "test CLI.BLT key KEY.HEX", "x CLI.BLT OUT key KEY.HEX",
            "list CLI.BLT key WRONG.HEX", "list PW.BLT key KEY.HEX",
            "create NOENT.BLT IN.BIN key KEY.HEX 2",
            "entropy ENT.BIN",
            "create MADE.BLT IN.BIN key KEY.HEX 2", "list MADE.BLT key KEY.HEX", "test MADE.BLT key KEY.HEX",
            "create MADEF.BLT IN.BIN key KEY.HEX 3", "test MADEF.BLT key KEY.HEX",
            "create MADES.BLT IN.BIN key KEY.HEX 0", "test MADES.BLT key KEY.HEX", ""]))
        t0 = time.time()
        if a.platform == "atari":
            run_atari(drive, a.tos, a.hatari, a.timeout)
            out = drive / "BPR_OUT.TXT"
        else:
            run_amiga(root, drive, a.rom, a.workbench, shutil.which(a.xdftool) or a.xdftool, a.fs_uae, a.timeout)
            out = drive / "BPR_OUT.TXT"
        text = out.read_text(errors="replace") if out.exists() else ""
        print("(the emulated machine took %.0f s)" % (time.time() - t0))
        print(text.rstrip())
        blocks = {}
        cur = None
        for line in text.splitlines():
            if line.startswith("> "):
                cur = line[2:].split()
                cur = " ".join(cur[:2])
                blocks.setdefault(cur, [])
            elif cur is not None:
                blocks[cur].append(line)
        check("the script ran to its end", "script done" in text)
        listing = "\n".join(blocks.get("list CLI.BLT", []))
        check("the 68000 lists a Linux key archive", "entry IN.BIN %d" % len(data) in listing and "result: 0" in listing, listing)
        info = "\n".join(blocks.get("info CLI.BLT", []))
        check("... and reads its information (format 8)", "version=8 entries=1" in info and "result: 0" in info, info)
        check("... verifies it", "result: 0" in "\n".join(blocks.get("test CLI.BLT", [])))
        xo = drive / "OUT"
        got = [p for p in xo.iterdir() if p.name.upper() == "IN.BIN"]
        check("... extracts identical bytes", bool(got) and got[0].read_bytes() == data, "x block: " + "\n".join(blocks.get("x CLI.BLT", [])))
        wrong = [b for k, b in blocks.items() if k == "list CLI.BLT"]
        check("a wrong key is refused (-18)", any("result: -18" in "\n".join(b) for b in wrong))
        pwb = "\n".join(blocks.get("list PW.BLT", []))
        check("an archive made with a password is refused (unsupported cipher, -19)", "result: -19" in pwb, pwb)
        noent = "\n".join(blocks.get("create NOENT.BLT", []))
        check("without random bytes no archive is made (it asks for a file)", "no entropy" in noent and not (drive / "NOENT.BLT").exists() or
              ((drive / "NOENT.BLT").exists() and "result: 0" not in noent), noent)
        for name, label in (("MADE.BLT", "BoltLZ"), ("MADEF.BLT", "Fluff"), ("MADES.BLT", "stored")):
            f = drive / name
            check("the 68000 makes an archive after the entropy file (%s)" % label, f.is_file() and f.stat().st_size > 100)
            if f.is_file():
                b = f.read_bytes()
                check("... it is format 8 (%s)" % label, b[4:6] == b"\x08\x00")
                r = cli("test", "--key-file", "KEY.HEX", name)
                check("... the Linux program verifies it (%s)" % label, r.returncode == 0, r.stdout + r.stderr)
                xd = root / ("lx-" + label)
                xd.mkdir()
                r = cli("extract", "--key-file", "KEY.HEX", "-o", str(xd), name)
                check("... and extracts identical bytes (%s)" % label, r.returncode in (0, 1) and (xd / "IN.BIN").read_bytes() == data, r.stderr)
        for k in ("test MADE.BLT", "test MADEF.BLT", "test MADES.BLT", "list MADE.BLT"):
            check("the 68000 reads back what it made: %s" % k, "result: 0" in "\n".join(blocks.get(k, [])), "\n".join(blocks.get(k, [])))
    finally:
        if a.keep:
            print("kept:", root)
        else:
            shutil.rmtree(root, ignore_errors=True)
    print("check_retro_gui_enc (%s): %d checks, %d failed" % (a.platform, CHECKS, FAILED))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
