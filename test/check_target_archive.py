#!/usr/bin/env python3
"""Verify the read-only destination check with independent and CLI-written archives."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

import micro_ref


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client", type=Path)
    parser.add_argument("--creator", type=Path, help="host CLI to create format 7 fixtures")
    parser.add_argument("--runner", default="", help="runner for the client, for example wine")
    args = parser.parse_args()
    client = [*shlex.split(args.runner), str(args.client.resolve())]
    creator = [str(args.creator.resolve())] if args.creator else client

    with tempfile.TemporaryDirectory(prefix="bp-target-check-") as directory:
        root = Path(directory)

        def run(binary, *arguments, status=0):
            result = subprocess.run([*binary, *arguments], cwd=root,
                                    text=True, encoding="utf-8", errors="replace",
                                    capture_output=True, timeout=90)
            output = result.stdout + result.stderr
            if result.returncode != status:
                raise AssertionError((arguments, status, result.returncode, output))
            return output

        def check(profile, archive, status=0, message="Compatible with"):
            files = sorted(root.iterdir())
            before = (root / archive).read_bytes() if (root / archive).is_file() else None
            output = run(client, "check-target", f"--target-profile={profile}", archive,
                         status=status)
            assert message in output, output
            assert sorted(root.iterdir()) == files, "destination check created filesystem output"
            if before is not None:
                assert (root / archive).read_bytes() == before, "destination check modified its input"
            return output

        def micro(name, entries, code=13, version=0x0102):
            (root / name).write_bytes(micro_ref.build_archive(entries, code=code, version=version))

        names = ("c64", "cpm80", "apple2", "atari800", "dos16-cp850-mini", "cpm86-83")
        help_text = run(client, "check-target", "--help")
        assert all(profile in help_text for profile in names), help_text

        payload = b"unique destination check payload\n"
        micro("FLAT.BLM", [(b"FILE.TXT", payload, 0)], version=0x0101)
        for profile in ("c64", "cpm80", "atari800"):
            check(profile, "FLAT.BLM")
        check("apple2", "FLAT.BLM", 1, "accepts up to 4 KiB")
        check("dos16-cp850-mini", "FLAT.BLM", 1, "format 7")
        check("cpm86-83", "FLAT.BLM", 1, "format 7")
        check("made-up", "FLAT.BLM", 2, "unsupported check-target profile")
        check("c64", "MISSING.BLM", 2, "cannot open")

        micro("PRODOS.BLM", [(b"DOCS/SUB", b"", 0, True),
                             (b"DOCS/FILE.TXT", payload, 1)], code=12)
        check("apple2", "PRODOS.BLM")
        for profile in ("c64", "cpm80", "atari800"):
            check(profile, "PRODOS.BLM", 1, "outside the destination profile")
        micro("ORDER.BLM", [(b"DOCS/FILE.TXT", payload, 0),
                            (b"DOCS", b"", 0, True)], code=12)
        check("apple2", "ORDER.BLM", 1, "parent directory must appear first")
        micro("EMPTY.BLM", [])
        check("apple2", "EMPTY.BLM", 1, "accepts up to 4 KiB")
        micro("NAMES.BLM", [(b"BAD NAME.TXT", payload, 0), (b"BAD:NAME", payload, 0)],
              version=0x0101)
        check("c64", "NAMES.BLM", 1, "outside the destination profile")
        micro("CASE.BLM", [(b"FILE.TXT", payload, 0), (b"file.txt", payload, 0)])
        check("cpm80", "CASE.BLM", 1, "collision: FILE.TXT")
        broken = (root / "FLAT.BLM").read_bytes()
        (root / "BROKEN.BLM").write_bytes(broken.replace(payload, b"x" + payload[1:]))
        check("c64", "BROKEN.BLM", 2, "checksum")

        (root / "FILE.TXT").write_bytes(payload)
        run(creator, "create", "--target-profile=cpm86-83", "CPM.BLT", "FILE.TXT")
        check("cpm86-83", "CPM.BLT")
        check("c64", "CPM.BLT", 1, "requires a Micro archive")
        run(creator, "create", "--target-profile=dos16-cp850-mini", "DOS.BLT", "FILE.TXT")
        check("dos16-cp850-mini", "DOS.BLT")
        (root / "LARGE.TXT").write_bytes(bytes(range(256)) * 300)
        run(creator, "create", "-F", "-b", "64k", "FLUFF.BLT", "LARGE.TXT")
        output = check("dos16-cp850-mini", "FLUFF.BLT", 1, "Stored or BoltLite")
        assert "32 KiB Mini limit" in output, output
        (root / "CLOCK$.TXT").write_bytes(payload)
        run(creator, "create", "-0", "-b", "8k", "DEVICE.BLT", "CLOCK$.TXT")
        check("dos16-cp850-mini", "DEVICE.BLT", 1, "Unrepresentable name")
        run(creator, "create", "-0", "-b", "8k", "CPM2.BLT", "FILE.TXT")
        check("cpm86-83", "CPM2.BLT", 1, "cannot restore these attributes")
        several_files = [f"F{i:03}.TXT" for i in range(129)]
        for name in several_files:
            (root / name).write_bytes(b"")
        run(creator, "create", "-0", "-b", "8k", "LIMIT.BLT", *several_files)
        check("dos16-cp850-mini", "LIMIT.BLT", 1, "name index limit")

        run(creator, "create", "-0", "-b", "8k", "-v", "20k", "DISKS.BLT", "LARGE.TXT")
        output = check("dos16-cp850-mini", "DISKS.000")
        assert "(1 entry, 4 volumes)" in output, output
        (root / "DISKS.999").write_bytes((root / "DISKS.000").read_bytes())
        check("dos16-cp850-mini", "DISKS.999", 2, "outside the archive's volume set")
        check("cpm86-83", "DISKS.BLT", 1, "requires a single volume")
        os.remove(root / "DISKS.001")
        check("dos16-cp850-mini", "DISKS.BLT", 2, "DISKS.001")
    print("ok  read-only archive checks for all six destination profiles")


if __name__ == "__main__":
    main()
