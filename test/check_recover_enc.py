#!/usr/bin/env python3
"""Recover format 8 archives made by the independent byte-level oracle."""

import argparse
import json
import os
import pty
from pathlib import Path
import random
import select
import subprocess
import tempfile

import bp8_bytes as bp8
from bp8_password import password_bytes
from check_bp8_bytes import KEY, entry, refix_frame

K_BLOCK, K_ENTRY_TRAILER, K_TABLE_CHUNK = 2, 3, 4

parser = argparse.ArgumentParser()
parser.add_argument("--recover", type=Path, required=True)
parser.add_argument("--boltpack", type=Path, required=True)
parser.add_argument("--windows-runner")
args = parser.parse_args()
recover = ([args.windows_runner] if args.windows_runner else []) + [args.recover.resolve()]
boltpack = [args.boltpack.resolve()]


def run(command, *argv, expected=0, data=b"", env=None, cwd=None):
    proc = subprocess.run([*command, *map(str, argv)], input=data, capture_output=True,
                          env=env, cwd=cwd, timeout=90)
    assert proc.returncode == expected, (argv, proc.returncode, proc.stderr, proc.stdout)
    return proc.stdout


def report(verb, *argv, expected=0, **kw):
    return json.loads(run(recover, verb, "--format", "json", *argv, expected=expected, **kw))


def write_volumes(root, volumes):
    root.mkdir()
    paths = []
    for i, volume in enumerate(volumes):
        path = root / ("set.bolt" if i == len(volumes) - 1 else f"set.{i:03d}")
        path.write_bytes(volume)
        paths.append(path)
    return paths


def damage(volumes, frame, refix=False):
    result = list(volumes)
    volume = bytearray(result[frame.vol])
    volume[frame.off + frame.size - 5] ^= 0x10  # change the tag
    if refix:
        refix_frame(volume, frame.off)
    result[frame.vol] = bytes(volume)
    return result


def result(report_, name, verb="extraction"):
    return next(entry_ for entry_ in report_[verb]["results"] if entry_["name"] == name)


def test_suite(root, suite, key_args):
    root.mkdir()
    files = [entry("private-name.bin", 5700, 1024), entry("survivor.txt", payload=b"survivor")]
    original = bp8.write_set(files, KEY, suite).volumes
    path, = write_volumes(root / "clean", original)
    frames = list(bp8.walk_set(original))
    public = report("analyze", path)
    assert public["encryption"]["suite"] == suite
    assert public["encryption"]["frames"]["block"]["count"] == 7
    assert public["entries"] == [] and "private-name.bin" not in str(public)
    keyed = report("analyze", *key_args, path)
    assert keyed["table"]["status"] == "trusted" and keyed["walk"]["reached_table"]
    assert {e["name"] for e in keyed["entries"]} == {"private-name.bin", "survivor.txt"}
    out = root / "refused"
    bad_opt = subprocess.run([*recover, "analyze", "--password=recovery-test-option", str(path)],
                             capture_output=True, timeout=90)
    assert bad_opt.returncode == 3 and b"recovery-test-option" not in bad_opt.stderr
    run(recover, "extract", "-o", out, path, expected=3)
    run(recover, "rebuild", "-o", out, path, expected=3)
    run(recover, "extract", "-o", out, "--key-fd", "0", path, data=bytes(32), expected=3)
    assert not out.exists()

    block = [f for f in frames if f.kind == K_BLOCK][1]
    for refix, reason in ((False, "frame-crc"), (True, "authentication-failed")):
        broken = damage(original, block, refix=refix)
        bad, = write_volumes(root / reason, broken)
        pub = report("analyze", bad, expected=0 if refix else 1)
        assert pub["encryption"]["frame_crc_failures"] == int(not refix)
        if not refix:
            assert pub["unaccounted"] == [{"volume": 0, "start": block.off, "end": block.off + block.size}]
        out = root / (reason + "-extracted")
        r = report("extract", *key_args, "-o", out, bad, expected=1)
        assert r["encryption"]["authentication_failures"] == int(refix)
        rs = result(r, "private-name.bin")
        assert rs["outcome"] == "partial"
        assert [x for x in rs["ranges"] if x["status"] == "lost"] == [
            {"start": 1024, "end": 2048, "status": "lost", "reason": reason}]
        payload = files[0]["payload"]
        assert (out / "private-name.bin.damaged").read_bytes() == payload[:1024] + bytes(1024) + payload[2048:]
        assert (out / "survivor.txt").read_bytes() == files[1]["payload"]
        if not refix:
            rebuilt = root / "rebuilt.bolt"
            run(recover, "rebuild", *key_args, "-o", rebuilt, bad, expected=1)
            read = bp8.read_set([rebuilt.read_bytes()], KEY)
            old = bp8.read_set(original, KEY)
            assert read.aead == suite and read.set_id != old.set_id and read.salt != old.salt
            assert read.entries[0]["payload"] == files[1]["payload"] and len(read.entries) == 1
            assert read.entries[0]["name"] == b"survivor.txt"
            assert set(f.nonce for f in bp8.walk_set([rebuilt.read_bytes()])).isdisjoint(f.nonce for f in frames)

    header, = write_volumes(root / "header", damage(original, frames[0]))
    out = root / "header-extracted"
    r = report("extract", *key_args, "-o", out, header, expected=1)
    assert result(r, "private-name.bin")["outcome"] == "no-header"
    assert list(out.iterdir()) == [out / "survivor.txt"]
    assert r["encryption"]["unattributed_frames"] >= 6

    trailer_frame = next(f for f in frames if f.kind == K_ENTRY_TRAILER)
    trailer, = write_volumes(root / "trailer", damage(original, trailer_frame))
    out = root / "trailer-extracted"
    r = report("extract", *key_args, "-o", out, trailer, expected=1)
    assert result(r, "private-name.bin")["outcome"] == "complete-unverified"
    assert (out / "private-name.bin").read_bytes() == files[0]["payload"]
    rebuilt = root / "trailer-rebuilt.bolt"
    r = report("rebuild", *key_args, "-o", rebuilt, trailer, expected=1)
    assert r["rebuild"]["entries"] == 1

    chunk = next(f for f in frames if f.kind == K_TABLE_CHUNK)
    table, = write_volumes(root / "table", damage(original, chunk))
    r = report("analyze", *key_args, table, expected=1)
    assert r["table"]["status"] == "damaged" and r["summary"]["entries_ok"] == 2
    rebuilt = root / "table-rebuilt.bolt"
    r = report("rebuild", *key_args, "-o", rebuilt, table, expected=1)
    assert r["rebuild"]["entries"] == 2

    alt = bp8.write_set(files, KEY, suite, seed=b"alternate writer").volumes[0]
    i = trailer_frame.off + trailer_frame.size
    spliced, = write_volumes(root / "spliced", [alt[:i] + original[0][i:]])
    out = root / "spliced-extracted"
    r = report("extract", *key_args, "-o", out, spliced, expected=1)
    assert result(r, "private-name.bin")["outcome"] == "skipped-suspect"
    assert list(out.iterdir()) == [out / "survivor.txt"]


def test_volumes(root, key_args):
    root.mkdir()
    files = [entry("across-volumes.bin", 17000, 1024), entry("last.txt", payload=b"last")]
    volumes = bp8.write_set(files, KEY, 2, volume_size=4400, eov_min=128).volumes
    paths = write_volumes(root / "volumes", volumes)
    assert len(paths) > 3
    r = report("analyze", *key_args, *reversed(paths))
    assert r["set"]["volume_count"] == len(paths) and r["summary"]["entries_ok"] == 2
    sidecar = root / "set.bpr"
    run(recover, "protect", "-r", 25, "--sector-size", 256, "-o", sidecar, *paths)
    run(recover, "check", sidecar, *paths)
    damaged = list(volumes)
    for i in (0, len(paths) - 1):
        v = bytearray(damaged[i])
        v[bp8.VH + 10] ^= 1
        damaged[i] = bytes(v)
    broken = write_volumes(root / "replicas", damaged)
    r = report("analyze", *key_args, *broken, expected=1)
    assert r["table"]["status"] == "trusted" and r["summary"]["entries_ok"] == 2
    wrappers = list(volumes)
    v = bytearray(wrappers[-1])
    v[0] ^= 1
    v[-1] ^= 1
    wrappers[-1] = bytes(v)
    unwrapped = write_volumes(root / "wrappers", wrappers)
    r = report("analyze", *key_args, *unwrapped, expected=1)
    assert r["table"]["status"] == "trusted" and r["summary"]["entries_ok"] == 2
    out = root / "fixed"
    r = report("repair", "-o", out, sidecar, *broken)
    assert r["archive_encrypted"] and r["archive_frames_ok"]
    assert [(out / p.name).read_bytes() for p in paths] == list(volumes)
    all_lost = [v[:bp8.VH] + bytes(bp8.KH) + v[bp8.BODY0:] for v in volumes]
    no_keys = write_volumes(root / "no-key-header", all_lost)
    r = report("analyze", *no_keys, expected=1)
    assert r["entries"] == [] and r["encryption"]["status"] == "key-header-unavailable"
    run(recover, "extract", "-o", root / "none", *key_args, *no_keys, expected=3)

    out = root / "missing-extracted"
    r = report("extract", *key_args, "-o", out, paths[0], *paths[2:], expected=1)
    d = result(r, "across-volumes.bin")
    assert r["set"]["missing"] == [1] and r["encryption"]["unplaced_blocks"] > 0
    assert d["outcome"] == "partial" and d["bytes_ok"] < len(files[0]["payload"])
    assert (out / "across-volumes.bin.damaged").read_bytes() == files[0]["payload"][:d["bytes_ok"]] + bytes(d["bytes_lost"])
    assert (out / "last.txt").read_bytes() == b"last"

    out = root / "split.bolt"
    r = report("rebuild", *key_args, "-o", out, "--volume-size", 7_000, *paths)
    rebuilt = [Path(p).read_bytes() for p in r["rebuild"]["files"]]
    assert len(rebuilt) > 1 and all(len(v) <= 7000 for v in rebuilt)
    assert [e["payload"] for e in bp8.read_set(rebuilt, KEY).entries] == [e["payload"] for e in files]
    out = root / "too-small.bolt"
    run(recover, "rebuild", *key_args, "-o", out, "--volume-size", 180, *paths, expected=3)
    assert not list(root.glob("too-small*"))


def test_password(root):
    root.mkdir()
    password = "recovery password"
    pwfile = root / "pw.txt"
    pwfile.write_text(password + "\n", encoding="utf-8")
    volumes = bp8.write_set([entry("password.txt", payload=b"password-data")],
                            password_bytes(password.encode()), 1, kdf=1, norm=1, m=256, t=1, lanes=1).volumes
    path, = write_volumes(root / "password", volumes)
    env = dict(os.environ, BP_RECOVER_TEST_PASSWORD=password)
    for opts, kw in [(("--password-file", pwfile), {}),
                     (("--password-fd", 0), {"data": password.encode() + b"\n"}),
                     (("--password-env", "BP_RECOVER_TEST_PASSWORD"), {"env": env})]:
        r = report("analyze", *opts, path, **kw)
        assert r["summary"]["entries_ok"] == 1

    rebuilt = root / "new-password.bolt"
    report("rebuild", "--password-file", pwfile, "-o", rebuilt, path)
    saved = bp8.read_set([rebuilt.read_bytes()], password_bytes(password.encode()))
    assert saved.aead == 1 and saved.kdf == 1 and saved.kdfparams == (256, 1, 1)
    assert saved.entries[0]["payload"] == b"password-data"
    if not args.windows_runner:
        out = root / "prompted"
        tty, child = pty.openpty()
        try:
            with subprocess.Popen([*recover, "extract", "-o", out, path], stdin=child,
                                  stdout=child, stderr=child) as proc:
                try:
                    output = bytearray()
                    while b"Password: " not in output:
                        ready, _, _ = select.select([tty], [], [], 5)
                        assert ready, "password prompt timed out"
                        output.extend(os.read(tty, 4096))
                    os.write(tty, password.encode() + b"\n")
                    assert proc.wait(timeout=5) == 0
                    while select.select([tty], [], [], 0)[0]:
                        output.extend(os.read(tty, 4096))
                    assert password.encode() not in output
                finally:
                    if proc.poll() is None:
                        proc.kill()
        finally:
            os.close(child)
            os.close(tty)
        assert (out / "password.txt").read_bytes() == b"password-data"


def test_wide_s1(root, key_args):
    # Format 8 S1 can have frames substantially larger than 64 KiB.
    files = [entry("wide.bin", 100000, 80000)]
    volumes = bp8.write_set(files, KEY, 1).volumes
    path, = write_volumes(root, volumes)
    out = root / "extracted"
    r = report("extract", *key_args, "-o", out, path)
    assert result(r, "wide.bin")["outcome"] == "verified"
    assert (out / "wide.bin").read_bytes() == files[0]["payload"]


def test_fluff(root, key_args):
    root.mkdir()
    rng = random.Random(9670)
    piece = rng.randbytes(8192)
    payload = piece * 5
    source = root / "fluff.dat"
    source.write_bytes(payload)
    archive = root / "fluff.bolt"
    run(boltpack, "create", "--encrypt", *key_args, "--fluff", "-b", "8k", archive, source.name, cwd=root)
    volumes = [archive.read_bytes()]
    blocks = [f for f in bp8.walk_set(volumes) if f.kind == K_BLOCK]
    assert len(blocks) == 5 and blocks[1].size < len(piece)
    bad, = write_volumes(root / "damage", damage(volumes, blocks[1], refix=True))
    out = root / "extracted"
    r = report("extract", *key_args, "-o", out, bad, expected=1)
    verified = result(r, "fluff.dat")
    raw = (out / "fluff.dat.damaged").read_bytes()
    assert len(raw) == len(payload)
    assert any(x["reason"] == "fluff-taint" for x in verified["ranges"])
    for x in verified["ranges"]:
        lo, hi = x["start"], x["end"]
        assert raw[lo:hi] == (payload[lo:hi] if x["status"] == "ok" else bytes(hi - lo))
    rebuilt = root / "rebuild.bolt"
    report("rebuild", *key_args, "-o", rebuilt, archive)
    run(boltpack, "test", *key_args, rebuilt)
    run(boltpack, "extract", *key_args, "-o", root / "cli-extracted", rebuilt)
    assert (root / "cli-extracted" / "fluff.dat").read_bytes() == payload


with tempfile.TemporaryDirectory(prefix="bpr-enc-") as tmp:
    root = Path(tmp)
    key = root / "key.raw"
    key.write_bytes(KEY)
    key_args = ("--key-file", key)
    for suite in (1, 2):
        test_suite(root / f"S{suite}", suite, key_args)
    test_wide_s1(root / "wide", key_args)
    test_volumes(root / "vol", key_args)
    test_fluff(root / "fluff", key_args)
    test_password(root / "password")
    print("Format 8 recovery passed (S1, S2, volume gaps, parity repair, Fluff, password routes)")
