#!/usr/bin/env python3
"""BoltLite codec levels on the command line: -1 -l 1|2, --light/--standard/--best, rejection of other levels.

Level 2 is an optimal parse of the same bitstream, so the archive must extract identically and be no larger
than level 1, and level 1 (and the default) must be unchanged. Run by `make boltlite-level-test`.
"""
import argparse, filecmp, os, random, subprocess, sys, tempfile

def run(cmd, **kw):
    return subprocess.run(cmd, capture_output=True, text=True, **kw)

def make_tree(root):
    random.seed(7)
    os.makedirs(os.path.join(root, "in", "sub"))
    words = ["alpha", "beta", "gamma", "delta", "boltpack", "archive", "level", "parse", "optimal", "window"]
    with open(os.path.join(root, "in", "text.txt"), "w") as f:
        for _ in range(6000):
            f.write(" ".join(random.choice(words) for _ in range(random.randint(3, 12))) + "\n")
    with open(os.path.join(root, "in", "sub", "code.bin"), "wb") as f:
        blk = bytes(random.randrange(256) for _ in range(300))
        for _ in range(200):
            f.write(blk[random.randrange(100):][:random.randrange(40, 120)] + bytes(random.randrange(256) for _ in range(random.randrange(1, 9))))
    with open(os.path.join(root, "in", "empty"), "wb"):
        pass
    with open(os.path.join(root, "in", "sub", "zeros.bin"), "wb") as f:
        f.write(bytes(70000))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--boltpack", required=True)
    a = ap.parse_args()
    bp = os.path.abspath(a.boltpack)
    fails = 0
    def check(cond, what):
        nonlocal fails
        print(("ok   " if cond else "FAIL ") + what)
        if not cond:
            fails += 1
    with tempfile.TemporaryDirectory() as t:
        make_tree(t)
        os.chdir(t)
        sizes = {}
        for name, args in (("default", []), ("l1", ["-l", "1"]), ("light", ["--light"]), ("standard", ["--standard"]),
                           ("l2", ["-l", "2"]), ("best", ["--best"])):
            arc = name + ".bolt"
            r = run([bp, "c", "-1"] + args + [arc, "in"])
            check(r.returncode == 0, "create -1 " + " ".join(args))
            if r.returncode != 0:
                continue
            sizes[name] = os.path.getsize(arc)
            check(run([bp, "t", arc]).returncode == 0, name + ": test passes")
            out = "out_" + name
            os.mkdir(out)
            check(run([bp, "x", "-o", out, arc]).returncode == 0, name + ": extract")
            same = subprocess.run(["diff", "-r", "in", out], capture_output=True).returncode == 0 or \
                   subprocess.run(["diff", "-r", "in", os.path.join(out, "in")], capture_output=True).returncode == 0
            check(same, name + ": extracted tree identical")
        check(sizes.get("l1") == sizes.get("default") == sizes.get("light") == sizes.get("standard"),
              "levels 1, --light, --standard and the default write the same archive size %s" % sizes)
        check(sizes.get("l2") == sizes.get("best") and sizes["l2"] < sizes["default"],
              "level 2 (-l 2, --best) is smaller: %s < %s" % (sizes.get("l2"), sizes.get("default")))
        # volume sets use the end-of-volume split path
        for lvl in ([], ["-l", "2"]):
            os.mkdir("vol%d" % len(lvl))
            r = run([bp, "c", "-1"] + lvl + ["-v", "40k", "vol%d/s" % len(lvl), "in"])
            check(r.returncode == 0, "volume set create -1 " + " ".join(lvl))
            os.mkdir("vout%d" % len(lvl))
            check(run([bp, "x", "-o", "vout%d" % len(lvl), "vol%d/s" % len(lvl)]).returncode == 0, "volume set extract")
            same = subprocess.run(["diff", "-r", "in", "vout%d" % len(lvl)], capture_output=True).returncode == 0 or \
                   subprocess.run(["diff", "-r", "in", "vout%d/in" % len(lvl)], capture_output=True).returncode == 0
            check(same, "volume set extracted tree identical")
        r = run([bp, "c", "-1", "-l", "3", "bad.bolt", "in"])
        check(r.returncode != 0 and "BoltLite level must be 1-2" in r.stderr, "BoltLite -l 3 is rejected")
        check(run([bp, "c", "-2", "-l", "2", "lz.bolt", "in"]).returncode == 0, "BoltLZ -l 2 still works")
        check(run([bp, "c", "-0", "-l", "1", "st.bolt", "in"]).returncode != 0, "stored with -l is still rejected")
    print("%d failures" % fails)
    return 1 if fails else 0

if __name__ == "__main__":
    sys.exit(main())
