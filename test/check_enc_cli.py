#!/usr/bin/env python3
"""The Linux CLI with encryption (make ENABLE_ENCRYPTION=1): reading encrypted archives.

usage: python3 -I test/check_enc_cli.py [--windows [--linux-enc PATH]] PATH_TO_boltpack_with_encryption [PATH_TO_default_boltpack]

--windows: the program under test is a Windows executable run through a wrapper script (Wine).  It skips what is Unix only (the
pseudo-terminal prompt, descriptors, file modes), says what it skipped, and with --linux-enc also exchanges archives with the
Linux CLI in both directions.

Archives are written by the Python oracle (test/bp8_bytes.py), so this checks the CLI against the format, not
against itself.  Covered: key files (raw, hex, with line endings) and descriptors; passwords from a file (with and
without a line ending), a descriptor, the environment and a terminal prompt (right, wrong then right, nothing); the
exit status 3 for a missing or wrong secret, without hanging when there is no terminal; exit status 4 and
--allow-plaintext for an archive that is not encrypted; keygen; that a secret cannot be given on the command line;
NFC normalisation of a typed password; and that a default build is unchanged.
"""
import os
import pty
import select
import signal
import stat
import subprocess
import sys
import tempfile
import time
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import bp8_bytes as B
import bp8_password as P
import check_bp8_bytes as C

WINDOWS = "--windows" in sys.argv       # the program is a Windows executable run through a wrapper (Wine): skip what is Unix only
LINUX_ENC = None                        # with --windows: the Linux encrypting CLI, for archives exchanged in both directions
if "--linux-enc" in sys.argv:
    k = sys.argv.index("--linux-enc")
    LINUX_ENC = os.path.abspath(sys.argv[k + 1])
    del sys.argv[k:k + 2]
sys.argv = [a for a in sys.argv if a != "--windows"]
bp = os.path.abspath(sys.argv[1])
bp_plain = os.path.abspath(sys.argv[2]) if len(sys.argv) > 2 else None
total = fails = 0
skipped = []


def skip(what):
    skipped.append(what)


def xok(rc):
    """An extraction's exit status: the Windows program reports 1 ("partial success") when it could not restore some
    attributes of what it extracted (a plain archive does the same under Wine), the Linux one when it meets Windows
    attribute entries; what matters then is that the files are identical, which the checks compare."""
    return rc == 0 or (WINDOWS and rc == 1)
PW = "correct horse battery staple"


def check(name, ok, detail=""):
    global total, fails
    total += 1
    if not ok:
        fails += 1
        print("FAIL", name, detail)


def run(args, stdin=b"", env=None, pass_fds=(), timeout=60, cwd=None):
    e = dict(os.environ)
    e.pop("BOLTPACK_PW", None)
    if env:
        e.update(env)
    r = subprocess.run([bp] + args, input=stdin, capture_output=True, timeout=timeout, env=e, pass_fds=pass_fds, cwd=cwd)
    return r.returncode, r.stdout.decode(errors="replace"), r.stderr.decode(errors="replace")


def prompted(args, answers, timeout=60, cwd=None):
    """Run the CLI on a pseudo-terminal; send each answer when a prompt shows; return (status, output)."""
    pid, fd = pty.fork()
    if pid == 0:
        if cwd:
            os.chdir(cwd)
        os.execv(bp, [bp] + args)
    out = b""
    sent = 0
    end = time.time() + timeout
    status = None
    while time.time() < end:
        r, _, _ = select.select([fd], [], [], 0.2)
        if r:
            try:
                data = os.read(fd, 4096)
            except OSError:
                data = b""
            if not data:
                break
            out += data
            if out.rstrip().endswith(b"assword:") and sent < len(answers):
                os.write(fd, answers[sent].encode() + b"\n" if answers[sent] is not None else b"\x04")
                sent += 1
                out += b"|"
        else:
            p, st = os.waitpid(pid, os.WNOHANG)
            if p:
                status = st
                break
    if status is None:
        for _ in range(100):                       # the child has closed its terminal: it is exiting
            p, st = os.waitpid(pid, os.WNOHANG)
            if p:
                status = st
                break
            time.sleep(0.05)
    if status is None:
        try:
            os.kill(pid, signal.SIGKILL)
        except OSError:
            pass
        _, status = os.waitpid(pid, 0)
        return -999, out.decode(errors="replace")
    return os.waitstatus_to_exitcode(status), out.decode(errors="replace")


def main():
    with tempfile.TemporaryDirectory(prefix="encli_") as d:
        def put(name, data, mode=None):
            p = os.path.join(d, name)
            open(p, "wb").write(data)
            if mode is not None:
                os.chmod(p, mode)
            return p

        ents = [C.entry("hello.txt", payload=b"Hello, BoltPack!\n"), C.entry("dir/big.bin", 6000, 1024, 3), C.entry("dir/", payload=b"", etype=4, flags=0xC1ED)]
        want = {b"hello.txt": b"Hello, BoltPack!\n", b"dir/big.bin": C.pattern(6000, 3)}
        s2 = put("s2.bp8", B.write_set(ents, C.KEY, 2, salt=C.SALT).volumes[0])
        s1 = put("s1.bp8", B.write_set(ents, C.KEY, 1, salt=C.SALT).volumes[0])
        e1 = put("e1.bp8", B.write_set(ents, P.password_bytes(PW.encode()), 1, kdf=1, norm=1, m=256, t=1, lanes=1, salt=C.SALT).volumes[0])
        raw_key = put("key.raw", C.KEY)
        hex_key = put("key.hex", C.KEY.hex().encode() + b"\n")
        crlf_key = put("key.crlf", C.KEY.hex().upper().encode() + b"\r\n")
        bad_key = put("key.bad", b"not a key")

        # ---- keys
        for label, kf in (("raw", raw_key), ("hex", hex_key), ("hex with CRLF", crlf_key)):
            for nm, arc in (("S2", s2), ("S1", s1)):
                rc, out, err = run(["list", "--key-file", kf, arc])
                check("key file (%s), %s: list" % (label, nm), rc == 0 and "hello.txt" in out and "dir/big.bin" in out, "%d %s %s" % (rc, out[:80], err[:80]))
        if WINDOWS:
            skip('key from a descriptor')
        else:
            rc, out, err = run(["list", "--key-fd", "3", s2], pass_fds=())
            r, w = os.pipe()
            os.write(w, C.KEY.hex().encode() + b"\n")
            os.close(w)
            rc, out, err = run(["list", "--key-fd", str(r), s2], pass_fds=(r,))
            os.close(r)
            check("key from a descriptor", rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:80]))
        rc, out, err = run(["list", "--key-fd", "0", s2], stdin=C.KEY.hex().encode() + b"\n")
        check("key from standard input (--key-fd 0)", rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:80]))
        rc, out, err = run(["list", "--key-file", bad_key, s2])
        check("a malformed key file is refused", rc == 1 and "32 bytes or 64" in err, "%d %s" % (rc, err[:80]))
        rc, out, err = run(["list", "--key-file", os.path.join(d, "missing"), s2])
        check("a missing key file is refused", rc == 1 and "cannot read" in err, "%d %s" % (rc, err[:80]))
        wrong = put("key.wrong", bytes(32).hex().encode())
        rc, out, err = run(["list", "--key-file", wrong, s2])
        check("a wrong key: exit 3 and a message", rc == 3 and "does not open" in err, "%d %s" % (rc, err[:100]))
        # extract and test
        outdir = os.path.join(d, "out")
        os.mkdir(outdir)
        rc, out, err = run(["extract", "-o", outdir, "--key-file", raw_key, s2])
        got = {}
        for root, _, files in os.walk(outdir):
            for f in files:
                got[os.path.relpath(os.path.join(root, f), outdir).encode()] = open(os.path.join(root, f), "rb").read()
        check("extract writes the decrypted files", xok(rc) and got == want, "%d %s %s" % (rc, sorted(got), err[:80]))
        rc, out, err = run(["test", "--key-file", raw_key, s1])
        check("test an encrypted archive", rc == 0 and "OK" in out, "%d %s %s" % (rc, out[-80:], err[:80]))
        rc, out, err = run(["info", "--key-file", raw_key, s2])
        check("info an encrypted archive", rc == 0, "%d %s" % (rc, err[:80]))

        # ---- passwords
        pwf = put("pw.lf", PW.encode() + b"\n")
        pwc = put("pw.crlf", PW.encode() + b"\r\n")
        pwn = put("pw.none", PW.encode())
        for nm, f in (("LF", pwf), ("CR LF", pwc), ("no line ending", pwn)):
            rc, out, err = run(["list", "--password-file", f, e1])
            check("password file (%s)" % nm, rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:100]))
        if WINDOWS:
            skip('password from a descriptor')
        else:
            r, w = os.pipe()
            os.write(w, PW.encode() + b"\n")
            os.close(w)
            rc, out, err = run(["list", "--password-fd", str(r), e1], pass_fds=(r,))
            os.close(r)
            check("password from a descriptor", rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", "--password-env", "BOLTPACK_PW", e1], env={"BOLTPACK_PW": PW})
        check("password from the environment", rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", "--password-fd", "0", e1], stdin=PW.encode() + b"\n")
        check("password from standard input (--password-fd 0)", rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", "--password-env", "BOLTPACK_PW", e1])
        check("an unset environment variable is refused", rc == 1 and "not set" in err, "%d %s" % (rc, err[:100]))
        badpw = put("pw.bad", b"not the password\n")
        t0 = time.time()
        rc, out, err = run(["list", "--password-file", badpw, e1])
        check("a wrong password: exit 3 and a message", rc == 3 and "does not open" in err, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", e1], stdin=b"")
        check("no secret and no terminal: exit 3, no hang", rc == 3 and "encrypted" in err and time.time() - t0 < 30, "%d %s" % (rc, err[:120]))
        rc, out, err = run(["extract", "-o", outdir, e1])
        check("extract without a secret and without a terminal: exit 3", rc == 3, "%d %s" % (rc, err[:100]))
        # a password containing a combining sequence is normalised like the typed composed one
        comp = "précis sécurité"
        e1n = put("e1n.bp8", B.write_set(ents, P.password_bytes(comp.encode()), 1, kdf=1, norm=1, m=256, t=1, lanes=1, salt=C.SALT).volumes[0])
        decomposed = put("pw.nfd", unicodedata_nfd(comp).encode() + b"\n")
        rc, out, err = run(["list", "--password-file", decomposed, e1n])
        check("a password typed with combining marks opens the archive made with the composed form (NFC)", rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", "--password-file", pwf, s2])
        check("a password given for an archive that needs a key: exit 3", rc == 3, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", "--key-file", raw_key, e1])
        check("a key given for an archive that needs a password: exit 3", rc == 3, "%d %s" % (rc, err[:100]))
        # a password that cannot be used
        empty = put("pw.empty", b"\n")
        rc, out, err = run(["list", "--password-file", empty, e1])
        check("an empty password is refused", rc == 1 and "not acceptable" in err, "%d %s" % (rc, err[:100]))
        # two sources
        rc, out, err = run(["list", "--password-file", pwf, "--key-file", raw_key, e1])
        check("two secret sources are refused", rc == 1 and "give one of" in err, "%d %s" % (rc, err[:100]))
        # the secret cannot be given on the command line
        for opt in ("--password", "--key", "--passphrase"):
            rc, out, err = run(["list", opt, PW, e1])
            check("%s is not an option" % opt, rc == 1 and "unknown option" in err, "%d %s" % (rc, err[:100]))

        # ---- the terminal prompt
        if WINDOWS:
            skip('terminal prompt')
        else:
            rc, out = prompted(["list", e1], [PW])
            check("prompt: the right password", rc == 0 and "hello.txt" in out, "%d %s" % (rc, out[-200:]))
            rc, out = prompted(["list", e1], ["wrong one", PW])
            check("prompt: a wrong password, then the right one", rc == 0 and "hello.txt" in out, "%d %s" % (rc, out[-200:]))
            rc, out = prompted(["list", e1], ["a", "b", "c"])
            check("prompt: three wrong passwords end with exit 3", rc == 3, "%d %s" % (rc, out[-200:]))
            rc, out = prompted(["list", e1], ["a" * 2100])
            check("prompt: a typed password that is far too long says so (not 'wrong password')", rc == 1 and "longer than 1,024" in out and "does not open" not in out, "%d %s" % (rc, out[-200:]))
            rc, out = prompted(["list", e1], [None])
            check("prompt: end of input ends with exit 3", rc == 3, "%d %s" % (rc, out[-200:]))
            rc, out = prompted(["list", e1], [PW])
            check("prompt: the password is not echoed to the terminal", rc == 0 and PW not in out and "Password:" in out, out[-200:])

        # ---- an archive that is not encrypted
        src = os.path.join(d, "plain_src")
        os.mkdir(src)
        open(os.path.join(src, "p.txt"), "wb").write(b"plain data\n")
        plain = os.path.join(d, "plain.bolt")
        rc, out, err = run(["create", "--store", "plain.bolt", "plain_src"], cwd=d)
        check("a plain archive can be created", rc == 0 and os.path.exists(plain), "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", plain])
        check("a plain archive is read without options", rc == 0 and "p.txt" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", "--password-file", pwf, plain])
        check("a plain archive with a password given: exit 4", rc == 4 and "not encrypted" in err and "--allow-plaintext" in err, "%d %s" % (rc, err[:140]))
        rc, out, err = run(["list", "--key-file", raw_key, plain])
        check("a plain archive with a key given: exit 4", rc == 4, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["list", "--password-file", pwf, "--allow-plaintext", plain])
        check("--allow-plaintext reads it", rc == 0 and "p.txt" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["extract", "-o", os.path.join(d, "o2"), "--key-file", raw_key, plain])
        check("extract of a plain archive with a key given writes nothing", rc == 4 and not os.path.exists(os.path.join(d, "o2", "plain_src", "p.txt")), "%d" % rc)

        # ---- keygen
        kg = os.path.join(d, "new.key")
        rc, out, err = run(["keygen", kg])
        txt = open(kg, "rb").read() if os.path.exists(kg) else b""
        check("keygen writes 64 hex digits and a line ending", rc == 0 and len(txt) == 65 and txt.endswith(b"\n") and all(c in b"0123456789abcdef" for c in txt[:64]), "%d %s" % (rc, err[:100]))
        if WINDOWS:
            skip('keygen mode 0600')
        else:
            check("keygen: mode 0600", os.path.exists(kg) and stat.S_IMODE(os.stat(kg).st_mode) == 0o600)
        rc2, out2, err2 = run(["keygen", kg])
        check("keygen does not replace an existing file", rc2 == 1 and "--force" in err2 and open(kg, "rb").read() == txt, "%d %s" % (rc2, err2[:100]))
        rc3, out3, err3 = run(["keygen", "--force", kg])
        check("keygen --force replaces it, with a different key", rc3 == 0 and open(kg, "rb").read() != txt, "%d %s" % (rc3, err3[:100]))
        check("keygen --force leaves no temporary file beside the key", [n for n in os.listdir(d) if n.startswith("new.key.new")] == [])
        key2 = bytes.fromhex(open(kg, "rb").read()[:64].decode())
        arc = put("viakeygen.bp8", B.write_set(ents, key2, 2, salt=C.SALT).volumes[0])
        rc, out, err = run(["list", "--key-file", kg, arc])
        check("a generated key opens an archive sealed with it", rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["keygen"])
        check("keygen needs a file name", rc == 1, "%d" % rc)
        # --entropy-file: random bytes mixed in (for a system with no random device; extra, and harmless, where there is one)
        ef = put("entropy.bin", os.urandom(64))
        ek = os.path.join(d, "ent.key")
        rc, out, err = run(["keygen", "--entropy-file", ef, ek])
        check("keygen with an entropy file", rc == 0 and len(open(ek, "rb").read()) == 65, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["keygen", "--entropy-file", ef, "--force", ek + "2"])
        check("two keygen runs with one entropy file give different keys", rc == 0 and open(ek, "rb").read() != open(ek + "2", "rb").read())
        for nm, data in (("short", os.urandom(20)), ("zeros", bytes(100)), ("one value", b"A" * 64)):
            bad_ef = put("entropy.%s" % nm.replace(" ", ""), data)
            rc, out, err = run(["keygen", "--entropy-file", bad_ef, os.path.join(d, "never.key")])
            check("an entropy file that is %s is refused" % nm, rc == 1 and "not usable" in err and not os.path.exists(os.path.join(d, "never.key")), "%d %s" % (rc, err[:100]))
        rc, out, err = run(["keygen", "--entropy-file", os.path.join(d, "no-such-file"), os.path.join(d, "never.key")])
        check("a missing entropy file is refused", rc == 1 and "entropy file" in err, "%d %s" % (rc, err[:100]))

        # ---- creating encrypted archives
        tree = os.path.join(d, "tree")
        os.makedirs(os.path.join(tree, "sub"))
        files = {"a.txt": b"hello\n", "sub/b.bin": C.pattern(70000, 5), "sub/t.txt": (b"abc " * 40000), "empty": b"", "sub/r.bin": __import__("random").Random(3).randbytes(120000)}
        for n, data in files.items():
            open(os.path.join(tree, n), "wb").write(data)
        os.symlink("a.txt", os.path.join(tree, "link"))

        def tree_matches(root):
            got = {}
            for r, _, fs in os.walk(root):
                for f in fs:
                    fp = os.path.join(r, f)
                    if not os.path.islink(fp):
                        got[os.path.relpath(fp, root)] = open(fp, "rb").read()
            if WINDOWS:
                got.pop("link", None)      # the Windows program does not archive the Unix symlink
                return got == files
            return got == files and os.readlink(os.path.join(root, "link")) == "a.txt"

        def make_and_read(label, create_args, read_args, oracle_secret, aead, kdf, extra_check=None):
            arc = os.path.join(d, "mk_%s.bolt" % label)
            rc, out, err = run(["create"] + create_args + [arc, "tree"], cwd=d)
            check("create %s: exit 0" % label, rc == 0 and os.path.exists(arc), "%d %s" % (rc, err[:140]))
            if rc != 0 or not os.path.exists(arc):
                return None
            data = open(arc, "rb").read()
            check("create %s: a format 8 volume, not readable as format 7" % label, data[4:6] == b"\x08\x00")
            rc, out, err = run(["list"] + read_args + [arc])
            check("create %s: list" % label, rc == 0 and "sub/b.bin" in out and (WINDOWS or "LINK" in out), "%d %s" % (rc, err[:100]))
            rc, out, err = run(["test"] + read_args + [arc])
            check("create %s: test" % label, rc == 0 and "OK" in out, "%d %s %s" % (rc, out[-100:], err[:100]))
            dest = os.path.join(d, "x_" + label)
            os.mkdir(dest)
            rc, out, err = run(["extract", "-o", dest] + read_args + [arc])
            check("create %s: extract restores the tree" % label, xok(rc) and tree_matches(os.path.join(dest, "tree")), "%d %s" % (rc, err[:100]))
            try:
                res = B.read_set([data], oracle_secret, compressed_ok=True)
                names = sorted(e["name"] for e in res.entries)
                check("create %s: the Python oracle verifies the archive (framing, tags, commits, table)" % label,
                      res.aead == aead and res.kdf == kdf and b"tree/sub/b.bin" in names, "%d %d %s" % (res.aead, res.kdf, names))
            except B.BpError as e:
                check("create %s: the Python oracle verifies the archive" % label, False, str(e))
            if extra_check:
                extra_check(data)
            return arc

        # a key: Ascon (E2) by default, XChaCha20 with --cipher xchacha
        make_and_read("key-ascon", ["--encrypt", "--key-file", raw_key], ["--key-file", raw_key], C.KEY, 2, 0)
        make_and_read("key-xchacha", ["--encrypt", "--cipher", "xchacha", "--key-file", hex_key, "--boltlite"], ["--key-file", raw_key], C.KEY, 1, 0)
        make_and_read("key-store", ["--encrypt", "--key-file", raw_key, "--store"], ["--key-file", raw_key], C.KEY, 2, 0)
        # a password: Argon2id with XChaCha20, the cost by profile
        pwb = P.password_bytes(PW.encode())

        def kdf_params(m, t):
            def f(data):
                import struct
                check("create password: key header says Argon2id m=%d t=%d lanes=1 norm_version 1" % (m, t),
                      data[37] == 1 and struct.unpack_from("<I", data, 40)[0] == m and struct.unpack_from("<H", data, 44)[0] == t and data[46] == 1 and data[47] == 1)
            return f
        make_and_read("pw-default", ["--encrypt", "--password-file", pwf], ["--password-file", pwf], pwb, 1, 1, kdf_params(65536, 3))
        make_and_read("pw-fast", ["--encrypt", "--kdf-profile", "fast", "--password-file", pwf], ["--password-file", pwf], pwb, 1, 1, kdf_params(19456, 2))
        make_and_read("pw-strong", ["--encrypt", "--kdf-profile", "strong", "--password-file", pwf], ["--password-file", pwf], pwb, 1, 1, kdf_params(262144, 4))
        # the password from the environment, with a decomposed spelling: the archive opens with the composed one
        env_pw = unicodedata_nfd(comp)
        arc = os.path.join(d, "mk_env.bolt")
        rc, out, err = run(["create", "--encrypt", "--password-env", "BOLTPACK_PW", arc, "tree"], env={"BOLTPACK_PW": env_pw}, cwd=d)
        check("create with a decomposed password from the environment", rc == 0, "%d %s" % (rc, err[:100]))
        compf = put("pw.comp", comp.encode() + b"\n")
        rc, out, err = run(["list", "--password-file", compf, arc])
        check("... opens with the composed spelling", rc == 0 and "a.txt" in out, "%d %s" % (rc, err[:100]))
        if WINDOWS:
            skip('typed password on a terminal (create)')
        else:
            # a password typed twice on a terminal
            arc = os.path.join(d, "mk_pty.bolt")
            rc, out = prompted(["create", "--encrypt", arc, "tree"], [PW, PW], cwd=d)
            check("create with a password typed twice", rc == 0 and os.path.exists(arc), "%d %s" % (rc, out[-200:]))
            rc, out, err = run(["list", "--password-file", pwf, arc])
            check("... the archive opens with that password", rc == 0 and "a.txt" in out, "%d %s" % (rc, err[:100]))
            arc2 = os.path.join(d, "mk_pty2.bolt")
            rc, out = prompted(["create", "--encrypt", arc2, "tree"], [PW, "something else"], cwd=d)
            check("create with two different passwords is refused and leaves nothing", rc == 1 and not os.path.exists(arc2), "%d %s" % (rc, out[-200:]))
        rc, out, err = run(["create", "--encrypt", os.path.join(d, "mk_none.bolt"), "tree"], cwd=d)
        check("create --encrypt with no secret and no terminal is refused", rc == 1 and "needs a password or key" in err and not os.path.exists(os.path.join(d, "mk_none.bolt")), "%d %s" % (rc, err[:140]))
        # volumes
        vdir = os.path.join(d, "vols")
        os.mkdir(vdir)
        rc, out, err = run(["create", "--encrypt", "--key-file", raw_key, "-v", "16K", os.path.join(vdir, "set.bolt"), "tree"], cwd=d)
        vfiles = sorted(os.listdir(vdir))
        check("create -v with --encrypt: several volumes (%s)" % ",".join(vfiles), rc == 0 and len(vfiles) >= 4, "%d %s" % (rc, err[:140]))
        rc, out, err = run(["list", "--key-file", raw_key, os.path.join(vdir, "set.bolt")])
        check("... the volume set lists", rc == 0 and "sub/b.bin" in out, "%d %s" % (rc, err[:140]))
        dest = os.path.join(d, "x_vols")
        os.mkdir(dest)
        rc, out, err = run(["extract", "-o", dest, "--key-file", raw_key, os.path.join(vdir, "set.bolt")])
        check("... and extracts", xok(rc) and tree_matches(os.path.join(dest, "tree")), "%d %s" % (rc, err[:140]))
        res = B.read_set([open(os.path.join(vdir, f), "rb").read() for f in vfiles], C.KEY, compressed_ok=True)
        check("... the oracle verifies the whole volume set (%d volumes)" % res.volume_count, res.volume_count == len(vfiles))
        # refused combinations
        for label, args in (("a target profile", ["--target-profile=linux-posix"]), ("the interchange profile", ["--interchange-profile-1"]),
                            ("Ascon with a password", ["--cipher", "ascon"])):
            sec = ["--password-file", pwf]
            rc, out, err = run(["create", "--encrypt"] + args + sec + [os.path.join(d, "mk_bad.bolt"), "tree"], cwd=d)
            check("--encrypt with %s is refused" % label, rc == 1 and not os.path.exists(os.path.join(d, "mk_bad.bolt")), "%d %s" % (rc, err[:120]))
        rc, out, err = run(["create", "--encrypt", "--kdf-profile", "bogus", "--password-file", pwf, os.path.join(d, "mk_bad.bolt"), "tree"], cwd=d)
        check("a bad --kdf-profile is refused", rc == 1)
        rc, out, err = run(["create", "--cipher", "ascon", os.path.join(d, "mk_bad.bolt"), "tree"], cwd=d)
        check("--cipher without --encrypt is refused", rc == 1 and "--encrypt" in err, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["add", "--encrypt", "--key-file", raw_key, os.path.join(d, "mk_key-ascon.bolt"), "tree/a.txt"], cwd=d)
        check("--encrypt with add is refused (add notices encryption itself)", rc == 1, "%d %s" % (rc, err[:100]))
        # a 64-bit default (Fluff) build still creates: BoltLZ is chosen
        rc, out, err = run(["create", "--encrypt", "--key-file", raw_key, os.path.join(d, "mk_default.bolt"), "tree"], cwd=d)
        check("create --encrypt with the default codec works", rc == 0, "%d %s" % (rc, err[:100]))

        # ---- findings of the code review, each as a regression check
        # a password or key given to create without --encrypt must not quietly make a plain archive
        pl = os.path.join(d, "noenc.bolt")
        rc, out, err = run(["create", "--key-file", raw_key, pl, "tree"], cwd=d)
        check("create with a key but without --encrypt is refused and writes nothing", rc == 1 and "--encrypt" in err and not os.path.exists(pl), "%d %s" % (rc, err[:140]))
        rc, out, err = run(["create", "--password-file", pwf, pl, "tree"], cwd=d)
        check("create with a password file but without --encrypt is refused", rc == 1 and not os.path.exists(pl), "%d %s" % (rc, err[:140]))
        # an option with an attached value is not echoed back
        rc, out, err = run(["list", "--password=hunter2-secret", s2])
        check("a mistyped --password=VALUE is refused without echoing the value", rc == 1 and "hunter2-secret" not in err and "unknown option" in err, "%d %s" % (rc, err[:140]))
        # delete with a secret given on a plain archive: refused (status 4), the archive unchanged
        dp = os.path.join(d, "del_plain.bolt")
        run(["create", "--store", dp, "tree"], cwd=d) if False else None
        if bp_plain:
            subprocess.run([bp_plain, "create", dp, "tree"], cwd=d, capture_output=True, timeout=60)
            before = open(dp, "rb").read()
            rc, out, err = run(["delete", "--key-file", raw_key, dp, "tree/a.txt"], cwd=d)
            check("delete with a key on a plain archive is exit status 4 and changes nothing", rc == 4 and open(dp, "rb").read() == before, "%d %s" % (rc, err[:140]))
            rc, out, err = run(["delete", "--allow-plaintext", "--key-file", raw_key, dp, "tree/a.txt"], cwd=d)
            check("... unless --allow-plaintext is given", rc == 0, "%d %s" % (rc, err[:140]))
        # keygen --force: a new private file, not the old file's permissions
        if not WINDOWS:
            fk = os.path.join(d, "shared.key")
            open(fk, "wb").write(b"old\n")
            os.chmod(fk, 0o644)
            rc, out, err = run(["keygen", "--force", fk])
            check("keygen --force on a file with wider permissions gives mode 0600", rc == 0 and stat.S_IMODE(os.stat(fk).st_mode) == 0o600 and len(open(fk, "rb").read()) == 65, "%d %s" % (rc, err[:100]))
            check("... and leaves no temporary file behind", [n for n in os.listdir(d) if n.startswith("shared.key.new")] == [])
        # many small files in small volumes: the table chunks must fit a volume
        mdir = os.path.join(d, "many")
        os.makedirs(os.path.join(mdir, "m"))
        for i in range(300):
            open(os.path.join(mdir, "m", "f%03d" % i), "wb").write(b"x")
        mv = os.path.join(d, "manyvols")
        os.mkdir(mv)
        rc, out, err = run(["create", "--encrypt", "--key-file", raw_key, "--store", "-v", "16K", os.path.join(mv, "set.bolt"), "m"], cwd=mdir)
        check("300 small files in 16 KiB volumes: create works", rc == 0, "%d %s" % (rc, err[:140]))
        rc, out, err = run(["test", "--key-file", raw_key, os.path.join(mv, "set.bolt")])
        check("... and the set tests clean (%d volumes)" % len(os.listdir(mv)), rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
        # replacing a larger encrypted volume set by a smaller one removes the leftover volumes of the old set
        big = os.path.join(d, "stale")
        os.mkdir(big)
        for i in range(3):
            run(["create", "--encrypt", "--key-file", raw_key, "--store", "-v", "16K", os.path.join(big, "s.bolt"), "m"] if i == 0 else
                ["create", "--encrypt", "--key-file", raw_key, "--store", "-v", "16K", os.path.join(big, "s.bolt"), "tree/a.txt"], cwd=mdir if i == 0 else d)
            if i == 0:
                first = sorted(os.listdir(big))
        after = sorted(os.listdir(big))
        check("a smaller encrypted set replaces a larger one without leaving its volumes (%s -> %s)" % (first, after), len(first) > 2 and after == ["s.bolt"], "%s %s" % (first, after))

        # ---- Fluff: the history across blocks, in a key archive, a password archive and a volume set
        fl_dir = os.path.join(d, "fl_src")
        os.makedirs(fl_dir)
        rnd = __import__("random").Random(8).randbytes(30000)
        flfiles = {"rep.bin": rnd * 8, "text.txt": (b"BoltPack encrypts every block. " * 3000)}
        for n, data in flfiles.items():
            open(os.path.join(fl_dir, n), "wb").write(data)
        sizes = {}
        for label, extra in (("key", ["--key-file", raw_key]), ("password", ["--password-file", pwf]), ("key, boltlz", ["--key-file", raw_key, "--boltlz"])):
            arc = os.path.join(d, "fl_%s.bolt" % label.replace(" ", "").replace(",", ""))
            codec = [] if label.endswith("boltlz") else ["--fluff"]
            rc, out, err = run(["create", "--encrypt"] + extra + codec + [arc, "fl_src"], cwd=d)
            check("create --encrypt --fluff (%s)" % label, rc == 0, "%d %s" % (rc, err[:140]))
            rc, out, err = run(["test"] + extra + [arc])
            check("... tests clean (%s)" % label, rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
            dest = os.path.join(d, "xfl_" + label.replace(" ", "").replace(",", ""))
            os.mkdir(dest)
            rc, out, err = run(["extract", "-o", dest] + extra + [arc])
            same = xok(rc) and all(open(os.path.join(dest, "fl_src", n), "rb").read() == data for n, data in flfiles.items())
            check("... and extracts identical (%s)" % label, same, "%d %s" % (rc, err[:100]))
            sizes[label] = os.path.getsize(arc)
            res = B.read_set([open(arc, "rb").read()], C.KEY if "key" in label else None, compressed_ok=True) if "key" in label else None
            if res is not None:
                check("... the oracle verifies it (%s, method %s)" % (label, sorted(set(r["method"] for r in res.records))), len(res.entries) >= 3)
        check("Fluff shrinks a repeated random block across blocks: %d bytes against %d with BoltLZ" % (sizes["key"], sizes["key, boltlz"]),
              sizes["key"] < sizes["key, boltlz"] // 2, str(sizes))
        fvd = os.path.join(d, "fl_vols")
        os.mkdir(fvd)
        rc, out, err = run(["create", "--encrypt", "--key-file", raw_key, "--fluff", "-v", "16K", os.path.join(fvd, "set.bolt"), "fl_src"], cwd=d)
        fvf = sorted(os.listdir(fvd))
        check("create --encrypt --fluff -v: several volumes (%d)" % len(fvf), rc == 0 and len(fvf) >= 2, "%d %s" % (rc, err[:140]))
        dest = os.path.join(d, "xfl_vols")
        os.mkdir(dest)
        rc, out, err = run(["extract", "-o", dest, "--key-file", raw_key, os.path.join(fvd, "set.bolt")])
        check("... the Fluff volume set extracts identical", xok(rc) and all(open(os.path.join(dest, "fl_src", n), "rb").read() == data for n, data in flfiles.items()), "%d %s" % (rc, err[:100]))

        # ---- add (append) to an encrypted archive
        extra_dir = os.path.join(d, "more")
        os.makedirs(os.path.join(extra_dir, "new"))
        newfiles = {"new/n1.txt": b"first addition\n", "new/n2.bin": C.pattern(40000, 9)}
        for n, data in newfiles.items():
            open(os.path.join(extra_dir, n), "wb").write(data)

        def stage(label, create_args):
            arc = os.path.join(d, "ad_%s.bolt" % label)
            rc, out, err = run(["create"] + create_args + [arc, "tree"], cwd=d)
            check("add setup %s: archive created" % label, rc == 0, "%d %s" % (rc, err[:100]))
            return arc

        for label, cargs, rargs, secret in (("key", ["--encrypt", "--key-file", raw_key], ["--key-file", raw_key], C.KEY),
                                            ("password", ["--encrypt", "--kdf-profile", "fast", "--password-file", pwf], ["--password-file", pwf], pwb)):
            arc = stage(label, cargs)
            before = open(arc, "rb").read()
            rc, out, err = run(["add"] + rargs + [arc, "new/n1.txt"], cwd=extra_dir)
            check("add (%s): one file" % label, rc == 0 and "1 file added" in out, "%d %s %s" % (rc, out[-80:], err[:120]))
            after = open(arc, "rb").read()
            check("add (%s): key header, set ID and salt are kept" % label, after[8:16] == before[8:16] and after[32:84] == before[32:84] and after[84:90] == before[84:90])
            rc, out, err = run(["add"] + rargs + ["--boltlite", arc, "new/n2.bin"], cwd=extra_dir)
            check("add (%s): a second file with another codec" % label, rc == 0, "%d %s" % (rc, err[:120]))
            rc, out, err = run(["test"] + rargs + [arc])
            check("add (%s): test passes" % label, rc == 0 and "OK" in out, "%d %s %s" % (rc, out[-80:], err[:100]))
            dest = os.path.join(d, "xa_" + label)
            os.mkdir(dest)
            rc, out, err = run(["extract", "-o", dest] + rargs + [arc])
            ok = xok(rc) and tree_matches(os.path.join(dest, "tree"))
            for n, data in newfiles.items():
                p = os.path.join(dest, n)
                ok = ok and os.path.exists(p) and open(p, "rb").read() == data
            check("add (%s): everything extracts (old and added files)" % label, ok, "%d %s" % (rc, err[:100]))
            res = B.read_set([open(arc, "rb").read()], secret, compressed_ok=True)
            check("add (%s): the oracle verifies it: revision 2, %d entries" % (label, len(res.entries)), res.revision == 2 and (WINDOWS or sum(1 for r in res.records if r["entry_type"] in (0, 3, 4)) == len(files) + len(newfiles) + 3),
                  "%d %d" % (res.revision, len(res.entries)))
            # nothing changes when the secret is wrong, missing, or the archive is damaged
            snap = open(arc, "rb").read()
            rc, out, err = run(["add", "--password-file", badpw, arc, "new/n1.txt"] if label == "password" else ["add", "--key-file", wrong, arc, "new/n1.txt"], cwd=extra_dir)
            check("add (%s) with a wrong secret: exit 3, archive untouched" % label, rc == 3 and open(arc, "rb").read() == snap, "%d %s" % (rc, err[:100]))
            rc, out, err = run(["add", arc, "new/n1.txt"], cwd=extra_dir, stdin=b"")
            check("add (%s) with no secret and no terminal: exit 3, archive untouched" % label, rc == 3 and open(arc, "rb").read() == snap, "%d %s" % (rc, err[:100]))
            bad = bytearray(snap)
            bad[len(bad) // 3] ^= 1
            badarc = put("ad_%s_bad.bolt" % label, bytes(bad))
            rc, out, err = run(["add"] + rargs + [badarc, "new/n1.txt"], cwd=extra_dir)
            check("add (%s) to a damaged archive: refused, archive untouched" % label, rc == 1 and open(badarc, "rb").read() == bytes(bad), "%d %s" % (rc, err[:100]))
            rc, out, err = run(["add"] + rargs + [arc, "new/n1.txt"], cwd=extra_dir)
            check("add (%s) of a name the archive already has is refused, archive untouched" % label, rc == 1 and open(arc, "rb").read() == snap, "%d %s" % (rc, err[:100]))
            os.makedirs(os.path.join(extra_dir, "fresh"), exist_ok=True)
            open(os.path.join(extra_dir, "fresh", "f.bin"), "wb").write(C.pattern(50000, 4))
            rc, out, err = run(["add"] + rargs + ["--fluff", arc, "fresh/f.bin"], cwd=extra_dir)
            check("add (%s) with --fluff works" % label, rc == 0 and "1 file added" in out, "%d %s" % (rc, err[:100]))
            rc, out, err = run(["test"] + rargs + [arc])
            check("... the archive with a Fluff addition tests clean (%s)" % label, rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
            dest = os.path.join(d, "xfa_" + label)
            os.mkdir(dest)
            rc, out, err = run(["extract", "-o", dest] + rargs + [arc])
            check("... and the Fluff addition extracts identical (%s)" % label, xok(rc) and open(os.path.join(dest, "fresh", "f.bin"), "rb").read() == C.pattern(50000, 4), "%d %s" % (rc, err[:100]))
        # an archive with a second hard link is not replaced (replacing it would break the link)
        if WINDOWS:
            skip("hard-link refusal (add)")
        else:
            arc = stage("link", ["--encrypt", "--key-file", raw_key])
            os.link(arc, arc + ".hardlink")
            before = open(arc, "rb").read()
            rc, out, err = run(["add", "--key-file", raw_key, arc, "new/n1.txt"], cwd=extra_dir)
            check("add: an archive with two hard links is refused and left alone", rc == 1 and "hard links" in err and open(arc, "rb").read() == before and
                  not [n for n in os.listdir(os.path.dirname(arc)) if ".bp_tmp." in n or n.startswith("bpa")], "%d %s" % (rc, err[:120]))
            os.unlink(arc + ".hardlink")
        # a typed password
        if WINDOWS:
            skip('typed password on a terminal (add)')
        else:
            arc = stage("pty", ["--encrypt", "--kdf-profile", "fast", "--password-file", pwf])
            rc, out = prompted(["add", arc, "new/n1.txt"], [PW], cwd=extra_dir)
            check("add with a typed password", rc == 0, "%d %s" % (rc, out[-200:]))
            rc, out = prompted(["add", arc, "new/n2.bin"], ["nope", PW], cwd=extra_dir)
            check("add with a wrong then the right typed password", rc == 0, "%d %s" % (rc, out[-200:]))
            rc, out, err = run(["test", "--password-file", pwf, arc])
            check("... both additions are there", rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
        # a plain archive with a secret given
        parc = os.path.join(d, "ad_plain.bolt")
        run(["create", "--store", parc, "plain_src"], cwd=d)
        psnap = open(parc, "rb").read()
        rc, out, err = run(["add", "--key-file", raw_key, parc, "new/n1.txt"], cwd=extra_dir)
        check("add to a plain archive with a key given: exit 4, untouched", rc == 4 and open(parc, "rb").read() == psnap, "%d %s" % (rc, err[:100]))
        rc, out, err = run(["add", parc, "new/n1.txt"], cwd=extra_dir)
        check("add to a plain archive as before", rc == 0, "%d %s" % (rc, err[:100]))
        # a set at the revision cap, and a volume set
        keys = B.Keys(2, 0x55, 0, 0, 0, 0, 0, C.SALT, C.KEY)
        top = B._write(keys, [C.entry("x.txt", payload=b"x")], b"cap", 0, None, B.CHUNK_LIMIT[2], 512, (1, 1, 1, 0), 4096, None)
        tarc = put("ad_cap.bolt", top.volumes[0])
        rc, out, err = run(["add", "--key-file", raw_key, tarc, "new/n1.txt"], cwd=extra_dir)
        check("add at revision 4096: refused (key budget), archive untouched", rc == 1 and "key budget" in err and open(tarc, "rb").read() == top.volumes[0], "%d %s" % (rc, err[:140]))
        rc, out, err = run(["add", "--key-file", raw_key, os.path.join(vdir, "set.bolt"), "new/n1.txt"], cwd=extra_dir)
        check("add to a volume set is refused", rc == 1 and "multi-volume" in err, "%d %s" % (rc, err[:140]))
        dsnap = open(os.path.join(d, "ad_key.bolt"), "rb").read()
        rc, out, err = run(["delete", "--key-file", raw_key, os.path.join(d, "ad_key.bolt"), "tree/a.txt"], cwd=d)
        check("delete from an encrypted archive is refused with a clear message and changes nothing", rc != 0 and "encrypted archive" in err and open(os.path.join(d, "ad_key.bolt"), "rb").read() == dsnap, "%d %s" % (rc, err[:140]))

        # ---- a key file at a path with non-ASCII letters
        ukey = put("n\u00e4m\u00e9-\u00e5\u4e2d.key", C.KEY)
        rc, out, err = run(["list", "--key-file", ukey, s2])
        check("a key file with a non-ASCII path", rc == 0 and "hello.txt" in out, "%d %s" % (rc, err[:100]))

        # ---- archives exchanged with the Linux CLI (Windows mode only): the same bytes in both directions, including a
        # password with non-ASCII letters (the Windows program must hand Argon2id the same UTF-8 the Linux one does)
        if WINDOWS and LINUX_ENC:
            pwu = put("pw.utf8", ("pr\u00e9cis s\u00e9curit\u00e9 \u4e2d\u6587\n").encode("utf-8"))
            def lrun(args, cwd=None):
                r = subprocess.run([LINUX_ENC] + args, capture_output=True, timeout=120, cwd=cwd)
                return r.returncode, r.stdout.decode(errors="replace"), r.stderr.decode(errors="replace")
            for label, cargs, sargs in (("key", ["--key-file", raw_key], ["--key-file", raw_key]),
                                        ("non-ASCII password", ["--kdf-profile", "fast", "--password-file", pwu], ["--password-file", pwu]),
                                        ("key, Fluff", ["--key-file", raw_key, "--fluff"], ["--key-file", raw_key])):
                tag = label.replace(" ", "").replace(",", "").replace("-", "")
                wa = os.path.join(d, "xw_%s.bolt" % tag)
                rc, out, err = run(["create", "--encrypt"] + cargs + [wa, "tree"], cwd=d)
                check("interop: Windows creates (%s)" % label, rc == 0, "%d %s" % (rc, err[:100]))
                rc, out, err = lrun(["test"] + sargs + [wa])
                check("interop: Linux tests the Windows archive (%s)" % label, rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
                dest = os.path.join(d, "xwd_" + tag)
                os.mkdir(dest)
                rc, out, err = lrun(["extract", "-o", dest] + sargs + [wa])
                check("interop: Linux extracts the Windows archive identical (%s)" % label, xok(rc) and tree_matches(os.path.join(dest, "tree")), "%d %s" % (rc, err[:100]))
                la = os.path.join(d, "xl_%s.bolt" % tag)
                rc, out, err = lrun(["create", "--encrypt"] + cargs + [la, "tree"], cwd=d)
                check("interop: Linux creates (%s)" % label, rc == 0, "%d %s" % (rc, err[:100]))
                rc, out, err = run(["test"] + sargs + [la])
                check("interop: Windows tests the Linux archive (%s)" % label, rc == 0 and "OK" in out, "%d %s" % (rc, err[:100]))
                dest = os.path.join(d, "xld_" + tag)
                os.mkdir(dest)
                rc, out, err = run(["extract", "-o", dest] + sargs + [la])
                check("interop: Windows extracts the Linux archive identical (%s)" % label, xok(rc) and tree_matches(os.path.join(dest, "tree")), "%d %s" % (rc, err[:100]))
            rc, out, err = run(["add", "--key-file", raw_key, os.path.join(d, "xl_key.bolt"), "tree/a.txt"], cwd=d)
            check("interop: Windows refuses to add a name a Linux archive already has", rc == 1, "%d %s" % (rc, err[:100]))

        # ---- a default build is unchanged
        if bp_plain:
            r = subprocess.run([bp_plain, "list", s2], capture_output=True, timeout=60)
            check("a default build refuses format 8 as before", r.returncode == 1 and b"not archive format 7" in r.stderr, r.stderr.decode()[:100])
            r = subprocess.run([bp_plain, "keygen", kg], capture_output=True, timeout=60)
            check("a default build has no keygen", r.returncode == 1 and b"not compiled in" in r.stderr, r.stderr.decode()[:100])
            r = subprocess.run([bp_plain, "list", "--key-file", raw_key, s2], capture_output=True, timeout=60)
            check("a default build does not know the secret options", r.returncode == 1 and b"unknown option" in r.stderr)
            r = subprocess.run([bp_plain, "list", plain], capture_output=True, timeout=60)
            check("a default build reads a plain archive", r.returncode == 0 and b"p.txt" in r.stdout)
    for w in skipped:
        print("SKIPPED (Windows mode):", w)
    print("check_enc_cli: %d checks, %d failed" % (total, fails))
    print("check_enc_cli: %s" % ("passed" if fails == 0 else "FAILED"))
    return 1 if fails else 0


def unicodedata_nfd(s):
    import unicodedata
    return unicodedata.normalize("NFD", s)


if __name__ == "__main__":
    sys.exit(main())
