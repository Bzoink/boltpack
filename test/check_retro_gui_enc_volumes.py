#!/usr/bin/env python3
"""Encrypted volume sets through the code the Amiga and Atari GUIs use (src/frontend/common/gui_enc_retro.h) and the shared volume
code, on the host: the retro tool (test/retro_gui_enc_tool.c built with -DBPR_TOOL_VOLUMES, key file only, no OS random source)
writes a set of volumes that the Linux program verifies and extracts, and reads a set the Linux program wrote.  The GUIs pass their
volume sink to the same writer; only this host test has exercised that.

usage: check_retro_gui_enc_volumes.py --tool build/retro-gui-enc-core/vtool --cli build/linux-enc/boltpack
"""
import argparse
import os
import random
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

FAILED = 0
CHECKS = 0


def check(name, ok, detail=""):
    global FAILED, CHECKS
    CHECKS += 1
    if ok:
        print("  ok    " + name)
    else:
        FAILED += 1
        print("  FAIL  " + name + (": " + str(detail)[:300] if detail else ""))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tool", type=Path, required=True)
    ap.add_argument("--cli", type=Path, required=True)
    a = ap.parse_args()
    tool, cli = str(a.tool.resolve()), str(a.cli.resolve())
    root = Path(tempfile.mkdtemp(prefix="bpretro-vol-"))
    try:
        rnd = random.Random(2)
        data = bytes(rnd.getrandbits(8) for _ in range(40000)) + b"volume set text. " * 3000
        (root / "V.BIN").write_bytes(data)
        (root / "ENT.BIN").write_bytes(bytes(rnd.getrandbits(8) for _ in range(256)))
        (root / "KEY.HEX").write_text(os.urandom(32).hex() + "\n")
        env = dict(os.environ, BPR_ENTROPY_FILE=str(root / "ENT.BIN"))

        def run(cmd, **kw):
            return subprocess.run(cmd, cwd=root, capture_output=True, text=True, env=env, timeout=300, **kw)

        r = run([tool, "vcreate", "VSET.BLT", "V.BIN", "key", "KEY.HEX", "16384"])
        vols = sorted(p.name for p in root.iterdir() if p.name.startswith("VSET."))
        check("the tool writes an encrypted set of volumes", r.returncode == 0 and len(vols) >= 3 and "VSET.BLT" in vols, r.stdout + r.stderr + str(vols))
        r = run([cli, "test", "--key-file", "KEY.HEX", "VSET.BLT"])
        check("... the Linux program verifies the set", r.returncode == 0, r.stdout + r.stderr)
        os.mkdir(root / "x1")
        r = run([cli, "extract", "--key-file", "KEY.HEX", "-o", "x1", "VSET.BLT"])
        got = list((root / "x1").glob("V.BIN"))
        check("... and extracts identical bytes", r.returncode in (0, 1) and bool(got) and got[0].read_bytes() == data, r.stderr)
        r = run([tool, "vtest", "VSET.BLT", "key", "KEY.HEX"])
        check("... the tool reads its own set back (test)", r.returncode == 0 and "result: 0" in r.stdout, r.stdout)
        r = run([cli, "create", "--encrypt", "--key-file", "KEY.HEX", "-v", "16K", "LNX.BLT", "V.BIN"])
        lvols = sorted(p.name for p in root.iterdir() if p.name.startswith("LNX."))
        check("(setup) the Linux program writes an encrypted set", r.returncode == 0 and len(lvols) >= 3, r.stderr + str(lvols))
        r = run([tool, "vlist", "LNX.BLT", "key", "KEY.HEX"])
        check("the tool lists a Linux set of volumes", r.returncode == 0 and "entry V.BIN %d" % len(data) in r.stdout, r.stdout)
        r = run([tool, "vtest", "LNX.BLT", "key", "KEY.HEX"])
        check("... tests it", r.returncode == 0, r.stdout)
        os.mkdir(root / "x2")
        r = run([tool, "vx", "LNX.BLT", "x2", "key", "KEY.HEX"])
        got = list((root / "x2").glob("V.BIN"))
        check("... and extracts identical bytes", r.returncode == 0 and bool(got) and got[0].read_bytes() == data, r.stdout)
        # a volume missing from the Linux set: refused, not a wrong key
        os.remove(root / lvols[1])
        r = run([tool, "vtest", "LNX.BLT", "key", "KEY.HEX"])
        check("a missing volume fails the test", r.returncode != 0 and "result: 0" not in r.stdout, r.stdout)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print("check_retro_gui_enc_volumes: %d checks, %d failed" % (CHECKS, FAILED))
    return 1 if FAILED else 0


if __name__ == "__main__":
    sys.exit(main())
