#!/usr/bin/env python3
"""Encrypted archives (format 8, key file only) in the Amiga, Atari and 32-bit DOS CLIs.

The program built with ENABLE_ENCRYPTION=1 runs a list of commands in FS-UAE (AmigaOS 2.04), Hatari (TOS 1.62)
or DOSBox-X (DJGPP). The exit status of each command is recorded, and so is what it printed (the Amiga shell
cannot redirect stderr, so the messages are checked on the Atari only).  The host builds the fixtures with the Linux program and
checks what the emulated machine made with it.

  reading    a Linux key archive: list, test, info, extract; no key, a wrong key (3); an archive made with a password (refused);
             a plain archive with a key (4, and read with --allow-plaintext); a Linux volume set, and one with a volume missing
  writing    create --encrypt with an entropy file (BoltLZ, -F with no -b, stored, a volume set), add, and the refusals: no entropy
             file (nothing left behind), -b 64K, a key without --encrypt, delete, add to a plain archive with a key (4)
  not there  --password-file and the like are refused with a message

usage: check_retro_cli_enc.py --platform atari --cli build/atari-enc/boltpack.tos --tos TOS162 --linux-cli build/linux-enc/boltpack
       check_retro_cli_enc.py --platform amiga --cli build/amiga-enc/boltpack --rom KICK204 --workbench WB204.adf \
                              --linux-cli build/linux-enc/boltpack
       check_retro_cli_enc.py --platform dos --cli build/dos-djgpp-enc/boltpack.exe --cwsdpmi CWSDPMI.EXE \
                              --linux-cli build/linux-enc/boltpack
"""
import argparse
import hashlib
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
FAILED = 0
CHECKS = 0


def check(name, ok, detail=""):
    global FAILED, CHECKS
    CHECKS += 1
    if ok:
        print("  ok    " + name)
    else:
        FAILED += 1
        print("  FAIL  " + name + (": " + str(detail)[:500] if detail else ""))


def tree(root):
    """name (lower case, '/'-separated) -> bytes"""
    out = {}
    for p in sorted(Path(root).rglob("*")):
        if (p.is_file() and not p.name.endswith(".uaem")
                and not p.name.upper().startswith(".DBLOCALFILE_ATR_")):
            out[str(p.relative_to(root)).replace(os.sep, "/").lower()] = p.read_bytes()
    return out


def sha(p):
    return hashlib.sha256(Path(p).read_bytes()).hexdigest() if Path(p).is_file() else None


def find(drive, name):
    for p in drive.iterdir():
        if p.name.upper() == name.upper():
            return p
    return None


class Cmd:
    def __init__(self, key, args, rc, note):
        self.key, self.args, self.rc, self.note = key, args, rc, note


def command_list():
    """(key, arguments with {n} for a file name, expected status)"""
    return [
        Cmd("list", "l --key-file {KEY.HEX} {LNX.BLT}", 0, "lists a Linux key archive"),
        Cmd("test", "t --key-file {KEY.HEX} {LNX.BLT}", 0, "verifies it"),
        Cmd("info", "i --key-file {KEY.HEX} {LNX.BLT}", 0, "reads its information"),
        Cmd("x", "x --key-file {KEY.HEX} -o {OUT1} {LNX.BLT}", (0, 1), "extracts it (1 allows partial metadata restoration)"),
        Cmd("nokey", "l {LNX.BLT}", 3, "no key: status 3"),
        Cmd("wrong", "l --key-file {KEY2.HEX} {LNX.BLT}", 3, "a wrong key: status 3"),
        Cmd("pw", "l --key-file {KEY.HEX} {PW.BLT}", 1, "an archive made with a password is refused"),
        Cmd("plain", "l --key-file {KEY.HEX} {PLAIN.BLT}", 4, "a plain archive with a key: status 4"),
        Cmd("plainok", "l --key-file {KEY.HEX} --allow-plaintext {PLAIN.BLT}", 0, "... read with --allow-plaintext"),
        Cmd("made", "c --encrypt --key-file {KEY.HEX} --entropy-file {ENT1.BIN} {MADE.BLT} {SRC}", 0, "creates an encrypted archive"),
        Cmd("noent", "c --encrypt --key-file {KEY.HEX} {NOENT.BLT} {SRC}", 1, "create without an entropy file fails"),
        Cmd("madef", "c -F --encrypt --key-file {KEY.HEX} --entropy-file {ENT2.BIN} {MADEF.BLT} {SRC}", 0, "creates with -F and no -b"),
        Cmd("add", "a --key-file {KEY.HEX} --entropy-file {ENT3.BIN} {MADE.BLT} {EXTRA.TXT}", 0, "adds to an encrypted archive"),
        Cmd("del", "d --key-file {KEY.HEX} {LNX.BLT} SRC/TEXT.TXT", 1, "delete on an encrypted archive is refused"),
        Cmd("addnoent", "a --key-file {KEY.HEX} {LNX.BLT} {EXTRA.TXT}", 1, "add without an entropy file fails"),
        Cmd("addplain", "a --key-file {KEY.HEX} {PLAIN.BLT} {EXTRA.TXT}", 4, "add to a plain archive with a key: status 4"),
        Cmd("vol", "c --encrypt --key-file {KEY.HEX} --entropy-file {ENT4.BIN} -v 24K {VOL.BLT} {SRC}", 0, "creates an encrypted volume set"),
        Cmd("voltest", "t --key-file {KEY.HEX} {VOL.BLT}", 0, "tests it"),
        Cmd("lvx", "x --key-file {KEY.HEX} -o {OUT2} {LNXV.002}", (0, 1), "extracts a Linux encrypted volume set"),
        Cmd("miss", "t --key-file {KEY.HEX} {LNXM.BLT}", None, "a set with a volume missing fails"),
        Cmd("pwopt", "l --password-file {KEY.HEX} {LNX.BLT}", 1, "--password-file is refused"),
        Cmd("b64", "c --encrypt -b 64K --key-file {KEY.HEX} --entropy-file {ENT5.BIN} {B64.BLT} {SRC}", 1, "-b 64K is refused"),
        Cmd("nocrypt", "c --key-file {KEY.HEX} {X.BLT} {SRC}", 1, "a key without --encrypt is refused"),
        Cmd("stored", "c -0 --encrypt --key-file {KEY.HEX} --entropy-file {ENT6.BIN} {MADES.BLT} {SRC}", 0, "creates stored"),
    ]


def names(cmds):
    out = set()
    for c in cmds:
        for part in c.args.split("{")[1:]:
            out.add(part.split("}")[0])
    return out


def run_atari(drive, tos, hatari, timeout, log):
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    argv = [hatari, "--machine", "ste", "--tos", str(tos), "--sound", "off", "--confirm-quit", "off", "--fast-forward", "on",
            "--fast-boot", "on", "--memsize", "14", "--harddrive", str(drive), "--auto", r"C:\RUN.TOS", "--run-vbls", "20000000"]
    proc = subprocess.Popen(argv, stdout=log, stderr=subprocess.STDOUT, env=env)
    try:
        deadline = time.time() + timeout
        while time.time() < deadline:
            if (drive / "FINISH.TXT").exists() or proc.poll() is not None:
                break
            time.sleep(1)
    finally:
        proc.kill()
        proc.wait()


def run_dos(drive, dosbox, timeout, log):
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    subprocess.run([dosbox, "-nopromptfolder", "-nogui", "-fastlaunch",
                    "-time-limit", str(timeout), "-set", "dos lfn=false",
                    "-c", 'mount c "' + str(drive) + '"', "-c", "c:",
                    "-c", "RUN.EXE", "-c", "exit"],
                   stdout=log, stderr=subprocess.STDOUT, env=env,
                   timeout=timeout + 10, check=True)


def run_amiga(root, drive, startup_lines, rom, workbench, xdftool, fsuae, timeout, log):
    system_disk = root / "workbench.adf"
    shutil.copyfile(workbench, system_disk)
    startup = root / "startup"
    startup.write_text("\n".join(["C:SetPatch >NIL: QUIET", "C:MakeDir RAM:ENV >NIL:", "C:Assign ENV: RAM:ENV", "C:Assign T: RAM:",
                                  "C:Stack 262144", "C:FailAt 100"] + startup_lines + ["C:Wait 3", "C:Echo FINISHED >DH0:DONE.TXT", ""]),
                       encoding="latin-1")
    subprocess.run([xdftool, str(system_disk), "delete", "S/Startup-Sequence"], capture_output=True)
    subprocess.run([xdftool, str(system_disk), "write", str(startup), "S/Startup-Sequence"], capture_output=True, check=True)
    (root / "home" / "Desktop").mkdir(parents=True)
    env = dict(os.environ, HOME=str(root / "home"), LIBGL_ALWAYS_SOFTWARE="1", SDL_AUDIODRIVER="dummy")
    cmd = ["xvfb-run", "-a", "-s", "-screen 0 1024x768x24", fsuae, "--amiga_model=A500+", "--kickstart_file=" + str(rom),
           "--floppy_drive_0=" + str(system_disk), "--hard_drive_0=" + str(drive), "--floppy_drive_speed=800", "--warp_mode=1",
           "--fullscreen=0", "--chip_memory=2048", "--fast_memory=8192", "--writable_floppy_images=1"]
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
    ap.add_argument("--platform", choices=("atari", "amiga", "dos"), required=True)
    ap.add_argument("--cli", type=Path, required=True, help="the guest program built with ENABLE_ENCRYPTION=1")
    ap.add_argument("--linux-cli", type=Path, required=True, help="a Linux program built with ENABLE_ENCRYPTION=1")
    ap.add_argument("--tos", type=Path)
    ap.add_argument("--hatari", default="hatari")
    ap.add_argument("--atari-cc", default="m68k-atari-mint-gcc")
    ap.add_argument("--dos-cc", default="i586-pc-msdosdjgpp-gcc")
    ap.add_argument("--dosbox-x", default="dosbox-x")
    ap.add_argument("--cwsdpmi", type=Path)
    ap.add_argument("--rom", type=Path)
    ap.add_argument("--workbench", type=Path)
    ap.add_argument("--xdftool", default="xdftool")
    ap.add_argument("--fs-uae", default="fs-uae")
    ap.add_argument("--timeout", type=int, default=2400)
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    atari = a.platform == "atari"
    dos = a.platform == "dos"
    if dos and not a.cwsdpmi:
        ap.error("--platform dos requires --cwsdpmi")
    linux = str(a.linux_cli.resolve())
    root = Path(tempfile.mkdtemp(prefix="bpretro-cli-", dir=ROOT / "build" if dos else None))
    drive = root / "drive"
    drive.mkdir()
    try:
        cmds = command_list()
        if dos:
            cmds.extend([
                Cmd("rawkey", "t --key-file {KEY.RAW} {LNX.BLT}", 0, "reads a raw key with DOS text control bytes"),
                Cmd("wrongx", "x --key-file {KEY2.HEX} -o {BADOUT} {LNX.BLT}", 3, "extract refuses a wrong key"),
                Cmd("delplain", "d --key-file {KEY.HEX} {PLAIN.BLT} SRC/TEXT.TXT", 4, "delete refuses a key for a plain archive"),
                Cmd("addwrong", "a --key-file {KEY2.HEX} --entropy-file {ENT7.BIN} {LNX.BLT} {EXTRA.TXT}", 3, "add refuses a wrong key"),
                Cmd("clash", "a --key-file {KEY.HEX} --entropy-file {ENT8.BIN} {LNX.BLT} SRC/TEXT.TXT", 1, "add refuses a duplicate entry"),
                Cmd("badinput", "c --encrypt --key-file {KEY.RAW} --entropy-file {ENT9.BIN} {LNX.BLT} {MISSING.TXT}", 1, "failed create leaves its old target"),
                Cmd("badvol", "c --encrypt --key-file {KEY.RAW} --entropy-file {ENT10.BIN} -v 24K {BADVOL.BLT} {SRC} {MISSING.TXT}", 1, "failed volume create removes its output"),
                Cmd("addplainok", "a --key-file {KEY.HEX} --allow-plaintext {EDIT.BLT} {EXTRA.TXT}", 0, "--allow-plaintext permits a plain add"),
                Cmd("delplainok", "d --key-file {KEY.HEX} --allow-plaintext {EDIT.BLT} EXTRA.TXT", 0, "--allow-plaintext permits a plain delete"),
            ])
        rnd = random.Random(21)
        src = drive / "SRC"
        (src / "SUB").mkdir(parents=True)
        (src / "TEXT.TXT").write_bytes(b"retro command line text. " * 1200)
        (src / "SUB" / "RANDOM.BIN").write_bytes(bytes(rnd.getrandbits(8) for _ in range(70000)))
        (src / "SUB" / "MIXED.DAT").write_bytes((b"mixed block " * 80 + bytes(rnd.getrandbits(8) for _ in range(1500))) * 5)
        (src / "SUB" / "EMPTY").write_bytes(b"")
        (drive / "EXTRA.TXT").write_bytes(b"added later\n" * 500)
        for i in range(1, 7):
            (drive / ("ENT%d.BIN" % i)).write_bytes(bytes(rnd.getrandbits(8) for _ in range(256)))
        key = bytes(range(32)) if dos else os.urandom(32)
        if dos:
            (drive / "KEY.RAW").write_bytes(key)
            for i in range(7, 11):
                (drive / ("ENT%d.BIN" % i)).write_bytes(os.urandom(256))
            (drive / "ENT2.BIN").write_bytes(b"\x1a\r\n" + bytes(range(256)))
        (drive / "KEY.HEX").write_text(key.hex() + "\n")
        (drive / "KEY2.HEX").write_text(os.urandom(32).hex() + "\n")
        (drive / "PWF.TXT").write_text("a password\n")

        def lin(*args):
            return subprocess.run([linux] + list(args), capture_output=True, text=True, cwd=drive, timeout=300)

        for label, args in (
                ("a key archive", ("create", "--encrypt", "--key-file", "KEY.HEX", "LNX.BLT", "SRC")),
                ("a password archive", ("create", "--encrypt", "--kdf-profile", "fast", "--password-file", "PWF.TXT", "PW.BLT", "SRC")),
                ("a plain archive", ("create", "PLAIN.BLT", "SRC")),
                ("an encrypted volume set", ("create", "--encrypt", "--key-file", "KEY.HEX", "-v", "24K", "LNXV.BLT", "SRC")),
                ("a second set", ("create", "--encrypt", "--key-file", "KEY.HEX", "-v", "24K", "LNXM.BLT", "SRC"))):
            r = lin(*args)
            check("(setup) the Linux program makes " + label, r.returncode == 0, r.stderr)
        vols = sorted(p.name for p in drive.iterdir() if p.name.startswith("LNXM."))
        if len(vols) >= 3:
            (drive / vols[1]).unlink()
        check("(setup) the second set has several volumes", len(vols) >= 3, vols)
        for d in ("OUT1", "OUT2"):
            (drive / d).mkdir()
        if dos:
            shutil.copyfile(drive / "PLAIN.BLT", drive / "EDIT.BLT")
        before = {n: sha(drive / n) for n in ("LNX.BLT", "PLAIN.BLT")}
        # the volume names the Linux program chose for the first set (LNXV.000, .001, ... and LNXV.BLT last)
        lv = sorted(p.name for p in drive.iterdir() if p.name.startswith("LNXV."))
        lnxv_any = lv[1] if len(lv) > 1 else "LNXV.BLT"

        if atari:
            def P(n):
                return "C:\\" + n.replace("/", "\\")
        elif dos:
            def P(n):
                return n.replace("/", "\\")
        else:
            def P(n):
                return "DH0:" + n

        def render(c):
            text = c.args.replace("LNXV.002", lnxv_any)
            out = ""
            for part in text.replace("{", "\0{").split("\0"):
                if part.startswith("{"):
                    n, rest = part[1:].split("}", 1)
                    out += P(n) + rest
                else:
                    out += part
            return out

        t0 = time.time()
        with (root / "emulator.log").open("wb") as log:
            if atari:
                subprocess.run([a.atari_cc, "-O2", str(ROOT / "test/atari/guest_runner.c"), "-o", str(drive / "RUN.TOS")], check=True)
                shutil.copyfile(a.cli.resolve(), drive / "BOLTPACK.TOS")
                (drive / "NOINPUT.TXT").write_bytes(b"")
                (drive / "COMMANDS.TXT").write_text("\n".join(render(c) for c in cmds) + "\n", encoding="ascii")
                run_atari(drive, a.tos.resolve(), a.hatari, a.timeout, log)
            elif dos:
                subprocess.run([a.dos_cc, "-O2", str(ROOT / "test/dos/guest_runner.c"),
                                "-o", str(drive / "RUN.EXE")], check=True)
                shutil.copyfile(a.cli.resolve(), drive / "BOLTPACK.EXE")
                shutil.copyfile(a.cwsdpmi.resolve(), drive / "CWSDPMI.EXE")
                (drive / "COMMANDS.TXT").write_bytes(("\r\n".join(render(c) for c in cmds) + "\r\n").encode("ascii"))
                run_dos(drive, a.dosbox_x, a.timeout, log)
            else:
                shutil.copyfile(a.cli.resolve(), drive / "boltpack")
                lines = []
                for n, c in enumerate(cmds):
                    lines.append("DH0:boltpack %s <NIL: >DH0:L%02d.LOG" % (render(c), n))
                    lines.append("C:Echo $RC >DH0:R%02d.RC" % n)
                run_amiga(root, drive, lines, a.rom.resolve(), a.workbench.resolve(), shutil.which(a.xdftool) or a.xdftool, a.fs_uae,
                          a.timeout, log)
        print("(the emulated machine took %.0f s)" % (time.time() - t0))

        if atari or dos:
            res = (drive / "RESULT.TXT").read_text().split() if (drive / "RESULT.TXT").is_file() else []
            check("the guest ran every command", (drive / "FINISH.TXT").is_file() and len(res) == len(cmds), "%d of %d" % (len(res), len(cmds)))
        results = {}
        logs = {}
        for n, c in enumerate(cmds):
            try:
                if atari or dos:
                    results[c.key] = int(res[n])
                    f = drive / ("LOG%02d.TXT" % n)
                else:
                    results[c.key] = int((drive / ("R%02d.RC" % n)).read_text().strip())
                    f = drive / ("L%02d.LOG" % n)
                logs[c.key] = f.read_text(errors="replace") if f.is_file() else ""
            except (IndexError, ValueError, OSError):
                results[c.key] = None
                logs[c.key] = ""

        for c in cmds:
            got = results.get(c.key)
            if c.rc is None:
                check("%s: %s (status %s)" % (c.key, c.note, got), got is not None and got != 0, logs[c.key])
            else:
                check("%s: %s (status %s)" % (c.key, c.note, got), got in (c.rc if isinstance(c.rc, tuple) else (c.rc,)), logs[c.key])

        # what the reading commands printed and made
        check("list names the entries", "TEXT.TXT" in logs["list"].upper() and "RANDOM.BIN" in logs["list"].upper(), logs["list"])
        got1 = tree(drive / "OUT1")
        want = tree(src)
        got1 = {k.split("/", 1)[1] if k.startswith("src/") else k: v for k, v in got1.items()}
        check("extract gives identical files", got1 == want, sorted(got1))
        got2 = {k.split("/", 1)[1] if k.startswith("src/") else k: v for k, v in tree(drive / "OUT2").items()}
        check("a Linux encrypted volume set extracts identical files", got2 == want, sorted(got2))
        if atari or dos:
            check("no key: the message says the archive is encrypted", "encrypted" in logs["nokey"], logs["nokey"])
            check("a wrong key: the message says it does not open the archive", "does not open" in logs["wrong"], logs["wrong"])
            check("a password archive: the message identifies the unsupported suite",
                  any(word in logs["pw"] for word in ("key-file", "key file", "Ascon-AEAD128")), logs["pw"])
            check("a plain archive with a key: --allow-plaintext is suggested", "--allow-plaintext" in logs["plain"], logs["plain"])
            check("create without an entropy file says what to give", "--entropy-file" in logs["noent"], logs["noent"])
            check("delete says why", "encrypted archive" in logs["del"], logs["del"])
            check("--password-file says it is not available", "not available" in logs["pwopt"], logs["pwopt"])
            check("-b 64K is explained", "32 KiB" in logs["b64"], logs["b64"])
            check("a key without --encrypt is explained", "--encrypt" in logs["nocrypt"], logs["nocrypt"])
        if dos:
            check("wrong-key extract leaves no output directory", find(drive, "BADOUT") is None)
            check("failed volume create leaves no volumes", not list(drive.glob("BADVOL.*")))
            r = lin("list", "EDIT.BLT")
            check("both plain edits leave a readable format 7 archive",
                  r.returncode == 0 and (drive / "EDIT.BLT").read_bytes()[4:6] == b"\x07\x00"
                  and "EXTRA.TXT" not in r.stdout.upper() and "RANDOM.BIN" in r.stdout.upper(),
                  r.stdout + r.stderr)

        # nothing left behind by the refusals, and the archives they were pointed at are untouched
        for n in ("NOENT.BLT", "B64.BLT", "X.BLT"):
            check("%s was not made" % n, find(drive, n) is None)
        check("the refusals left no staging files behind", not [p.name for p in drive.iterdir() if p.name.upper().endswith(".TMP")
                                                                  or p.name.lower().startswith("bpvol") or p.name.lower().startswith("bparch")],
              [p.name for p in drive.iterdir()])
        for n in ("LNX.BLT", "PLAIN.BLT"):
            check("%s is unchanged (delete, add and the refused add)" % n, sha(drive / n) == before[n])

        # the host checks what the emulated machine made
        for name, label in (("MADE.BLT", "BoltLZ, then an added file"), ("MADEF.BLT", "Fluff"), ("MADES.BLT", "stored")):
            f = find(drive, name)
            check("%s exists (%s)" % (name, label), f is not None and f.stat().st_size > 100)
            if f is None:
                continue
            check("... it is format 8", f.read_bytes()[4:6] == b"\x08\x00")
            r = lin("test", "--key-file", "KEY.HEX", f.name)
            check("... the Linux program verifies it", r.returncode == 0, r.stdout + r.stderr)
            xd = root / ("lx-" + name)
            xd.mkdir()
            r = lin("extract", "--key-file", "KEY.HEX", "-o", str(xd), f.name)
            want_files = dict(want)
            if name == "MADE.BLT":
                want_files["extra.txt"] = (drive / "EXTRA.TXT").read_bytes()
            got = {k.split("/", 1)[1] if k.startswith("src/") else k: v for k, v in tree(xd).items()}
            check("... and extracts identical files%s" % (" (with the added one)" if name == "MADE.BLT" else ""),
                  r.returncode in (0, 1) and got == want_files, sorted(got))
        vv = sorted(p.name for p in drive.iterdir() if p.name.upper().startswith("VOL.") and not p.name.endswith(".uaem"))
        check("the volume set has several volumes, the last VOL.BLT", len(vv) >= 3 and vv[-1].upper() == "VOL.BLT", vv)
        if vv:
            r = lin("test", "--key-file", "KEY.HEX", "VOL.BLT")
            check("... the Linux program verifies it", r.returncode == 0, r.stdout + r.stderr)
            xd = root / "lx-vol"
            xd.mkdir()
            r = lin("extract", "--key-file", "KEY.HEX", "-o", str(xd), "VOL.BLT")
            got = {k.split("/", 1)[1] if k.startswith("src/") else k: v for k, v in tree(xd).items()}
            check("... and extracts identical files", r.returncode in (0, 1) and got == want, sorted(got))
        if a.keep:
            print("kept:", root)
    finally:
        if not a.keep:
            shutil.rmtree(root, ignore_errors=True)
    print("check_retro_cli_enc (%s): %d checks, %d failed" % (a.platform, CHECKS, FAILED))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
