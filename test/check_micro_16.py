#!/usr/bin/env python3
"""Check the split Mini and Micro programs under DOSBox-X and emu2."""
import argparse
from pathlib import Path
import shlex
import shutil
import subprocess
import tempfile

from check_mini_enc import dos_commands, present
import micro_ref

ROOT = Path(__file__).resolve().parents[1]
PAYLOAD = (b"BoltPack Micro across two tools.\r\n" * 1000)[:32768]


def actual_bytes(work, name):
    path = present(work, name)
    assert path is not None, f"missing {name} in {work}"
    return path.read_bytes()


def write_fixtures(work, full):
    (work / "PAYLOAD.BIN").write_bytes(PAYLOAD)
    (work / "EMPTY").touch()
    for options, name in ((["--micro", "-1", "-b", "8k"], "MICRO.DAT"),
                          (["-0", "-b", "8k"], "STD.DAT")):
        subprocess.run([full, "c", *options, name, "PAYLOAD.BIN", "EMPTY"],
                       cwd=work, check=True, stdout=subprocess.DEVNULL)
    assert micro_ref.parse((work / "MICRO.DAT").read_bytes())[0]["blocks"][0][0] < 8192
    (work / "PAYLOAD.BIN").unlink()
    (work / "EMPTY").unlink()


def guest(args, executable, work, tests):
    commands = [command.split() for command, _, _ in tests]
    if args.platform == "dos":
        args.mini = executable
        results = dos_commands(args, work, commands)
    else:
        shutil.copyfile(executable, work / "GUEST.CMD")
        results = []
        for command in commands:
            line = shlex.join([args.emu2, "-c", "8086", "GUEST.CMD",
                               *(argument.upper() for argument in command)])
            result = subprocess.run(["script", "-qec", line, "/dev/null"],
                                    cwd=work, stdout=subprocess.PIPE,
                                    stderr=subprocess.STDOUT, text=True,
                                    errors="replace", timeout=30)
            results.append((result.returncode, result.stdout))

    for (command, expected, message), (status, log) in zip(tests, results):
        # emu2 reports its own return status. Check the guest message and
        # filesystem effects when a CP/M-86 command refuses an operation.
        if args.platform == "dos" or expected == 0:
            assert status == expected, (command, status, log)
        if message:
            assert message in log, (command, log)


def check_mini(args, mini, work):
    write_fixtures(work, args.full)
    shutil.copyfile(work / "MICRO.DAT", work / "MICRO.001")
    (work / "INPUT.BIN").write_bytes(PAYLOAD)
    tests = [(f"{command} MICRO.DAT", 1, "Use BPMICRO") for command in "ltix"]
    tests += [("l MICRO.001", 1, "Use BPMICRO"),
              ("c --micro WRONG.BLM INPUT.BIN", 1, "Use BPMICRO C"),
              ("t STD.DAT", 0, "OK"),
              ("c NEW.BLT INPUT.BIN", 0, None),
              ("c MICRO.DAT INPUT.BIN", 1, "Use BPMICRO")]
    if args.platform == "dos":
        shutil.copyfile(work / "MICRO.DAT", work / "SET.000")
        tests += [("c -v 16Ki MICRO.DAT INPUT.BIN", 1, "Use BPMICRO"),
                  ("c -v 16Ki -b8k -m0 SET.BLT INPUT.BIN", 1, "Use BPMICRO")]
    guest(args, mini, work, tests)
    assert present(work, "PAYLOAD.BIN") is None
    assert present(work, "WRONG.BLM") is None
    assert actual_bytes(work, "NEW.BLT")[:6] == b"BOLT\x07\0"
    assert actual_bytes(work, "MICRO.DAT") == actual_bytes(work, "MICRO.001")
    if args.platform == "dos":
        assert actual_bytes(work, "SET.000") == actual_bytes(work, "MICRO.DAT")
        assert present(work, "SET.BLT") is None


def check_micro(args, work):
    write_fixtures(work, args.full)
    (work / "INPUT.BIN").write_bytes(PAYLOAD)
    (work / "ZERO").touch()
    (work / "RAW.DAT").write_bytes(micro_ref.build_archive([(b"RAW", PAYLOAD, 0)]))
    (work / "ALIAS.BLM").write_bytes(micro_ref.build_archive([
        (b"ALIAS", b"first", 0), (b"alias", b"second", 0),
    ]))
    (work / "EXISTS.BLM").write_bytes(micro_ref.build_archive([
        (b"BEFORE", b"earlier member", 0), (b"INPUT.BIN", b"overwrite attempt", 0),
    ]))
    corrupt = bytearray(micro_ref.build_archive([(b"BROKEN", b"corrupt", 0)]))
    corrupt[-2] ^= 1
    (work / "BAD.BLM").write_bytes(corrupt)
    (work / "SHORT.BLM").write_bytes(corrupt[:-1])
    tests = [(f"{command} STD.DAT", 1, f"Use BPMINI {command.upper()}")
             for command in "ltix"]
    if args.platform == "dos":
        (work / "OUT").mkdir()
    tests += [
        ("c STD.DAT INPUT.BIN", 1, "Use BPMINI to open it"),
        ("i MICRO.DAT", 0, "Micro 1"),
        ("l MICRO.DAT", 0, "BoltLite"),
        ("t MICRO.DAT", 0, "Testing PAYLOAD.BIN"),
        ("x ALIAS.BLM", 1, "duplicate destination name"),
        ("x EXISTS.BLM", 1, "destination already exists"),
        ("x SHORT.BLM", 1, "truncated"),
        ("x BAD.BLM", 1, "CRC-16 mismatch"),
        ("x RAW.DAT", 0, "Extracted RAW"),
        ("x MICRO.DAT" + (" OUT" if args.platform == "dos" else ""), 0, "PAYLOAD.BIN"),
        ("c NEW.BLM INPUT.BIN ZERO", 0, None),
        ("c NEW.BLM INPUT.BIN", 1, "destination already exists"),
        ("c -m1 LITE.BLM INPUT.BIN ZERO", 0, None),
        ("c -m2 INVALID.BLM INPUT.BIN", 1, "use -m0 or -m1"),
        ("t NEW.BLM", 0, "Testing ZERO"),
        ("t LITE.BLM", 0, "Testing INPUT.BIN"),
    ]
    guest(args, args.micro, work, tests)
    (work / "INPUT.BIN").unlink()
    (work / "ZERO").unlink()
    guest(args, args.micro, work, [("x LITE.BLM", 0, "Extracted INPUT.BIN")])
    for refused in ("ALIAS", "BEFORE", "BROKEN"):
        assert present(work, refused) is None, refused
    assert actual_bytes(work, "INPUT.BIN") == PAYLOAD
    assert actual_bytes(work, "RAW") == PAYLOAD
    extract = work / "OUT" if args.platform == "dos" else work
    assert actual_bytes(extract, "PAYLOAD.BIN") == PAYLOAD
    assert actual_bytes(extract, "EMPTY") == b""
    stored = micro_ref.parse(actual_bytes(work, "NEW.BLM"))
    assert [(entry["name"], entry["data"], entry["method"]) for entry in stored] == [
        ("INPUT.BIN", PAYLOAD, 0), ("ZERO", b"", 0),
    ]
    lite = micro_ref.parse(actual_bytes(work, "LITE.BLM"))
    assert [(entry["name"], entry["data"], entry["method"]) for entry in lite] == [
        ("INPUT.BIN", PAYLOAD, 1), ("ZERO", b"", 1),
    ]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", required=True, choices=("dos", "cpm86"))
    parser.add_argument("--mini", required=True, type=Path)
    parser.add_argument("--micro", required=True, type=Path)
    parser.add_argument("--full", required=True, type=Path)
    parser.add_argument("--watcom", type=Path, default=Path("/opt/watcom"))
    parser.add_argument("--dosbox", default="dosbox-x")
    parser.add_argument("--emu2", default="emu2")
    args = parser.parse_args()
    args.full = args.full.resolve()
    mini = args.mini.resolve()
    args.micro = args.micro.resolve()

    with tempfile.TemporaryDirectory(prefix="micro16-test-", dir=ROOT / "build") as directory:
        work = Path(directory)
        (work / "mini").mkdir()
        (work / "micro").mkdir()
        check_mini(args, mini, work / "mini")
        check_micro(args, work / "micro")
    print(f"PASS {args.platform}: Micro and standard creation, extraction, integrity checks and reciprocal handoffs")


if __name__ == "__main__":
    main()
