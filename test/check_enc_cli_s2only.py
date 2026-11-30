#!/usr/bin/env python3
"""The key-file-only build of the encrypting CLI (make FRONTEND=hpux|irix|nextstep|sco|tru64 ENABLE_ENCRYPTION=1, which defaults
to ENC_S1=0: suite S2 only, strict C89, no passwords and no XChaCha20), built on a Linux host.

usage: python3 -I test/check_enc_cli_s2only.py PATH_TO_s2only_boltpack PATH_TO_full_linux_encrypting_boltpack [PATH_TO_s2only_boltpack_without_random_device]

Checks: keys work (create with every codec, a volume set, add, test, extract identical); archives are exchanged with the full
Linux program in both directions; a wrong or missing key is exit status 3; a key given for a plain archive is exit status 4;
a password, --cipher xchacha and a password archive are refused with a message that says why, and nothing is written.
With the third program (the same build with a random-device path that does not exist, as on a system with no /dev/urandom): keygen,
create and add fail closed and say how to continue; --entropy-file makes them work, a short or non-random file is refused, and
two runs with one file give different keys.
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import check_bp8_bytes as C

mini = os.path.abspath(sys.argv[1])
full = os.path.abspath(sys.argv[2])
nodev = os.path.abspath(sys.argv[3]) if len(sys.argv) > 3 else None
total = fails = 0


def check(name, ok, detail=""):
    global total, fails
    total += 1
    if not ok:
        fails += 1
        print("FAIL", name, detail)


def run(prog, args, cwd=None, stdin=b""):
    r = subprocess.run([prog] + args, capture_output=True, input=stdin, cwd=cwd, timeout=300)
    return r.returncode, r.stdout.decode(errors="replace"), r.stderr.decode(errors="replace")


def tree_ok(root, files):
    return all(os.path.exists(os.path.join(root, n)) and open(os.path.join(root, n), "rb").read() == d for n, d in files.items())


def main():
    with tempfile.TemporaryDirectory(prefix="s2only_") as d:
        files = {"a.txt": b"hello\n", "sub/b.bin": C.pattern(70000, 5), "sub/t.txt": b"abc " * 30000, "empty": b""}
        os.makedirs(os.path.join(d, "tree", "sub"))
        for n, data in files.items():
            open(os.path.join(d, "tree", n), "wb").write(data)
        key, key2 = os.path.join(d, "k.key"), os.path.join(d, "k2.key")
        rc, out, err = run(mini, ["keygen", key])
        check("keygen", rc == 0 and len(open(key, "rb").read()) == 65, err[:100])
        run(mini, ["keygen", key2])
        pw = os.path.join(d, "pw.txt")
        open(pw, "wb").write(b"correct horse\n")

        for label, args in (("default codec", []), ("stored", ["--store"]), ("BoltLite", ["--boltlite"]), ("BoltLZ", ["--boltlz"]),
                            ("Fluff", ["--fluff"]), ("volumes", ["-v", "16K"])):
            arc = os.path.join(d, "m_%s.bolt" % label.replace(" ", ""))
            rc, out, err = run(mini, ["create", "--encrypt", "--key-file", key] + args + [arc, "tree"], cwd=d)
            check("create (%s)" % label, rc == 0, "%d %s" % (rc, err[:120]))
            rc, out, err = run(mini, ["test", "--key-file", key, arc])
            check("test (%s)" % label, rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
            dest = os.path.join(d, "x_%s" % label.replace(" ", ""))
            os.mkdir(dest)
            rc, out, err = run(mini, ["extract", "-o", dest, "--key-file", key, arc])
            check("extract identical (%s)" % label, rc == 0 and tree_ok(os.path.join(dest, "tree"), files), "%d %s" % (rc, err[:100]))
            # the full Linux program reads what the key-file-only build wrote
            rc, out, err = run(full, ["test", "--key-file", key, arc])
            check("the full program tests it (%s)" % label, rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
            # and the other way round
            la = os.path.join(d, "l_%s.bolt" % label.replace(" ", ""))
            rc, out, err = run(full, ["create", "--encrypt", "--key-file", key] + args + [la, "tree"], cwd=d)
            rc2, out2, err2 = run(mini, ["test", "--key-file", key, la])
            check("the key-file-only build tests the full program's archive (%s)" % label, rc == 0 and rc2 == 0 and "OK" in out2, "%d %d %s" % (rc, rc2, err2[:100]))

        arc = os.path.join(d, "m_defaultcodec.bolt")
        open(os.path.join(d, "more.txt"), "wb").write(b"more\n")
        rc, out, err = run(mini, ["add", "--key-file", key, arc, "more.txt"], cwd=d)
        check("add", rc == 0 and "1 file added" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(mini, ["add", "--key-file", key, arc, "more.txt"], cwd=d)
        check("adding a name the archive already has is refused", rc == 1, "%d %s" % (rc, err[:100]))
        rc, out, err = run(full, ["test", "--key-file", key, arc])
        check("the full program tests the appended archive", rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(mini, ["list", "--key-file", key2, arc])
        check("a wrong key is exit status 3", rc == 3, "%d %s" % (rc, err[:100]))
        rc, out, err = run(mini, ["list", arc])
        check("no key and no terminal is exit status 3", rc == 3, "%d %s" % (rc, err[:100]))
        rc, out, err = run(mini, ["delete", "--key-file", key, arc, "more.txt"], cwd=d)
        check("delete is refused with a clear message", rc != 0 and "encrypted archive" in err, "%d %s" % (rc, err[:100]))
        plain = os.path.join(d, "plain.bolt")
        run(full, ["create", plain, "tree"], cwd=d)
        rc, out, err = run(mini, ["list", "--key-file", key, plain])
        check("a key given for a plain archive is exit status 4", rc == 4, "%d %s" % (rc, err[:100]))

        # what this build cannot do says why, and writes nothing
        out_arc = os.path.join(d, "none.bolt")
        for label, args in (("a password file", ["--password-file", pw]), ("--cipher xchacha", ["--cipher", "xchacha", "--key-file", key])):
            rc, out, err = run(mini, ["create", "--encrypt"] + args + [out_arc, "tree"], cwd=d)
            check("create with %s is refused with the reason" % label, rc == 1 and "key-file suite" in err and not os.path.exists(out_arc), "%d %s" % (rc, err[:140]))
        pa = os.path.join(d, "pw_made_by_full.bolt")
        rc, out, err = run(full, ["create", "--encrypt", "--kdf-profile", "fast", "--password-file", pw, pa, "tree"], cwd=d)
        check("setup: the full program makes a password archive", rc == 0, "%d %s" % (rc, err[:100]))
        rc, out, err = run(mini, ["list", "--password-file", pw, pa])
        check("a password archive is refused with the reason", rc != 0 and "key-file suite" in err, "%d %s" % (rc, err[:140]))
        if nodev:
            rnd = os.path.join(d, "rnd.bin")
            open(rnd, "wb").write(os.urandom(64))
            open(os.path.join(d, "short.bin"), "wb").write(os.urandom(20))
            open(os.path.join(d, "zero.bin"), "wb").write(bytes(100))
            nk = os.path.join(d, "nk.key")
            rc, out, err = run(nodev, ["keygen", nk])
            check("no device: keygen fails closed and says how to continue", rc == 1 and "--entropy-file" in err and not os.path.exists(nk), "%d %s" % (rc, err[:140]))
            for bad in ("short.bin", "zero.bin", "missing.bin"):
                rc, out, err = run(nodev, ["keygen", "--entropy-file", os.path.join(d, bad), nk])
                check("no device: %s is refused" % bad, rc == 1 and not os.path.exists(nk), "%d %s" % (rc, err[:140]))
            rc, out, err = run(nodev, ["keygen", "--entropy-file", rnd, nk])
            check("no device: keygen with an entropy file", rc == 0 and len(open(nk, "rb").read()) == 65, "%d %s" % (rc, err[:140]))
            rc, out, err = run(nodev, ["keygen", "--entropy-file", rnd, "--force", nk + "2"])
            check("no device: two runs with one file give different keys", rc == 0 and open(nk, "rb").read() != open(nk + "2", "rb").read())
            na = os.path.join(d, "nodev.bolt")
            rc, out, err = run(nodev, ["create", "--encrypt", "--key-file", nk, na, "tree"], cwd=d)
            check("no device: create fails closed, writes nothing, and says how to continue", rc == 1 and "--entropy-file" in err and not os.path.exists(na), "%d %s" % (rc, err[:140]))
            rc, out, err = run(nodev, ["create", "--encrypt", "--key-file", nk, "--entropy-file", rnd, na, "tree"], cwd=d)
            check("no device: create with an entropy file", rc == 0, "%d %s" % (rc, err[:140]))
            rc, out, err = run(full, ["test", "--key-file", nk, na])
            check("no device: the full program tests that archive", rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
            before = open(na, "rb").read()
            rc, out, err = run(nodev, ["add", "--key-file", nk, na, "more.txt"], cwd=d)
            check("no device: add fails closed and leaves the archive alone", rc == 1 and "--entropy-file" in err and open(na, "rb").read() == before, "%d %s" % (rc, err[:140]))
            rc, out, err = run(nodev, ["add", "--key-file", nk, "--entropy-file", rnd, na, "more.txt"], cwd=d)
            check("no device: add with an entropy file", rc == 0 and "1 file added" in out, "%d %s" % (rc, err[:140]))
            rc, out, err = run(nodev, ["test", "--key-file", nk, na])
            check("no device: reading needs no random source", rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
    print("check_enc_cli_s2only: %d checks, %d failed" % (total, fails))
    print("check_enc_cli_s2only: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
