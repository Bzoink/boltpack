#!/usr/bin/env python3
"""BoltPack Micro creator and extractor on a Commodore 64 in VICE (built with cc65 for the c64 target).

The programs are loaded from a .d64 image and driven by typed keys (VICE -keybuf). The creator makes an archive from three
disk files and the independent reference reader (test/micro_ref.py) parses it; the extractor unpacks a stored and a
BoltLite archive made by the host creator and the files must be identical. Run by `make micro-c64-test`.
Needs cc65, c1541, x64sc and xvfb-run, and the C64 and 1541 ROMs (BOLTPACK_VICE_ROMS, default /home/tony/rom/vice-roms:
a directory with C64/ and DRIVES/). Skipped when something is missing. Takes a few minutes.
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

def sh(cmd, cwd=None):
    # c1541 can include PETSCII names in its diagnostics.
    r = subprocess.run(cmd, cwd=cwd, capture_output=True, text=True, errors="replace")
    if r.returncode != 0:
        sys.stderr.write(" ".join(cmd) + "\n" + r.stdout + r.stderr)
        raise SystemExit(2)
    return r

def vice(work, roms, name, d64, keys, cycles):
    home = os.path.join(work, "home_" + name)
    os.makedirs(os.path.join(home, ".local", "share", "vice"))
    for d in ("C64", "DRIVES", "PRINTER"):
        if os.path.isdir(os.path.join(roms, d)):
            os.symlink(os.path.join(roms, d), os.path.join(home, ".local", "share", "vice", d))
    env = dict(os.environ, HOME=home)
    cmd = ["xvfb-run", "-a", "-s", "-screen 0 1024x768x24", "x64sc", "-default", "+sound", "-warp", "-drive8type", "1541",
           "-8", d64, "-limitcycles", str(cycles), "-keybuf", keys, "-exitscreenshot", os.path.join(work, name + ".png")]
    return subprocess.Popen(cmd, env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

def read_back(d64, name, out):
    if os.path.exists(out): os.remove(out)
    subprocess.run(["c1541", d64, "-read", name + ",s", out], capture_output=True)
    return open(out, "rb").read() if os.path.exists(out) else None

def main():
    roms = os.environ.get("BOLTPACK_VICE_ROMS", "/home/tony/rom/vice-roms")
    need = ("cl65", "c1541", "x64sc", "xvfb-run")
    if not all(shutil.which(t) for t in need) or not os.path.exists(os.path.join(roms, "C64", "kernal-901227-03.bin")) \
            or not os.path.exists(os.path.join(roms, "DRIVES", "dos1541-325302-01+901229-05.bin")):
        print("     (cc65, c1541, VICE, xvfb-run or the ROMs are missing: the C64 test was skipped)")
        return 0
    work = os.path.join(ROOT, "build", "micro-c64")
    shutil.rmtree(work, ignore_errors=True)
    print(sh([sys.executable, "scripts/build_micro.py", "c64", "--output", work], ROOT).stdout, end="")
    cc = os.environ.get("CC", "cc")
    host = os.path.join(work, "bpmk_host")
    sh([cc, "-std=gnu99", "-O1", "-DMU_ENABLE_COMPRESS", "-Isrc/core/micro", "-o", host,
        "src/frontend/micro/bpmk.c", "src/frontend/micro/bpmk_stdio.c",
        "src/core/micro/micro_crc.c", "src/core/micro/micro_enc.c"], ROOT)

    files = os.path.join(work, "files"); os.makedirs(files)
    rr = random.Random(4)
    words = [b"alpha", b"beta", b"gamma", b"delta", b"boltpack", b"archive"]
    def text(n):
        t = b""
        while len(t) < n: t += rr.choice(words) + b" "
        return t[:n]
    data = {"alpha": text(3000), "beta": bytes(rr.randrange(256) for _ in range(1500)), "gamma.txt": text(9000)}
    for n, d in data.items(): open(os.path.join(files, n), "wb").write(d)
    names = list(data)
    sh([host, "-b", "13", os.path.join(work, "s13.blm")] + names, files)
    sh([host, "-z", "-b", "13", os.path.join(work, "z13.blm")] + names, files)

    def disk(name, prg, seqs):
        p = os.path.join(work, name + ".d64")
        binary = os.path.join(work, prg.upper() + ".prg")
        cmd = ["c1541", "-format", "micro,01", "d64", p, "-write", binary, prg]
        for host_file, cbm_name in seqs: cmd += ["-write", host_file, cbm_name + ",s"]
        sh(cmd)
        return p
    creator_files = [(os.path.join(files, n), n) for n in names]
    dm = disk("make", "bpmk", creator_files)
    dmz = disk("makez", "bpmk", creator_files)
    ds = disk("xs", "bpmx", [(os.path.join(work, "s13.blm"), "s13")])
    dz = disk("xz", "bpmx", [(os.path.join(work, "z13.blm"), "z13")])
    procs = [("creator", vice(work, roms, "make", dm, 'load"bpmk",8,1\\nrun\\nmade\\nalpha\\nbeta\\ngamma.txt\\n\\n', 450000000)),
             ("compressed creator", vice(work, roms, "makez", dmz,
              'load"bpmk",8,1\\nrun\\n-z\\nzmade\\nalpha\\nbeta\\ngamma.txt\\n\\n', 450000000)),
             ("stored", vice(work, roms, "xs", ds, 'load"bpmx",8,1\\nrun\\ns13\\n', 700000000)),
             ("compressed", vice(work, roms, "xz", dz, 'load"bpmx",8,1\\nrun\\nz13\\n', 700000000))]
    for n, p in procs: p.wait()

    blob = read_back(dm, "made", os.path.join(work, "made.blm"))
    try:
        ents = micro_ref.parse(blob) if blob else []
        ok = [e["name"] for e in ents] == names and all(e["data"] == data[e["name"]] and e["method"] == 0 for e in ents)
        check(ok and len(blob) == len(open(os.path.join(work, "s13.blm"), "rb").read()) and blob == open(os.path.join(work, "s13.blm"), "rb").read(),
              "C64 creator: the archive it made from three disk files is read back identical, and equals the host creator's archive byte for byte")
    except micro_ref.MicroError as ex:
        check(False, "C64 creator: the reference reader rejected the archive: %s" % ex)
    blob = read_back(dmz, "zmade", os.path.join(work, "zmade.blm"))
    try:
        ents = micro_ref.parse(blob) if blob else []
        ok = [e["name"] for e in ents] == names and all(
            e["data"] == data[e["name"]] and e["method"] == 1 for e in ents)
        check(ok, "C64 creator: -z writes a BoltLite archive that the reference reader decodes")
    except micro_ref.MicroError as ex:
        check(False, "C64 compressed creator: the reference reader rejected the archive: %s" % ex)
    for label, d in (("stored", ds), ("compressed", dz)):
        ok = all(read_back(d, n, os.path.join(work, "got_" + label + "_" + n)) == data[n] for n in names)
        check(ok, "C64 extractor: the %s archive's three files (3,000 to 9,000 bytes, two blocks in the last) come back identical" % label)
    print("%d failures" % fails)
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
