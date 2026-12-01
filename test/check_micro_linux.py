#!/usr/bin/env python3
"""Exercise Micro I/O through the Linux boltpack CLI and an independent reader."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile

import micro_ref


def check_profiles(run, work):
    profile_dir = work / "profile-input"
    (profile_dir / "docs" / "empty").mkdir(parents=True)
    data = b"8-bit transfer sample\n" * 500
    (profile_dir / "docs" / "README.txt").write_bytes(data)
    (profile_dir / "readme.txt").write_bytes(data)
    (profile_dir / "BAD NAME.TXT").write_bytes(b"space")
    (profile_dir / "1FILE.TXT").write_bytes(b"digit")
    (profile_dir / "TOOLONGBASE.TXT").write_bytes(b"long base")
    (profile_dir / "TOOLONGAPPLICATION").write_bytes(b"long name")

    for profile, code, name in (("c64", 13, "readme.txt"), ("cpm80", 13, "readme.txt"),
                                ("apple2", 12, "README.TXT"), ("atari800", 13, "README.TXT")):
        option = f"--target-profile={profile}"
        archive = f"{profile}.blm"
        run("create", option, archive, "profile-input/readme.txt")
        blob = (work / archive).read_bytes()
        entry, = micro_ref.parse(blob)
        assert entry["name"] == name and entry["block_code"] == code
        assert entry["method"] == 1 and entry["data"] == data
        run("create", option, "-l", "2", "explicit.blm", "profile-input/readme.txt")
        assert (work / "explicit.blm").read_bytes() == blob

    option = "--target-profile=apple2"
    run("create", option, "-0", "-b", "2k", "prodos.blm", "profile-input/docs/")
    entries = micro_ref.parse((work / "prodos.blm").read_bytes())
    assert {(e["name"], e["type"]) for e in entries} == {
        ("DOCS", "dir"), ("DOCS/EMPTY", "dir"), ("DOCS/README.TXT", "file")}
    assert all(e["method"] == 0 and e["block_code"] == 11 for e in entries)
    assert next(e["data"] for e in entries if e["type"] == "file") == data

    archive = work / "apple2.blm"
    original = archive.read_bytes()
    for profile in ("c64", "cpm80", "atari800"):
        run("create", f"--target-profile={profile}", archive.name, "profile-input/docs", fail=True)
        assert archive.read_bytes() == original
    for args, source in (
        ((option, "-b", "8k"), "readme.txt"),
        ((option, "--target-profile=c64"), "readme.txt"),
        ((option, "--target-auto-rename"), "readme.txt"),
        ((option, "--interchange-profile-1"), "readme.txt"),
        ((option,), "TOOLONGAPPLICATION"),
        (("--target-profile=c64",), "TOOLONGAPPLICATION"),
        (("--target-profile=cpm80",), "TOOLONGBASE.TXT"),
        (("--target-profile=atari800",), "1FILE.TXT"),
        (("--target-profile=c64",), "BAD NAME.TXT"),
    ):
        run("create", *args, archive.name, f"profile-input/{source}", fail=True)
        assert archive.read_bytes() == original
    run("create", option, archive.name, "profile-input/readme.txt",
        "profile-input/docs/README.txt", fail=True)
    run("add", option, archive.name, "profile-input/readme.txt", fail=True)
    assert archive.read_bytes() == original
    print("ok   Micro target profiles enforce the block size and destination path rules")


def check_cli(boltpack, work):
    def run(*args, fail=False):
        result = subprocess.run([boltpack, *args], cwd=work, capture_output=True, text=True)
        if (result.returncode < 0 or (result.returncode != 0) != fail
                or "Sanitizer" in result.stderr or "runtime error:" in result.stderr):
            raise AssertionError(f"{args} returned {result.returncode}\n{result.stdout}{result.stderr}")
        return result

    files = {"NOTES.TXT": b"hello from BoltPack Micro\n" * 400,
             "BINARY.BIN": bytes(range(256)) + b"\0\xff",
             "caf\u00e9.txt": b"a UTF-8 name\n", "EMPTY": b""}
    (work / "input").mkdir()
    for name, data in files.items():
        (work / "input" / name).write_bytes(data)
    paths = [f"input/{name}" for name in files]
    archive = work / "written.blm"
    run("create", "--micro", archive.name, *paths)
    entries = micro_ref.parse(archive.read_bytes())
    assert {e["name"]: e["data"] for e in entries} == files
    assert all(e["method"] == 1 and e["block_code"] == 13 for e in entries)
    assert len(entries[0]["blocks"]) == 2 and all(c < n for c, n in entries[0]["blocks"])
    listing = run("list", archive.name).stdout
    assert all(name in listing for name in files)
    assert "Micro (0x0102)" in run("info", archive.name).stdout
    assert "4 files OK" in run("test", archive.name).stdout
    run("extract", "-o", "written-out", archive.name)
    assert {p.name: p.read_bytes() for p in (work / "written-out").iterdir()} == files
    print("ok   Linux creates, lists, tests, and extracts BoltLite Micro")

    for code, size in enumerate(("512", "1k", "2k", "4k", "8k"), start=9):
        run("create", "-0", "-b", size, "--micro", "stored.blm", *paths)
        expected = micro_ref.build_archive([(name.encode(), data, 0) for name, data in files.items()],
                                           code=code, version=0x0102)
        assert (work / "stored.blm").read_bytes() == expected
    run("create", "--micro", "--best", "best.blm", paths[0])
    assert micro_ref.parse((work / "best.blm").read_bytes())[0]["data"] == files["NOTES.TXT"]
    print("ok   Stored output matches the reference at every Micro block size")

    tree = work / "tree"
    (tree / "empty").mkdir(parents=True)
    (tree / "docs" / "nested").mkdir(parents=True)
    (tree / "docs" / "nested" / "readme.txt").write_bytes(b"directory paths in Micro 1.2\n")
    run("create", "--micro", "tree.blm", "tree")
    tree_entries = micro_ref.parse((work / "tree.blm").read_bytes())
    assert {(e["name"], e["type"]) for e in tree_entries} == {
        ("tree", "dir"), ("tree/docs", "dir"), ("tree/docs/nested", "dir"),
        ("tree/docs/nested/readme.txt", "file"), ("tree/empty", "dir")}
    run("extract", "-o", "tree-out", "tree.blm")
    assert (work / "tree-out/tree/docs/nested/readme.txt").read_bytes() == b"directory paths in Micro 1.2\n"
    assert (work / "tree-out/tree/empty").is_dir()
    print("ok   Linux creates and extracts nested and empty Micro directories")
    check_profiles(run, work)

    stored = micro_ref.build_archive([(b"HELLO.TXT", b"from a retro computer", 0), (b"EMPTY", b"", 0)])
    foreign = work / "retro.dat"
    foreign.write_bytes(stored + b"\x1a" * 80)
    assert "2 files OK" in run("test", foreign.name).stdout
    (work / "retro.001").write_bytes(stored)
    assert "HELLO.TXT" in run("list", "retro.001").stdout
    run("extract", "-n", "-o", "dry-run", foreign.name)
    assert not (work / "dry-run").exists()
    run("extract", "-o", "retro-out", foreign.name)
    assert (work / "retro-out/HELLO.TXT").read_bytes() == b"from a retro computer"
    assert (work / "retro-out/EMPTY").read_bytes() == b""
    target = work / "retro-out/HELLO.TXT"
    target.write_bytes(b"keep me")
    run("extract", "-o", "retro-out", foreign.name, fail=True)
    assert target.read_bytes() == b"keep me"
    run("extract", "-f", "-o", "retro-out", foreign.name)
    assert target.read_bytes() == b"from a retro computer"
    print("ok   Independent input, CP/M padding, dry-run, and force work")

    damaged = bytearray(stored)
    damaged[10 + 1 + len(b"HELLO.TXT") + 6 + 2] ^= 1
    damaged_path = work / "damaged.blm"
    damaged_path.write_bytes(damaged)
    assert "checksum mismatch" in run("test", damaged_path.name, fail=True).stdout
    target.write_bytes(b"keep me")
    run("extract", "-f", "-o", "retro-out", damaged_path.name, fail=True)
    assert target.read_bytes() == b"keep me"
    assert sorted(p.name for p in target.parent.iterdir()) == ["EMPTY", "HELLO.TXT"]
    (work / "truncated.blm").write_bytes(stored[:-1])
    run("extract", "-o", "truncated", "truncated.blm", fail=True)
    assert not (work / "truncated").exists()
    for bad_name in (b"../outside", b"back\\slash", b"\xff", b"./"):
        (work / "unsafe.blm").write_bytes(micro_ref.build_archive([(bad_name, b"x", 0)]))
        run("extract", "-o", "unsafe", "unsafe.blm", fail=True)
        assert not (work / "unsafe").exists()
    (work / "duplicate.blm").write_bytes(micro_ref.build_archive([(b"same", b"x", 0), (b"same", b"y", 0)]))
    run("extract", "-o", "duplicate", "duplicate.blm", fail=True)
    assert not (work / "duplicate").exists()
    (work / "flags.blm").write_bytes(micro_ref.build_archive([], header_flags=1))
    assert "unsupported archive feature" in run("info", "flags.blm", fail=True).stderr
    print("ok   Invalid framing, unsafe names, and bad checksums are rejected")

    (work / "future.blm").write_bytes(micro_ref.build_archive([(b"UNKNOWN", b"data", 99),
                                                               (b"GOOD", b"still readable", 0)]))
    assert "UNKNOWN" in run("list", "future.blm").stdout
    assert "unsupported compression method" in run("test", "future.blm", fail=True).stdout
    run("extract", "-o", "future", "future.blm", fail=True)
    assert not (work / "future/UNKNOWN").exists()
    assert (work / "future/GOOD").read_bytes() == b"still readable"

    original = archive.read_bytes()
    (work / "notes.txt").write_bytes(b"an ASCII-case collision")
    (work / "link").symlink_to(paths[0])
    for bad_args in (
        ("-b", "16k", archive.name, paths[0]),
        ("-F", archive.name, paths[0]),
        (archive.name, paths[0], "notes.txt"),
        (archive.name, "link"),
        (archive.name, "missing"),
    ):
        run("create", "--micro", *bad_args, fail=True)
        assert archive.read_bytes() == original
    with (work / "oversize").open("wb") as sparse:
        sparse.truncate(1 << 32)
    run("create", "--micro", archive.name, "oversize", fail=True)
    for edit in ("add", "delete"):
        assert "unavailable for Micro" in run(edit, archive.name, paths[0], fail=True).stderr
    assert archive.read_bytes() == original and not list(work.glob("bpvol_*"))
    print("ok   Unknown methods are skipped and failed writes preserve the archive")

    run("create", "-0", "standard.blm", paths[0])
    assert "Format version: 7" in run("info", "standard.blm").stdout
    assert "1 file OK" in run("test", "standard.blm").stdout
    print("ok   Standard archives still use format 7 regardless of the extension")

    if "--encrypt" in run("help", "advanced").stderr:
        run("create", "--micro", "--encrypt", "protected.blm", paths[0], fail=True)
        assert not (work / "protected.blm").exists()
        (work / "key").write_bytes(b"42" * 32 + b"\n")
        denied = run("list", "--key-file", "key", foreign.name, fail=True)
        assert denied.returncode == 4 and "--allow-plaintext" in denied.stderr
        assert "HELLO.TXT" in run("list", "--key-file", "key", "--allow-plaintext", foreign.name).stdout
        print("ok   Micro respects the encrypted build's plaintext policy")


if __name__ == "__main__":
    build = Path(__file__).resolve().parents[1] / "build"
    with tempfile.TemporaryDirectory(prefix="micro-linux-test-", dir=build) as temp:
        check_cli(os.path.abspath(sys.argv[1]), Path(temp))
