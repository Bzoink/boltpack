#!/usr/bin/env python3
"""BoltPack Micro creator (src/frontend/micro/bpmk.c): host build under ASan/UBSan, and the 6502 build in sim65.

Every archive a creator writes is read back by the independent reference reader (test/micro_ref.py), and the
stored archives of the two builds must be identical byte for byte. Run by `make micro-creator-test`; the sim65
part is skipped when cc65 and sim65 are not installed.
"""
import os, random, re, shutil, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import micro_ref

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fails = 0
def check(cond, what):
    global fails
    print(("ok   " if cond else "FAIL ") + what)
    if not cond: fails += 1

def sh(cmd, cwd=None, inp=None, check_rc=True):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, input=inp)
    if check_rc and r.returncode != 0:
        sys.stderr.write(" ".join(cmd) + "\n" + r.stdout + r.stderr)
        raise SystemExit(2)
    return r

def gone(path):
    """no archive left: absent, or (where the library cannot delete) empty"""
    return not os.path.exists(path) or os.path.getsize(path) == 0

def make_files(d):
    random.seed(11)
    os.makedirs(d, exist_ok=True)
    sizes = [0, 1, 255, 511, 512, 513, 8191, 8192, 8193, 20000]
    words = [b"alpha", b"beta", b"gamma", b"delta", b"boltpack", b"archive"]
    for n in sizes:
        with open(os.path.join(d, "R%d.BIN" % n), "wb") as f:
            f.write(bytes(random.randrange(256) for _ in range(n)))
        with open(os.path.join(d, "T%d.TXT" % n), "wb") as f:
            t = b""
            while len(t) < n: t += random.choice(words) + b" "
            f.write(t[:n])
    return sizes

class Build:
    def __init__(self, label, prefix, native):
        self.label, self.prefix, self.native = label, prefix, native
    def run(self, args, cwd, inp=None):
        return sh(self.prefix + args, cwd=cwd, inp=inp, check_rc=False)

def test_build(b, work, sizes, compress):
    d = os.path.join(work, "files_" + b.label)
    os.makedirs(d, exist_ok=True)
    for f in os.listdir(os.path.join(work, "files")):
        shutil.copy(os.path.join(work, "files", f), d)
    stored = {}
    for code in (9, 11, 13):
        arc = "s%d.blm" % code
        names = sorted(f for f in os.listdir(d) if re.match(r"[RT]\d+\.(BIN|TXT)$", f))
        r = b.run(["-b", str(code), arc] + names, d)
        check(r.returncode == 0, "%s: stored archive, block code %d (%d files)" % (b.label, code, len(names)))
        try:
            ents = micro_ref.parse(open(os.path.join(d, arc), "rb").read())
            ok = len(ents) == len(names)
            for e in ents:
                orig = open(os.path.join(d, e["name"]), "rb").read()
                bs = 1 << code
                ok = ok and e["data"] == orig and e["method"] == 0 and e["block_code"] == code and \
                     len(e["blocks"]) == (len(orig) + bs - 1) // bs
            check(ok, "%s: block code %d archive read back identical by the reference reader" % (b.label, code))
        except micro_ref.MicroError as ex:
            check(False, "%s: reference reader rejected the archive: %s" % (b.label, ex))
        stored[code] = open(os.path.join(d, arc), "rb").read()
    if compress:
        names = ["T8193.TXT", "R8193.BIN", "T20000.TXT", "T0.TXT"]
        r = b.run(["-z", "-b", "12", "z.blm"] + names, d)
        check(r.returncode == 0, "%s: compressed archive" % b.label)
        try:
            ents = micro_ref.parse(open(os.path.join(d, "z.blm"), "rb").read())
            ok = [e["name"] for e in ents] == names
            for e in ents:
                ok = ok and e["data"] == open(os.path.join(d, e["name"]), "rb").read()
            check(ok and ents[0]["method"] == 1, "%s: compressed archive read back identical (BoltLite decoded by the reference reader)" % b.label)
            check(os.path.getsize(os.path.join(d, "z.blm")) < 8193 + 8193 + 20000 - 20000, "%s: the text compressed" % b.label)
        except micro_ref.MicroError as ex:
            check(False, "%s: reference reader rejected the compressed archive: %s" % (b.label, ex))
    # refusals leave no archive behind
    r = b.run(["bad.blm", "T1.TXT", "NOSUCH.TXT"], d)
    check(r.returncode != 0 and gone(os.path.join(d, "bad.blm")), "%s: a missing file is refused and no archive is left" % b.label)
    os.makedirs(os.path.join(d, "sub"), exist_ok=True)
    shutil.copy(os.path.join(d, "T1.TXT"), os.path.join(d, "sub", "t1.txt"))
    shutil.copy(os.path.join(d, "T1.TXT"), os.path.join(d, "t1.txt"))
    r = b.run(["dup.blm", "T1.TXT", "t1.txt"], d)
    check(r.returncode != 0 and gone(os.path.join(d, "dup.blm")), "%s: two names that differ only in case are refused" % b.label)
    if b.label == "host":
        r = b.run(["nested.blm", "T1.TXT", "sub/t1.txt"], d)
        try:
            ents = micro_ref.parse(open(os.path.join(d, "nested.blm"), "rb").read())
            check(r.returncode == 0 and [e["name"] for e in ents] == ["T1.TXT", "sub", "sub/t1.txt"] and
                  [e["type"] for e in ents] == ["file", "dir", "file"],
                  "host: nested input paths are preserved in Micro 1.2")
        except (micro_ref.MicroError, OSError) as ex:
            check(False, "host: nested path archive: %s" % ex)
    long = "L" * 64
    open(os.path.join(d, long), "wb").write(b"x")
    r = b.run(["long.blm", long], d)
    check(r.returncode != 0 and gone(os.path.join(d, "long.blm")), "%s: a 64-byte name is refused" % b.label)
    r = b.run(["-b", "14", "x.blm", "T1.TXT"], d)
    check(r.returncode != 0, "%s: block size code 14 is refused" % b.label)
    r = b.run(["x.blm"], d)
    check(r.returncode != 0, "%s: no files is refused" % b.label)
    r = b.run(["s9.blm", "T1.TXT"], d)               # an existing archive is replaced
    ents = micro_ref.parse(open(os.path.join(d, "s9.blm"), "rb").read()) if r.returncode == 0 else []
    check(r.returncode == 0 and [e["name"] for e in ents] == ["T1.TXT"], "%s: an existing archive is replaced" % b.label)
    return stored

def main():
    work = os.path.join(ROOT, "build", "micro-creator")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    sizes = make_files(os.path.join(work, "files"))
    src = os.path.join(work, "src")
    os.makedirs(src)
    for f in os.listdir(os.path.join(ROOT, "src", "core", "micro")):
        shutil.copy(os.path.join(ROOT, "src", "core", "micro", f), src)
    for f in os.listdir(os.path.join(ROOT, "src", "frontend", "micro")):
        shutil.copy(os.path.join(ROOT, "src", "frontend", "micro", f), src)

    cc = os.environ.get("CC", "cc")
    host = os.path.join(work, "bpmk_host")
    sh([cc, "-std=gnu99", "-O1", "-g", "-Wall", "-Wextra", "-fsanitize=address,undefined", "-fno-sanitize-recover=undefined",
        "-DMU_ENABLE_COMPRESS", "-I.", "-o", host, "bpmk.c", "bpmk_stdio.c", "micro_crc.c", "micro_enc.c"], cwd=src)
    hs = test_build(Build("host", [host], True), work, sizes, True)

    # interactive mode: the program asks for the names
    d = os.path.join(work, "files_host")
    r = sh([host], cwd=d, inp="ask.blm\nT1.TXT\nR511.BIN\n\n", check_rc=False)
    try:
        ents = micro_ref.parse(open(os.path.join(d, "ask.blm"), "rb").read())
        check(r.returncode == 0 and [e["name"] for e in ents] == ["T1.TXT", "R511.BIN"], "host: with no arguments it asks for the archive and file names")
    except (micro_ref.MicroError, OSError) as ex:
        check(False, "host: interactive mode: %s" % ex)

    if shutil.which("cl65") and shutil.which("sim65"):
        defs = ["-DMU_ASM_CRC16", "-DMU_ASM_NAME"]
        files = ["bpmk.c", "bpmk_stdio.c", "micro_crc.c", "micro_enc.c", "micro_asm_6502_crc_glue.c",
                 "micro_asm_6502_name_glue.c", "micro_asm_6502_crc.s", "micro_asm_6502_name.s"]
        sh(["cl65", "-t", "sim6502", "-Osir", "-I.", "-DMU_NO_LITE_ENCODE"] + defs + ["-o", "bpmk_6502", "-m", "stored.map"] + files, cwd=src)
        sh(["cl65", "-t", "sim6502", "-Osir", "-I.", "-DMU_ENABLE_COMPRESS"] + defs + ["-o", "bpmk_6502z_c"] + files, cwd=src)
        asm_files = files + ["micro_asm_6502_match.s", "micro_asm_6502_hash.s"]
        sh(["cl65", "-t", "sim6502", "-Osir", "-I.", "-DMU_ENABLE_COMPRESS", "-DMU_ASM_LITE_MATCH"] + defs +
           ["-o", "bpmk_6502z"] + asm_files, cwd=src)
        m = open(os.path.join(src, "stored.map")).read()
        code = ram = 0
        for mm in re.finditer(r"^(bpmk\S*|micro\S*)\.o:\n((?:\s+\S+\s+Offs=.*\n)+)", m, re.M):
            for l in mm.group(2).splitlines():
                p = l.split(); sz = int(p[2].split("=")[1], 16)
                if p[0] in ("CODE", "RODATA"): code += sz
                if p[0] in ("BSS", "DATA"): ram += sz
        print("     the stored-only 6502 creator: about %d bytes of code and constants, %d bytes of RAM (8 KB buffer included)" % (code, ram))
        # Compare the compressing builds across block boundaries and on data
        # that falls back to stored blocks.
        b = Build("6502", ["sim65", os.path.join(src, "bpmk_6502")], True)
        s6 = test_build(b, work, sizes, False)
        d6 = os.path.join(work, "files_6502")
        names = ["T511.TXT", "T8193.TXT", "R8193.BIN"]
        r_c = sh(["sim65", "-c", os.path.join(src, "bpmk_6502z_c"), "-z", "-b", "13", "zc.blm"] + names, cwd=d6, check_rc=False)
        r = sh(["sim65", "-c", os.path.join(src, "bpmk_6502z"), "-z", "-b", "13", "z6.blm"] + names, cwd=d6, check_rc=False)
        try:
            ents = micro_ref.parse(open(os.path.join(d6, "z6.blm"), "rb").read())
            check(r.returncode == 0 and [e["name"] for e in ents] == names and
                  all(e["method"] == 1 and e["data"] == open(os.path.join(d6, e["name"]), "rb").read() for e in ents),
                  "6502: the compressing build writes a BoltLite archive the reference reader decodes")
            check(r_c.returncode == 0 and open(os.path.join(d6, "zc.blm"), "rb").read() == open(os.path.join(d6, "z6.blm"), "rb").read(),
                  "6502: assembly assisted encoder emits the same compressed archive as the C encoder")
        except (micro_ref.MicroError, OSError, IndexError) as ex:
            check(False, "6502: compressing build: %s" % ex)
        cycles = [re.search(r"(\d+) cycles", p.stdout) for p in (r_c, r)]
        if all(cycles):
            c, asm = (int(m[1]) for m in cycles)
            print("     creator comparison: C %d cycles; 6502 assembly %d cycles; %+.1f%% fewer cycles" %
                  (c, asm, 100.0 * (c - asm) / c))
        check(all(s6[c] == hs[c] for c in hs), "6502 and host stored archives are identical byte for byte")
    else:
        print("     (cc65 or sim65 not installed: the 6502 build was skipped)")
    print("%d failures" % fails)
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
