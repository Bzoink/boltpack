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

def build(work):
    src = os.path.join(work, "src")
    os.makedirs(src)
    for d in ("src/core/micro", "src/frontend/micro"):
        for f in os.listdir(os.path.join(ROOT, d)):
            shutil.copy(os.path.join(ROOT, d, f), src)
    defs = ["-DMU_NO_LITE_ENCODE", "-DMU_ASM_CRC16"]
    for f in ("bpmk", "bpmk_cpm", "micro_crc", "micro_enc", "micro_asm_z80_crc_glue"):
        sh(["sdcc", "-mz80", "--opt-code-size", "-c"] + defs + ["-I.", f + ".c"], src)
    sh(["sdasz80", "-plosgff", "micro_asm_z80_crc.s"], src)
    sh(["sdasz80", "-plosgff", "bpmk_cpm_asm.s"], src)
    sh(["sdcc", "-mz80", "--no-std-crt0", "--code-loc", "0x0110", "--data-loc", "0x4000", "bpmk_cpm_asm.rel", "bpmk.rel",
        "bpmk_cpm.rel", "micro_crc.rel", "micro_enc.rel", "micro_asm_z80_crc_glue.rel", "micro_asm_z80_crc.rel", "-o", "bpmk.ihx"], src)
    ihx2com(os.path.join(src, "bpmk.ihx"), os.path.join(work, "BPMK.COM"))
    return os.path.getsize(os.path.join(work, "BPMK.COM"))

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
    size = build(work)
    print("     BPMK.COM: %d bytes" % size)
    rc = os.path.join(work, "rc")
    os.makedirs(rc)
    shutil.copy(os.path.join(runcpm_run, "RunCPM"), rc)
    shutil.copy(os.path.join(runcpm_run, "CCP-DR.64K"), rc)
    os.makedirs(os.path.join(rc, "A", "0"))
    drive = os.path.join(rc, "A", "0")
    shutil.copy(os.path.join(work, "BPMK.COM"), drive)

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
    print("%d failures" % fails)
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
