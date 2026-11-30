#!/usr/bin/env python3
"""BoltPack Micro creator for CP/M-80 (src/frontend/micro/bpmk_cpm.c), built with SDCC and run in RunCPM.

Every archive is read back by the reference reader (test/micro_ref.py). A CP/M file is a whole number of 128-byte
records, so the expected data of a host file is the file padded with ^Z to a record boundary (which is how RunCPM
presents it); the archive itself is padded to whole records after its end marker.
Run by `make micro-cpm-test`. Needs sdcc, sdasz80 and RunCPM (RUNCPM_DIR, default
/media/lagring3/boltpack-toolchains: a directory with RunCPM, CCP-DR.64K and A/0).
"""
import os, random, shutil, subprocess, sys, time
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import micro_ref

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
fails = 0
def check(cond, what):
    global fails
    print(("ok   " if cond else "FAIL ") + what)
    if not cond: fails += 1

def sh(cmd, cwd=None):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(" ".join(cmd) + "\n" + r.stdout + r.stderr)
        raise SystemExit(2)
    return r

def ihx2com(path, out, base=0x100):
    mem = {}
    for line in open(path):
        line = line.strip()
        if line.startswith(":") and int(line[7:9], 16) == 0:
            n = int(line[1:3], 16); a = int(line[3:7], 16)
            for i in range(n): mem[a + i] = int(line[9 + 2 * i:11 + 2 * i], 16)
    open(out, "wb").write(bytes(mem.get(a, 0) for a in range(base, max(mem) + 1)))

def build_prog(src, ihx, files, defs, asm):
    for f in files:
        sh(["sdcc", "-mz80", "--opt-code-size", "-c"] + defs + ["-I.", f + ".c"], src)
    for f in asm:
        sh(["sdasz80", "-plosgff", f + ".s"], src)
    rels = ["micro_cpm_asm.rel"] + [f + ".rel" for f in files] + [f + ".rel" for f in asm if f != "micro_cpm_asm"]
    sh(["sdcc", "-mz80", "--no-std-crt0", "--code-loc", "0x0110", "--data-loc", "0x4000"] + rels + ["-o", ihx], src)

def build(work):
    src = os.path.join(work, "src")
    os.makedirs(src)
    for d in ("src/core/micro", "src/frontend/micro"):
        for f in os.listdir(os.path.join(ROOT, d)):
            shutil.copy(os.path.join(ROOT, d, f), src)
    build_prog(src, "bpmk.ihx", ["bpmk", "bpmk_cpm", "micro_cpm", "micro_crc", "micro_enc", "micro_asm_z80_crc_glue", "micro_asm_z80_name_glue"],
               ["-DMU_NO_LITE_ENCODE", "-DMU_ASM_CRC16", "-DMU_ASM_NAME"], ["micro_asm_z80_crc", "micro_asm_z80_name", "micro_cpm_asm"])
    build_prog(src, "bpmx.ihx", ["bpmx", "bpmx_cpm", "micro_cpm", "micro_crc", "micro_dec", "micro_asm_z80_crc_glue", "micro_asm_z80_dec_glue", "micro_asm_z80_name_glue"],
               ["-DMU_ASM_CRC16", "-DMU_ASM_LITE_DECODE", "-DMU_ASM_NAME"], ["micro_asm_z80_crc", "micro_asm_z80_dec", "micro_asm_z80_name", "micro_cpm_asm"])
    ihx2com(os.path.join(src, "bpmk.ihx"), os.path.join(work, "BPMK.COM"))
    ihx2com(os.path.join(src, "bpmx.ihx"), os.path.join(work, "BPMX.COM"))
    return os.path.getsize(os.path.join(work, "BPMK.COM")), os.path.getsize(os.path.join(work, "BPMX.COM"))

def padded(b):
    return b + b"\x1a" * ((-len(b)) % 128)

def run_cpm(rc, cmds, stdin_extra=None):
    """Run CP/M commands in RunCPM: each command, a pause, then exit."""
    inp = b""
    p = subprocess.Popen(["./RunCPM"], cwd=rc, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    for c in cmds:
        p.stdin.write(c.encode() + b"\r"); p.stdin.flush(); time.sleep(1.2)
        if stdin_extra and c.startswith(stdin_extra[0]):
            for line in stdin_extra[1]:
                p.stdin.write(line.encode() + b"\r"); p.stdin.flush(); time.sleep(0.6)
            time.sleep(1.0)
    p.stdin.write(b"exit\r"); p.stdin.flush()
    try:
        out = p.communicate(timeout=30)[0]
    except subprocess.TimeoutExpired:
        p.kill(); out = p.communicate()[0]
    return out.decode("latin-1")

def main():
    runcpm = os.environ.get("RUNCPM_DIR", "/media/lagring3/boltpack-toolchains")
    runcpm_run = os.path.join(runcpm, "runcpm-run")
    if not (shutil.which("sdcc") and shutil.which("sdasz80") and os.path.exists(os.path.join(runcpm_run, "RunCPM"))):
        print("     (sdcc or RunCPM not found: the CP/M test was skipped)")
        return 0
    work = os.path.join(ROOT, "build", "micro-cpm")
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    size_k, size_x = build(work)
    print("     BPMK.COM: %d bytes, BPMX.COM: %d bytes" % (size_k, size_x))
    rc = os.path.join(work, "rc")
    os.makedirs(rc)
    shutil.copy(os.path.join(runcpm_run, "RunCPM"), rc)
    shutil.copy(os.path.join(runcpm_run, "CCP-DR.64K"), rc)
    os.makedirs(os.path.join(rc, "A", "0"))
    drive = os.path.join(rc, "A", "0")
    shutil.copy(os.path.join(work, "BPMK.COM"), drive)
    shutil.copy(os.path.join(work, "BPMX.COM"), drive)

    random.seed(3)
    sizes = {"F1.BIN": 1, "F2.BIN": 100, "F3.BIN": 128, "F4.BIN": 129, "F5.BIN": 1000, "F6.BIN": 8200, "F7.TXT": 0}
    orig = {}
    for n, s in sizes.items():
        data = bytes(random.randrange(256) for _ in range(s))
        if n.endswith(".TXT"): data = b""
        open(os.path.join(drive, n), "wb").write(data)
        orig[n] = padded(data)
    open(os.path.join(drive, "T1.TXT"), "wb").write(b"hello hello world\n" * 40)
    orig["T1.TXT"] = padded(b"hello hello world\n" * 40)

    cmds = ["bpmk a13.blm f1.bin f2.bin f3.bin f4.bin f5.bin f6.bin t1.txt",
            "bpmk -b 9 a9.blm f5.bin f6.bin",
            "bpmk bad.blm f1.bin nosuch.bin",
            "bpmk dup.blm f1.bin a:f1.bin",
            "bpmk a13.blm t1.txt"]
    out = run_cpm(rc, cmds)
    names = ["F1.BIN", "F2.BIN", "F3.BIN", "F4.BIN", "F5.BIN", "F6.BIN", "T1.TXT"]

    def parse(n):
        try:
            return micro_ref.parse(open(os.path.join(drive, n), "rb").read())
        except (micro_ref.MicroError, OSError) as ex:
            print("     " + n + ": " + str(ex))
            return None
    # a13.blm was made twice; the last command replaced it with one file
    e = parse("A13.BLM")
    check(e is not None and [x["name"] for x in e] == ["T1.TXT"] and e[0]["data"] == orig["T1.TXT"], "an existing archive is replaced")
    out2 = run_cpm(rc, ["bpmk a13.blm f1.bin f2.bin f3.bin f4.bin f5.bin f6.bin t1.txt f7.txt"])
    e = parse("A13.BLM")
    ok = e is not None and [x["name"] for x in e] == names + ["F7.TXT"]
    if ok:
        for x in e:
            ok = ok and x["data"] == orig[x["name"]] and x["method"] == 0 and len(x["blocks"]) == (len(orig[x["name"]]) + 8191) // 8192
    check(ok, "stored archive of eight files (sizes 0 to 8200, block code 13): contents padded to records, read back identical")
    arc = open(os.path.join(drive, "A13.BLM"), "rb").read()
    check(len(arc) % 128 == 0, "the archive is a whole number of records (%d bytes)" % len(arc))
    e = parse("A9.BLM")
    ok = e is not None and [x["name"] for x in e] == ["F5.BIN", "F6.BIN"]
    if ok:
        ok = all(x["data"] == orig[x["name"]] and x["block_code"] == 9 and len(x["blocks"]) == (len(orig[x["name"]]) + 511) // 512 for x in e)
    check(ok, "block code 9 archive read back identical")
    check(not os.path.exists(os.path.join(drive, "BAD.BLM")), "a missing file is refused and no archive is left")
    check("cannot read" in out, "  and the program says so")
    check(not os.path.exists(os.path.join(drive, "DUP.BLM")), "two names that differ only in drive letter are refused")
    # interactive: no arguments
    out3 = run_cpm(rc, ["bpmk"], stdin_extra=("bpmk", ["ask.blm", "t1.txt", "f1.bin", ""]))
    e = parse("ASK.BLM")
    check(e is not None and [x["name"] for x in e] == ["T1.TXT", "F1.BIN"] and e[0]["data"] == orig["T1.TXT"], "with no arguments it asks for the archive and file names")

    # ---- the extractor, BPMX.COM
    cc = os.environ.get("CC", "cc")
    hostmk = os.path.join(work, "bpmk_host")
    sh([cc, "-std=gnu99", "-O1", "-DMU_ENABLE_COMPRESS", "-I.", "-o", hostmk, "bpmk.c", "bpmk_stdio.c", "micro_crc.c", "micro_enc.c"], os.path.join(work, "src"))
    ex = os.path.join(work, "ex"); os.makedirs(ex)
    texts = {}
    rr = random.Random(9)
    words = [b"alpha", b"beta", b"gamma", b"delta", b"boltpack", b"archive"]
    for n in (300, 8193, 20000):
        t = b""
        while len(t) < n: t += rr.choice(words) + b" "
        open(os.path.join(ex, "T%d.TXT" % n), "wb").write(t[:n])
        texts["T%d.TXT" % n] = padded(t[:n])
    open(os.path.join(ex, "R1.BIN"), "wb").write(bytes(rr.randrange(256) for _ in range(5000)))
    texts["R1.BIN"] = padded(open(os.path.join(ex, "R1.BIN"), "rb").read())
    sh([hostmk, "-z", os.path.join(drive, "Z13.BLM")] + sorted(texts), ex)       # BoltLite, 8 KB blocks
    sh([hostmk, "-b", "11", os.path.join(drive, "S11.BLM")] + sorted(texts), ex)  # stored, 2 KB blocks

    # damaged copy of the compressed archive
    z = bytearray(open(os.path.join(drive, "Z13.BLM"), "rb").read())
    z[len(z) // 2] ^= 0x5A
    open(os.path.join(drive, "DAM.BLM"), "wb").write(bytes(z))
    special = micro_ref.build_archive([(b"OK.TXT", b"fine", 0), (b"LONGNAMEX.TXT", b"too long", 0), (b"a b.txt", b"space", 0),
                                       (b"x.y.z", b"dots", 0), (b"lower.txt", b"folded", 0), ("caf\u00e9.txt".encode(), b"accent", 0)])
    open(os.path.join(drive, "SPEC.BLM"), "wb").write(special)

    out = run_cpm(rc, ["bpmx -l s11.blm", "bpmx -t z13.blm", "bpmx z13.blm", "bpmx s11.blm", "bpmx -f s11.blm", "bpmx -t dam.blm", "bpmx spec.blm", "bpmx nosuch.blm"])
    for n, exp in texts.items():
        p = os.path.join(drive, n)
        check(os.path.exists(p) and open(p, "rb").read() == exp, "BPMX: %s extracted from the BoltLite archive, identical (padded to records)" % n)
    check("T8193.TXT" in out and "8193" in out and "stored" in out, "BPMX: -l lists names, sizes and methods")
    check("4 files tested" in out, "BPMX: -t decodes the compressed archive with the Z80 decoder")
    check("skipped, the file exists" in out and "4 skipped" in out, "BPMX: existing files are skipped and reported")
    check("CRC error" in out or "damaged data" in out, "BPMX: a damaged archive is detected")
    for n, exp in (("OK.TXT", b"fine"), ("LOWER.TXT", b"folded")):
        p = os.path.join(drive, n)
        check(os.path.exists(p) and open(p, "rb").read() == padded(exp), "BPMX: %s extracted (a lower case name is folded to upper case)" % n)
    check("cannot hold the name: LONGNAMEX.TXT" in out and "cannot hold the name: a b.txt" in out and "cannot hold the name: x.y.z" in out and "cannot hold the name: caf??.txt" in out,
          "BPMX: names that do not fit 8.3 or hold other characters are skipped and reported, none changed")
    check("cannot open NOSUCH.BLM" in out, "BPMX: a missing archive is reported")
    # a round trip inside CP/M: create, delete the originals, extract
    out = run_cpm(rc, ["bpmk rt.blm t300.txt r1.bin", "era t300.txt", "era r1.bin", "bpmx rt.blm", "bpmx -t rt.blm"])
    ok = all(os.path.exists(os.path.join(drive, n)) and open(os.path.join(drive, n), "rb").read() == texts[n] for n in ("T300.TXT", "R1.BIN"))
    check(ok and "2 files tested" in out, "BPMK then BPMX in CP/M: the files come back identical after the originals are erased")
    print("%d failures" % fails)
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
