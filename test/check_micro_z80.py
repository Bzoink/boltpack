#!/usr/bin/env python3
"""Z80 assembly for BoltPack Micro, tested in the ucsim_z80 simulator (SDCC + sdasz80).

Builds the assembly decoder and CRC with SDCC, runs them against the C decoder and a bitwise CRC
reference inside ucsim_z80, and reads the counters the test programs leave in memory at 0xFF00.
Run by `make micro-z80-test`. Needs sdcc, sdasz80 and ucsim_z80 (Debian: sdcc, sdcc-ucsim).
"""
import argparse, os, re, shutil, subprocess, sys

def sh(cmd, cwd):
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True)
    if r.returncode != 0:
        sys.stderr.write(" ".join(cmd) + "\n" + r.stdout + r.stderr)
        raise SystemExit(2)
    return r

def build(work, main, out, defs):
    d = ["-DMU_ASM_LITE_DECODE", "-DMU_ASM_CRC16"]
    sh(["sdcc", "-mz80", "-c"] + d + defs + ["-I.", main], work)
    for f in ("micro_z80_ref_c", "micro_crc", "micro_dec", "micro_enc", "micro_asm_z80_dec_glue", "micro_asm_z80_crc_glue"):
        sh(["sdcc", "-mz80", "-c"] + d + ["-I.", f + ".c"], work)
    sh(["sdasz80", "-plosgff", "micro_asm_z80_dec.s"], work)
    sh(["sdasz80", "-plosgff", "micro_asm_z80_crc.s"], work)
    sh(["sdasz80", "-plosgff", "micro_z80_crt0.s"], work)
    rels = [main[:-2] + ".rel", "micro_z80_ref_c.rel", "micro_crc.rel", "micro_dec.rel", "micro_enc.rel",
            "micro_asm_z80_dec_glue.rel", "micro_asm_z80_crc_glue.rel", "micro_asm_z80_dec.rel", "micro_asm_z80_crc.rel"]
    sh(["sdcc", "-mz80", "--no-std-crt0", "--code-loc", "0x100", "--data-loc", "0x8000", "micro_z80_crt0.rel"] + rels +
       ["-o", out + ".ihx"], work)

def build_name(work, defs):
    d = ["-DMU_ASM_CRC16", "-DMU_ASM_NAME"]
    sh(["sdcc", "-mz80", "-c"] + d + defs + ["-I.", "micro_z80_name.c"], work)
    for f in ("micro_z80_ref_name", "micro_crc", "micro_asm_z80_name_glue", "micro_asm_z80_crc_glue"):
        sh(["sdcc", "-mz80", "-c"] + d + ["-I.", f + ".c"], work)
    sh(["sdasz80", "-plosgff", "micro_asm_z80_name.s"], work)
    sh(["sdasz80", "-plosgff", "micro_asm_z80_crc.s"], work)
    sh(["sdasz80", "-plosgff", "micro_z80_crt0.s"], work)
    sh(["sdcc", "-mz80", "--no-std-crt0", "--code-loc", "0x100", "--data-loc", "0x8000", "micro_z80_crt0.rel", "micro_z80_name.rel",
        "micro_z80_ref_name.rel", "micro_crc.rel", "micro_asm_z80_name_glue.rel", "micro_asm_z80_crc_glue.rel",
        "micro_asm_z80_name.rel", "micro_asm_z80_crc.rel", "-o", "name.ihx"], work)

def build_match(work, asm, out):
    flags = ["sdcc", "-mz80", "--opt-code-size", "-c", "-I."]
    if asm:
        sh(flags + ["-DMATCH_ASM", "micro_z80_match_bench.c"], work)
        sh(flags + ["micro_asm_z80_match_glue.c"], work)
        sh(["sdasz80", "-plosgff", "micro_asm_z80_match.s"], work)
        extra = ["micro_asm_z80_match_glue.rel", "micro_asm_z80_match.rel"]
    else:
        sh(flags + ["micro_z80_match_bench.c"], work)
        extra = []
    sh(["sdasz80", "-plosgff", "micro_z80_crt0.s"], work)
    sh(["sdcc", "-mz80", "--no-std-crt0", "--code-loc", "0x100", "--data-loc", "0x8000",
        "micro_z80_crt0.rel", "micro_z80_match_bench.rel", *extra, "-o", out + ".ihx"], work)

def build_encode(work, asm, out):
    flags = ["sdcc", "-mz80", "--opt-code-size", "-c", "-I.", "-DMU_ENABLE_COMPRESS"]
    if asm:
        sh(flags + ["-DMU_ASM_LITE_MATCH_Z80", "micro_z80_encode_bench.c"], work)
        sh(flags + ["-DMU_ASM_LITE_MATCH_Z80", "micro_enc.c"], work)
        sh(flags + ["micro_asm_z80_match_glue.c"], work)
        sh(["sdasz80", "-plosgff", "micro_asm_z80_match.s"], work)
        extra = ["micro_asm_z80_match_glue.rel", "micro_asm_z80_match.rel"]
    else:
        sh(flags + ["micro_z80_encode_bench.c", "micro_enc.c"], work)
        extra = []
    sh(["sdasz80", "-plosgff", "micro_z80_crt0.s"], work)
    sh(["sdcc", "-mz80", "--no-std-crt0", "--code-loc", "0x100", "--data-loc", "0x8000",
        "micro_z80_crt0.rel", "micro_z80_encode_bench.rel", "micro_enc.rel", *extra,
        "-o", out + ".ihx"], work)

def run(work, ihx, timeout):
    p = subprocess.run(["ucsim_z80", "-q", "-c", "-", ihx], cwd=work, input="run\nstate\ndump 0xFF00 0xFF09\nquit\n",
                       capture_output=True, text=True, timeout=timeout)
    words = {}
    for m in re.finditer(r"^0x([0-9a-f]+)\s+((?:[0-9a-f]{2}\s)+)", p.stdout, re.M):
        a = int(m.group(1), 16)
        for i, b in enumerate(m.group(2).split()):
            words[a + i] = int(b, 16)
    def w(a): return words.get(a, 0) | (words.get(a + 1, 0) << 8)
    clk = re.search(r"\((\d+) clks\)", p.stdout)
    return w, int(clk.group(1)) if clk else 0, "Halted" in p.stdout

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--src", default="src/core/micro")
    ap.add_argument("--test", default="test")
    ap.add_argument("--work", default="build/micro-z80")
    ap.add_argument("--full", action="store_true", help="the long run (about 70 s of host time)")
    a = ap.parse_args()
    work = os.path.abspath(a.work)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    for f in os.listdir(a.src):
        shutil.copy(os.path.join(a.src, f), work)
    for f in ("micro_z80_diff.c", "micro_z80_crc.c", "micro_z80_crt0.s", "micro_z80_ref_c.c", "micro_z80_name.c", "micro_z80_ref_name.c", "micro_z80_match_bench.c", "micro_z80_encode_bench.c"):
        shutil.copy(os.path.join(a.test, f), work)
    quick = [] if a.full else ["-DNRANDOM=300U", "-DNLONG=40U", "-DNENC=10U"]
    fails = 0

    def check(cond, what):
        nonlocal fails
        print(("ok   " if cond else "FAIL ") + what)
        if not cond: fails += 1

    build(work, "micro_z80_crc.c", "crc", [])
    w, clk, halted = run(work, "crc.ihx", 300)
    check(halted and w(0xFF04) == 0xD0E5, "CRC test ran to the end (%d cycles)" % clk)
    check(w(0xFF02) == 0 and w(0xFF00) > 100, "CRC-16/XMODEM: %d length/alignment cases, %d mismatches against the bitwise C reference" % (w(0xFF00), w(0xFF02)))

    build(work, "micro_z80_diff.c", "diff", quick)
    w, clk, halted = run(work, "diff.ihx", 1200)
    check(halted and w(0xFF08) == 0xD0E5, "decoder test ran to the end (%d million cycles)" % (clk // 1000000))
    check(w(0xFF02) == 0 and w(0xFF06) == 0, "assembly and C decoders agree on random, constructed and encoder streams (%d constructed streams, 0 mismatches)" % w(0xFF04))
    build_name(work, [] if a.full else ["-DNAME_QUICK"])
    w, clk, halted = run(work, "name.ihx", 1500)
    tested = w(0xFF00) | (w(0xFF02) << 16)
    bad = w(0xFF04) | (w(0xFF06) << 16)
    check(halted and w(0xFF08) == 0xD0E5, "name check test ran to the end (%d million cycles)" % (clk // 1000000))
    check(bad == 0 and tested > 100000, "assembly and C name checks agree on %d names (every byte, every pair, triples and quadruples of UTF-8-sensitive bytes, random names, length limits), %d mismatches" % (tested, bad))

    build_match(work, False, "match_c")
    wc, clkc, haltedc = run(work, "match_c.ihx", 300)
    build_match(work, True, "match_asm")
    wa, clka, halteda = run(work, "match_asm.ihx", 300)
    check(haltedc and wc(0xFF04) == 0xD0E5 and wc(0xFF02) == 0 and wc(0xFF00) == 6032,
          "C match loop: 26,400 calls cover match lengths 0 to 65, no mismatches (%d cycles)" % clkc)
    check(halteda and wa(0xFF04) == 0xD0E5 and wa(0xFF02) == 0 and wa(0xFF00) == 6032,
          "Z80 assembly match loop: same 26,400 results, no mismatches (%d cycles)" % clka)
    if clkc and clka:
        delta = 100.0 * (clkc - clka) / clkc
        print("     matcher comparison: C %d cycles; Z80 assembly %d cycles; %+.1f%% fewer cycles" % (clkc, clka, delta))

    build_encode(work, False, "encode_c")
    wec, clec, halte = run(work, "encode_c.ihx", 300)
    build_encode(work, True, "encode_asm")
    wea, clea, halta = run(work, "encode_asm.ihx", 300)
    same = wec(0xFF00) != 0 and wec(0xFF00) == wea(0xFF00) and wec(0xFF02) == wea(0xFF02)
    check(halte and halta and wec(0xFF04) == 0xD0E5 and wea(0xFF04) == 0xD0E5 and same,
          "full 8 KiB BoltLite text block: C and assembly outputs have identical length and checksum")
    if clec and clea:
        delta = 100.0 * (clec - clea) / clec
        print("     full encoder comparison: C %d cycles; Z80 assembly %d cycles; %+.1f%% fewer cycles" % (clec, clea, delta))
    print("%d failures" % fails)
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
