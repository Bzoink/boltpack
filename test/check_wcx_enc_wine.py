#!/usr/bin/env python3
"""The encrypting Total Commander plugin (make ENABLE_ENCRYPTION=1 win64-wcx) under Wine, driven by a stand-in host
(test/wcx_enc_wine.c) and cross-checked with the Linux command line.  Never run in a real Total Commander; the dialogs are
operated by a helper thread of the stand-in, the password-store callback is the stand-in's.

usage: check_wcx_enc_wine.py --wine WINE --runner wcx_enc_wine.exe --wcx boltpack.wcx64 --linux-enc build/linux-enc/boltpack
"""
import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

PW = "pässwörd-東京 \U0001F642"       # non-ASCII, so it only works if the plugin normalises like the command line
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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--wine", default="wine")
    ap.add_argument("--runner", type=Path, required=True)
    ap.add_argument("--wcx", type=Path, required=True)
    ap.add_argument("--linux-enc", type=Path, required=True)
    ap.add_argument("--prefix", type=Path, help="the Wine prefix (default: next to the runner)")
    ap.add_argument("--plain", action="store_true", help="the plugin is the plain build: only the capabilities are checked")
    args = ap.parse_args()
    runner, plugin, linux = args.runner.resolve(), args.wcx.resolve(), args.linux_enc.resolve()
    env = os.environ.copy()
    env["WINEDEBUG"] = "-all"
    env["LC_ALL"] = "C.UTF-8"
    prefix = args.prefix if args.prefix else runner.parent / "wineprefix-wcxenc"
    env["WINEPREFIX"] = str(prefix)
    if not prefix.exists():
        subprocess.run(["wineboot", "-i"], env=dict(env, WINEARCH="win64"), capture_output=True, timeout=300)

    def run(cmd, expected=(0,), cwd=None):
        r = subprocess.run(cmd, capture_output=True, env=env, cwd=cwd, timeout=300)
        if r.returncode not in expected:
            return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")
        return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")

    drive_c = Path(subprocess.run(["winepath", "-u", "C:\\"], env=env, capture_output=True, text=True).stdout.strip())
    drive_c.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="bpwcxenc-", dir=drive_c))

    def w(p):
        return subprocess.run(["winepath", "-w", str(p)], env=env, capture_output=True, text=True).stdout.strip()

    def host(*a):
        """run the stand-in: options and command, paths given as Path are converted to Windows paths"""
        cmd = [args.wine, w(runner), w(plugin)]
        for x in a:
            cmd.append(w(x) if isinstance(x, Path) else str(x))
        return run(cmd, expected=(0, 1, 2, 12, 13, 21, 24))

    try:
        src = root / "src"
        (src / "sub").mkdir(parents=True)
        a_bytes = os.urandom(5000) + b"A" * 20000
        b_bytes = ("second file, uber 東京\n" * 300).encode("utf-8")
        c_bytes = b"third, added later\n" * 50
        (src / "a.bin").write_bytes(a_bytes)
        (src / "sub" / "b.txt").write_bytes(b_bytes)
        (src / "c.txt").write_bytes(c_bytes)
        pwf = root / "pw.txt"
        pwf.write_bytes((PW + "\n").encode("utf-8"))
        pw_nonl = root / "pw_stored.txt"
        pw_nonl.write_bytes(PW.encode("utf-8"))
        wrongf = root / "wrong.txt"
        wrongf.write_bytes(b"not the password")
        keyf = root / "key.hex"
        keyf.write_text(os.urandom(32).hex() + "\n")

        # 1. capabilities
        rc, out, err = host("--reg-reset", "caps")
        caps = int(out.split("caps=")[1].split()[0]) if "caps=" in out else -1
        check("GetPackerCaps has the options bit (16)", caps >= 0 and caps & 16, out)
        if args.plain:
            check("the plain build has no encrypt bit (512)", caps >= 0 and not caps & 512, out)
            print("%d checks, %d failed" % (CHECKS, FAILED))
            return 1 if FAILED else 0
        check("GetPackerCaps has the encrypt bit (512)", caps >= 0 and caps & 512, out)

        # 2. PackFilesW with the encrypt flag: the password is always asked for, also when the host's store has one for the name
        arc = root / "made-by-plugin.bolt"
        rc, out, err = host("--reg-reset", "--stored-file", wrongf, "--type-file", pw_nonl, "pack", arc, src, "6", "a.bin", "sub\\b.txt")
        check("pack with PK_PACK_ENCRYPT succeeds with the typed password", rc == 0 and "pack rc=0" in out, out + err)
        check("... the password dialog was shown and the host's store was not asked (a stored password is not used for a new archive)",
              "dialogs=1" in out and "stored_calls=0" in out, out)
        data = arc.read_bytes() if arc.exists() else b""
        check("... the file is a format 8 archive", data[:4] == b"BOLT"[:4] or data[4:6] == b"\x08\x00", data[:8])
        rc, out, err = run([str(linux), "list", "--password-file", str(pwf), str(arc)])
        check("the command line lists it with the same non-ASCII password", rc == 0 and "a.bin" in out and "b.txt" in out, out + err)
        rc, out, err = run([str(linux), "test", "--password-file", str(pwf), str(arc)])
        check("the command line verifies it", rc == 0, out + err)
        xo = root / "linux-out"
        xo.mkdir()
        rc, out, err = run([str(linux), "extract", "--password-file", str(pwf), "-o", str(xo), str(arc)])
        check("the command line extracts identical bytes", rc in (0, 1) and (xo / "a.bin").read_bytes() == a_bytes and
              (xo / "sub" / "b.txt").read_bytes() == b_bytes, out + err)
        rc, out, err = run([str(linux), "list", str(arc)], expected=(3,))
        check("without a secret the command line asks (exit 3)", rc == 3, "%d %s" % (rc, err[:100]))

        # 3. the plugin reads it: list, test, extract
        rc, out, err = host("--stored-file", pw_nonl, "list", arc)
        check("the plugin lists its own archive", rc == 0 and "open result=0" in out and "entry a.bin" in out and "entry sub\\b.txt" in out, out + err)
        rc, out, err = host("--stored-file", pw_nonl, "test", arc)
        check("the plugin tests it (PK_TEST)", rc == 0 and "process rc=0" in out, out + err)
        po = root / "plugin-out"
        po.mkdir()
        rc, out, err = host("--stored-file", pw_nonl, "extract", arc, po)
        check("the plugin extracts identical bytes", rc == 0 and (po / "a.bin").read_bytes() == a_bytes and
              (po / "sub" / "b.txt").read_bytes() == b_bytes, out + err)

        # 4. the password typed in the plugin's dialog (no callback)
        po2 = root / "plugin-out2"
        po2.mkdir()
        rc, out, err = host("--no-callback", "--type-file", pw_nonl, "extract", arc, po2)
        check("a typed password opens it (one dialog)", rc == 0 and "dialogs=1" in out and (po2 / "a.bin").read_bytes() == a_bytes, out + err)
        arc2 = root / "typed.bolt"
        rc, out, err = host("--reg-reset", "--no-callback", "--type-file", pw_nonl, "pack", arc2, src, "6", "c.txt")
        check("pack with a typed new password (typed twice) succeeds", rc == 0 and "pack rc=0" in out and "dialogs=1" in out, out + err)
        rc, out, err = run([str(linux), "test", "--password-file", str(pwf), str(arc2)])
        check("... and the command line verifies it with that password", rc == 0, out + err)

        # 5. a wrong password: the dialog is cancelled, or the wrong text is typed over and over; nothing is extracted
        wo = root / "wrong-out"
        wo.mkdir()
        rc, out, err = host("--no-callback", "--cancel", "extract", arc, wo)
        check("a cancelled password dialog fails to open (E_EABORTED, 21)", rc != 0 and "open result=21" in out and not any(wo.iterdir()), out + err)
        rc, out, err = host("--no-callback", "--type-file", wrongf, "extract", arc, wo)
        check("a wrong typed password is refused after four dialogs (E_BAD_DATA, 12)", rc != 0 and "open result=12" in out and "dialogs=4" in out and
              not any(wo.iterdir()), out + err)
        rc, out, err = host("--stored-file", wrongf, "--cancel", "list", arc)
        check("a wrong stored password falls back to the dialog", rc != 0 and "open result=21" in out and "dialogs=1" in out and "stored_calls=1" in out, out + err)

        # 6. append through the plugin to an encrypted archive: the flag is not needed, the password is the archive's
        before = arc.read_bytes()
        rc, out, err = host("--stored-file", pw_nonl, "pack", arc, src, "2", "c.txt")
        check("appending to an encrypted archive without the flag works", rc == 0 and "pack rc=0" in out, out + err)
        rc, out, err = run([str(linux), "list", "--password-file", str(pwf), str(arc)])
        check("... the command line lists all three entries", rc == 0 and "a.bin" in out and "b.txt" in out and "c.txt" in out, out + err)
        rc, out, err = run([str(linux), "test", "--password-file", str(pwf), str(arc)])
        check("... and verifies the appended archive", rc == 0, out + err)
        check("... the old bytes after the key header are kept (an append, not a rewrite)", arc.read_bytes()[:84] == before[:84])
        rc, out, err = host("--stored-file", wrongf, "--cancel", "pack", arc, src, "2", "c.txt")
        check("appending with a wrong password changes nothing", rc != 0 and arc.stat().st_size >= len(before), out + err)
        rc, out, err = run([str(linux), "test", "--password-file", str(pwf), str(arc)])
        check("... the archive still verifies", rc == 0, out + err)

        # 7. delete is not supported for encrypted archives, and the file is left as it was
        snap = arc.read_bytes()
        rc, out, err = host("--stored-file", pw_nonl, "delete", arc, "a.bin")
        check("DeleteFiles on an encrypted archive is refused (E_NOT_SUPPORTED, 24)", "delete rc=24" in out and arc.read_bytes() == snap, out + err)

        # 8. an encrypted archive is never made by adding to a plain one
        plain = root / "plain.bolt"
        rc, out, err = host("--reg-reset", "pack", plain, src, "2", "c.txt")
        check("a plain archive can still be made", rc == 0 and "pack rc=0" in out, out + err)
        snap = plain.read_bytes()
        rc, out, err = host("--stored-file", pw_nonl, "pack", plain, src, "6", "a.bin")
        check("PK_PACK_ENCRYPT onto an existing plain archive is refused (24) and changes nothing", "pack rc=24" in out and plain.read_bytes() == snap, out + err)
        rc, out, err = host("list", plain)
        check("the plugin still lists a plain archive without any secret", rc == 0 and "entry c.txt" in out and "dialogs=0" in out, out + err)

        # 9. a Linux-made archive opens through the plugin: a password (S1) and a key file (S2)
        lp = root / "linux-pw.bolt"
        rc, out, err = run([str(linux), "create", "--encrypt", "--kdf-profile", "fast", "--password-file", str(pwf), str(lp), "a.bin", "sub/b.txt"], cwd=src)
        check("(setup) the command line makes a password archive", rc == 0, out + err)
        lo = root / "lp-out"
        lo.mkdir()
        rc, out, err = host("--stored-file", pw_nonl, "extract", lp, lo)
        check("the plugin extracts a command-line password archive", rc == 0 and (lo / "a.bin").read_bytes() == a_bytes and
              (lo / "sub" / "b.txt").read_bytes() == b_bytes, out + err)
        lk = root / "linux-key.bolt"
        rc, out, err = run([str(linux), "create", "--encrypt", "--key-file", str(keyf), str(lk), "a.bin", "sub/b.txt"], cwd=src)
        check("(setup) the command line makes a key archive", rc == 0, out + err)
        ko = root / "lk-out"
        ko.mkdir()
        rc, out, err = host("--reg-keyfile", keyf, "--no-callback", "--cancel", "extract", lk, ko)
        check("the plugin extracts a command-line key archive with the key file of its settings (no dialog)",
              rc == 0 and "dialogs=0" in out and (ko / "a.bin").read_bytes() == a_bytes, out + err)
        rc, out, err = host("--reg-keyfile", root / "missing.key", "--no-callback", "--cancel", "list", lk)
        check("a missing key file fails to open the key archive (no dialog)", rc != 0 and "dialogs=0" in out, out + err)

        # 10. a key-file archive made by the plugin (the settings say key file); the command line opens it with that key
        ka = root / "plugin-key.bolt"
        rc, out, err = host("--reg-kind", "1", "--reg-keyfile", keyf, "--no-callback", "--cancel", "pack", ka, src, "6", "c.txt")
        check("pack with the settings 'key file' succeeds without a dialog", rc == 0 and "pack rc=0" in out and "dialogs=0" in out, out + err)
        rc, out, err = run([str(linux), "test", "--key-file", str(keyf), str(ka)])
        check("... and the command line verifies it with the key file", rc == 0, out + err)

        # 11. the options: method and level reach the archive
        pm = root / "fluff.bolt"
        rc, out, err = host("--reg-reset", "--reg-method", "3", "--reg-level", "5", "pack", pm, src, "2", "c.txt")
        check("pack with the settings 'Fluff, level 5' succeeds", rc == 0 and "pack rc=0" in out, out + err)
        rc, out, err = host("list", pm)
        check("... the entry's method is Fluff (3)", "entry c.txt" in out and "method=3" in out, out + err)
        rc, out, err = run([str(linux), "test", str(pm)])
        check("... and the command line verifies it", rc == 0, out + err)
        sm = root / "stored.bolt"
        rc, out, err = host("--reg-reset", "--reg-method", "0", "pack", sm, src, "2", "c.txt")
        rc2, out2, err2 = host("list", sm)
        check("the settings 'stored' give method 0", "method=0" in out2, out2 + err2)
        host("--reg-reset", "caps")
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print("check_wcx_enc_wine: %d checks, %d failed" % (CHECKS, FAILED))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
