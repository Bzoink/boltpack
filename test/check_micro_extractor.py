#!/usr/bin/env python3
"""BoltPack Micro extractor (src/frontend/micro/bpmx.c): host build under ASan/UBSan, and the 6502 build in sim65.

Archives come from the host creator and from the Python fixture writer (test/micro_ref.py); the extracted files must
be identical to the originals. Damaged, truncated and foreign archives, name mapping, existing files, unknown methods,
block sizes beyond the buffers and interactive mode are checked too. Run by `make micro-extractor-test`.
"""
import os, random, shutil, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import micro_ref

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fails = 0
def check(cond, what):
    global fails
    print(("ok   " if cond else "FAIL ") + what)
    if not cond: fails += 1

def sh(cmd, cwd=None, inp=None, check_rc=True):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, input=inp, errors="replace")
    if check_rc and r.returncode != 0:
        sys.stderr.write(" ".join(cmd) + "\n" + r.stdout + r.stderr)
        raise SystemExit(2)
    return r

def gone(path):
    return not os.path.exists(path) or os.path.getsize(path) == 0

def fresh(d):
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    return d

def same_tree(src, dst, names):
    return all(os.path.exists(os.path.join(dst, n)) and open(os.path.join(dst, n), "rb").read() == open(os.path.join(src, n), "rb").read() for n in names)

def run_tests(label, prefix, work, creator, small_prefix, utf8_host):
    files = os.path.join(work, "files")
    names = sorted(os.listdir(files))
    arcs = os.path.join(work, "arcs")
    ex = lambda args, cwd, inp=None: sh(prefix + args, cwd=cwd, inp=inp, check_rc=False)

    for arc in ("s9.blm", "s11.blm", "s13.blm", "z12.blm", "z13.blm"):
        d = fresh(os.path.join(work, "x_" + label + "_" + arc))
        r = ex([os.path.join(arcs, arc)], d)
        check(r.returncode == 0 and same_tree(files, d, names if arc.startswith("s") else ztext), "%s: %s extracts, every file identical (%d files)" % (label, arc, len(names) if arc.startswith("s") else len(ztext)))
    d = fresh(os.path.join(work, "t_" + label))
    r = ex(["-l", os.path.join(arcs, "s13.blm")], d)
    check(r.returncode == 0 and all(n in r.stdout for n in names[:5]) and "8193" in r.stdout and not os.listdir(d), "%s: -l lists names and sizes and writes nothing" % label)
    r = ex(["-t", os.path.join(arcs, "z13.blm")], d)
    check(r.returncode == 0 and "tested" in r.stdout and not os.listdir(d), "%s: -t decodes a compressed archive and writes nothing" % label)

    # damaged data: the file with the bad CRC is removed, the others are extracted
    blob = bytearray(open(os.path.join(arcs, "s13.blm"), "rb").read())
    ents = micro_ref.parse(bytes(blob))
    pos = blob.find(ents[7]["data"][:64])                  # inside the data of the eighth file
    blob[pos + 10] ^= 0x55
    open(os.path.join(arcs, "bad.blm"), "wb").write(bytes(blob))
    d = fresh(os.path.join(work, "bad_" + label))
    r = ex(["-t", os.path.join(arcs, "bad.blm")], d)
    check(r.returncode == 1 and "CRC error" in r.stdout, "%s: -t reports the damaged file" % label)
    r = ex([os.path.join(arcs, "bad.blm")], d)
    victim = ents[7]["name"]
    others = [n for n in names if n != victim]
    check(r.returncode == 1 and gone(os.path.join(d, victim)) and same_tree(files, d, others), "%s: the damaged file is removed and the others are extracted" % label)

    # truncated and foreign input
    full = open(os.path.join(arcs, "s13.blm"), "rb").read()
    ok = True
    for cut in (5, 9, 10, 30, 8300, len(full) - 1):
        open(os.path.join(arcs, "cut.blm"), "wb").write(full[:cut])
        d = fresh(os.path.join(work, "cut_" + label))
        r = ex(["-t", os.path.join(arcs, "cut.blm")], d)
        ok = ok and r.returncode == 1
    check(ok, "%s: a truncated archive is refused (6 cut points)" % label)
    open(os.path.join(arcs, "junk.blm"), "wb").write(bytes(random.Random(1).randrange(256) for _ in range(300)))
    r = ex(["-t", os.path.join(arcs, "junk.blm")], d)
    check(r.returncode == 1 and "not a BoltPack archive" in r.stdout, "%s: random bytes are not an archive" % label)
    open(os.path.join(arcs, "f7.blm"), "wb").write(b"BOLT\x07\x00" + bytes(26))
    r = ex(["-t", os.path.join(arcs, "f7.blm")], d)
    check(r.returncode == 1 and "version" in r.stdout, "%s: a format 7 file is reported as another version" % label)

    # existing files, and -f
    d = fresh(os.path.join(work, "exist_" + label))
    open(os.path.join(d, names[0]), "wb").write(b"keep me")
    r = ex([os.path.join(arcs, "s13.blm")], d)
    check(r.returncode == 1 and "exists" in r.stdout and open(os.path.join(d, names[0]), "rb").read() == b"keep me" and same_tree(files, d, names[1:]),
          "%s: an existing file is skipped and reported, the rest extracted" % label)
    r = ex(["-f", os.path.join(arcs, "s13.blm")], d)
    check(r.returncode == 0 and same_tree(files, d, names), "%s: -f replaces it" % label)

    # names, unknown methods
    special = micro_ref.build_archive([(b"plain.txt", b"hello", 0), ("caf\u00e9.txt".encode(), b"accent", 0), (b"odd.bin", b"method two", 2), (b"last.txt", b"end", 0)])
    open(os.path.join(arcs, "special.blm"), "wb").write(special)
    d = fresh(os.path.join(work, "sp_" + label))
    r = ex([os.path.join(arcs, "special.blm")], d)
    got = lambda n: open(os.path.join(d, n), "rb").read() if os.path.exists(os.path.join(d, n)) else None
    check(r.returncode == 1 and got("plain.txt") == b"hello" and got("last.txt") == b"end" and gone(os.path.join(d, "odd.bin")) and "unsupported method" in r.stdout,
          "%s: an unknown method is reported and the other files are still extracted" % label)
    if utf8_host:
        check(got("caf\u00e9.txt") == b"accent", "%s: a UTF-8 name is kept on a host that holds it" % label)
    else:
        check(got("caf\u00e9.txt") is None and "cannot hold the name" in r.stdout, "%s: a name the system cannot hold is skipped and reported, never changed" % label)

    # interactive
    d = fresh(os.path.join(work, "ask_" + label))
    r = ex([], d, inp=os.path.join(arcs, "s9.blm") + "\n")
    check(r.returncode == 0 and same_tree(files, d, names), "%s: with no arguments it asks for the archive name" % label)

    if small_prefix:
        d = fresh(os.path.join(work, "small_" + label))
        r = sh(small_prefix + [os.path.join(arcs, "s13.blm")], cwd=d, check_rc=False)
        check(r.returncode == 1 and "larger than this program's buffers" in r.stdout, "%s: blocks larger than the buffers are reported (small-buffer build)" % label)
        r = sh(small_prefix + [os.path.join(arcs, "s9.blm")], cwd=d, check_rc=False)
        check(r.returncode == 0 and same_tree(files, d, names), "%s: block code 9 archive reads in the small-buffer build" % label)

def main():
    global ztext
    work = os.path.join(ROOT, "build", "micro-extractor")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    random.seed(5)
    files = os.path.join(work, "files"); os.makedirs(files)
    words = [b"alpha", b"beta", b"gamma", b"delta", b"boltpack", b"archive"]
    for n in (0, 1, 255, 511, 512, 513, 8191, 8192, 8193, 20000):
        open(os.path.join(files, "R%d.BIN" % n), "wb").write(bytes(random.randrange(256) for _ in range(n)))
        t = b""
        while len(t) < n: t += random.choice(words) + b" "
        open(os.path.join(files, "T%d.TXT" % n), "wb").write(t[:n])
    src = os.path.join(work, "src"); os.makedirs(src)
    for d in ("src/core/micro", "src/frontend/micro"):
        for f in os.listdir(os.path.join(ROOT, d)): shutil.copy(os.path.join(ROOT, d, f), src)
    cc = os.environ.get("CC", "cc")
    asan = ["-std=gnu99", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined", "-I."]
    mk = os.path.join(work, "bpmk"); mx = os.path.join(work, "bpmx")
    sh([cc] + asan + ["-DMU_ENABLE_COMPRESS", "-o", mk, "bpmk.c", "bpmk_stdio.c", "micro_crc.c", "micro_enc.c"], cwd=src)
    sh([cc] + asan + ["-DBPMX_UTF8_PASSTHROUGH", "-o", mx, "bpmx.c", "bpmx_stdio.c", "micro_crc.c", "micro_dec.c"], cwd=src)
    arcs = os.path.join(work, "arcs"); os.makedirs(arcs)
    names = sorted(os.listdir(files))
    for code in (9, 11, 13):
        sh([mk, "-b", str(code), os.path.join(arcs, "s%d.blm" % code)] + names, cwd=files)
    ztext = [n for n in names if n.startswith("T") or n.startswith("R")]
    sh([mk, "-z", "-b", "12", os.path.join(arcs, "z12.blm")] + ztext, cwd=files)
    sh([mk, "-z", os.path.join(arcs, "z13.blm")] + ztext, cwd=files)
    run_tests("host", [mx], work, mk, None, True)

    if shutil.which("cl65") and shutil.which("sim65"):
        defs = ["-DMU_ASM_CRC16", "-DMU_ASM_NAME", "-DMU_ASM_LITE_DECODE"]
        objs = ["bpmx.c", "bpmx_stdio.c", "micro_crc.c", "micro_dec.c", "micro_asm_6502_crc_glue.c", "micro_asm_6502_name_glue.c",
                "micro_asm_6502_dec_glue.c", "micro_asm_6502_crc.s", "micro_asm_6502_name.s", "micro_asm_6502_dec.s"]
        sh(["cl65", "-t", "sim6502", "-Osir", "-I."] + defs + ["-o", "bpmx_6502", "-m", "x.map"] + objs, cwd=src)
        sh(["cl65", "-t", "sim6502", "-Osir", "-I.", "-DMU_BUF_CODE=11"] + defs + ["-o", "bpmx_6502s"] + objs, cwd=src)
        import re
        m = open(os.path.join(src, "x.map")).read()
        code = ram = 0
        for mm in re.finditer(r"^(bpmx\S*|micro\S*)\.o:\n((?:\s+\S+\s+Offs=.*\n)+)", m, re.M):
            for l in mm.group(2).splitlines():
                p = l.split(); sz = int(p[2].split("=")[1], 16)
                if p[0] in ("CODE", "RODATA"): code += sz
                if p[0] in ("BSS", "DATA"): ram += sz
        print("     the 6502 extractor: about %d bytes of code and constants, %d bytes of RAM (two 8 KB buffers included)" % (code, ram))
        run_tests("6502", ["sim65", os.path.join(src, "bpmx_6502")], work, mk, ["sim65", os.path.join(src, "bpmx_6502s")], False)
    else:
        print("     (cc65 or sim65 not installed: the 6502 build was skipped)")
    print("%d failures" % fails)
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
