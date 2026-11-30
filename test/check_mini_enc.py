#!/usr/bin/env python3
"""Exercise the Ascon-only Mini CLI against full BoltPack archives."""
import argparse
import os
from pathlib import Path
import random
import shlex
import shutil
import subprocess
import tempfile
import zlib

ROOT = Path(__file__).resolve().parent.parent


def run(command, cwd, timeout=45, env=None):
    return subprocess.run(command, cwd=cwd, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, text=True,
                          errors="replace", env=env, timeout=timeout)


def checked(result):
    if result.returncode:
        raise AssertionError(result.stdout)
    return result.stdout


def present(work, name):
    return next((p for p in work.iterdir() if p.name.upper() == name), None)


def tamper_block(archive):
    # Keep the frame CRC valid so this exercises the authentication check.
    frame = 84
    header_length = int.from_bytes(archive[frame + 4:frame + 8], "little")
    frame += 12 + header_length
    assert archive[frame] == 2
    end = frame + 8 + int.from_bytes(archive[frame + 4:frame + 8], "little")
    archive[frame + 24] ^= 1
    archive[end:end + 4] = zlib.crc32(archive[frame:end]).to_bytes(4, "little")
    return archive


def dos_commands(args, work, commands):
    shutil.copyfile(args.mini.resolve(), work / "BOLTPACK.EXE")
    env = dict(os.environ, WATCOM=str(args.watcom),
               INCLUDE=str(args.watcom / "h"),
               PATH=str(args.watcom / "binl64") + os.pathsep + os.environ["PATH"])
    checked(run([str(args.watcom / "binl64/wcl"), "-q", "-bt=dos", "-mc", "-0",
                 "-fe=RUN.EXE", str(ROOT / "test/dos/guest_runner.c")], work, env=env))
    (work / "COMMANDS.TXT").write_bytes(
        ("\r\n".join(" ".join(command) for command in commands) + "\r\n").encode("ascii"))
    env.update(SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    startup = [args.dosbox, "-nopromptfolder", "-nogui", "-fastlaunch",
               "-time-limit", "120", "-set", "dos lfn=false", "-set",
               "cpu cputype=8086", "-set", "cpu cycles=max", "-c",
               f'mount c "{work}"', "-c", "c:", "-c", "set BP_TZ_OFFSET=0",
               "-c", "RUN.EXE", "-c", "exit"]
    log = checked(run(startup, work, timeout=130, env=env))
    if not (work / "FINISH.TXT").is_file():
        raise AssertionError(log[-3000:])
    statuses = (work / "RESULT.TXT").read_text().split()
    if len(statuses) != len(commands):
        raise AssertionError(statuses)
    return [(int(status), (work / f"LOG{i:02d}.TXT").read_text(errors="replace"))
            for i, status in enumerate(statuses)]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--platform", choices=("linux", "dos", "cpm86"), required=True)
    parser.add_argument("--mini", type=Path, required=True)
    parser.add_argument("--full", type=Path, required=True)
    parser.add_argument("--runner", default="", help="Optional Linux execution wrapper")
    parser.add_argument("--watcom", type=Path, default=Path("/opt/watcom"))
    parser.add_argument("--dosbox", default="dosbox-x")
    parser.add_argument("--emu2", default="emu2")
    args = parser.parse_args()
    cpm = args.platform == "cpm86"
    count = 0

    def expect(ok, label, detail=""):
        nonlocal count
        if not ok:
            raise AssertionError(f"{label}\n{detail}")
        count += 1
        print("PASS " + label)

    with tempfile.TemporaryDirectory(prefix="mini-enc-") as directory:
        work = Path(directory)

        def full(*argv):
            return checked(run([str(args.full.resolve()), *argv], work))

        rng = random.Random(12)
        data = b"BoltPack Mini test\n" * 1900 + rng.randbytes(22000)
        (work / "PAYLOAD.BIN").write_bytes(data)
        (work / "INPUT.BIN").write_bytes(data)
        key = bytes(range(32))
        (work / "KEY.HEX").write_text(key.hex() + "\r\n")
        (work / "KEY.RAW").write_bytes(key)
        (work / "BAD.HEX").write_text(bytes(reversed(key)).hex() + "\n")
        # Include DOS text control bytes in the binary entropy input.
        (work / "ENTROPY.BIN").write_bytes(b"\x1a\r\n" + rng.randbytes(253))
        (work / "VOLUME.BIN").write_bytes(rng.randbytes(256))
        (work / "PW.TXT").write_text("test password\n")
        full("c", "--encrypt", "--key-file", "KEY.HEX", "-1", "-b", "16k", "ASCON.BLT", "PAYLOAD.BIN")
        full("c", "--encrypt", "--key-file", "KEY.HEX", "--cipher", "xchacha", "S1KEY.BLT", "PAYLOAD.BIN")
        full("c", "--encrypt", "--password-file", "PW.TXT", "--kdf-profile", "fast", "S1PASS.BLT", "PAYLOAD.BIN")
        full("c", "PLAIN.BLT", "PAYLOAD.BIN")
        if not cpm:
            full("c", "--encrypt", "--key-file", "KEY.HEX", "-2", "-v", "24K", "S2SET.blt", "PAYLOAD.BIN")
            (work / "BADTAG.BLT").write_bytes(tamper_block(bytearray((work / "ASCON.BLT").read_bytes())))
            (work / "TREE" / "EMPTY").mkdir(parents=True)
            (work / "TREE" / "ITEM.BIN").write_bytes(b"directory payload")
            (work / "DIRRAND.BIN").write_bytes(rng.randbytes(256))
        (work / "PAYLOAD.BIN").unlink()

        tests = []

        def case(label, command, status=0, message=None):
            tests.append((label, command.split(), status, message))

        key_opt = "--key-file KEY.HEX"
        case("lists a Linux Ascon archive", f"l {key_opt} ASCON.BLT", message="PAYLOAD.BIN")
        case("reports information for an Ascon archive", f"i {key_opt} ASCON.BLT")
        case("verifies a Linux Ascon archive", f"t {key_opt} ASCON.BLT", message="OK")
        case("extracts a Linux Ascon archive", f"x {key_opt} ASCON.BLT" + ("" if cpm else " OUT1"), None)
        case("identifies S1 without a key", "l S1KEY.BLT", 1, "XChaCha20/S1")
        case("identifies password-based S1", f"t {key_opt} S1PASS.BLT", 1, "XChaCha20/S1")
        case("rejects a missing key for S2", "l ASCON.BLT", 1, "--key-file")
        case("rejects a wrong key for S2", "l --key-file BAD.HEX ASCON.BLT", 1, "--key-file")
        case("refuses plain archives with a key", f"l {key_opt} PLAIN.BLT", 1, "--allow-plaintext")
        case("accepts an explicit plain exception", f"l {key_opt} --allow-plaintext PLAIN.BLT")
        case("refuses encryption without entropy", f"c --encrypt {key_opt} NOENT.BLT INPUT.BIN", 1, "--entropy-file")
        case("refuses plain creation with a key", f"c {key_opt} NOK.BLT INPUT.BIN", 1, "--encrypt")
        case("creates a BoltLite Ascon archive",
             f"c NEW.BLT -m1 -b16k --encrypt {key_opt} --entropy-file ENTROPY.BIN INPUT.BIN", None if cpm else 0)
        if not cpm:
            case("reads a key with binary text control bytes", "t --key-file KEY.RAW ASCON.BLT", message="OK")
            case("tests a Linux BoltLZ encrypted set", f"t {key_opt} S2SET.000", message="OK")
            case("extracts a Linux encrypted set", f"x {key_opt} S2SET.000 OUT2", None)
            case("creates an encrypted volume set",
                 f"c -m0 -v 24K --encrypt {key_opt} --entropy-file VOLUME.BIN NEWVOL.BLT INPUT.BIN")
            case("refuses changed ciphertext with a valid frame CRC", f"x {key_opt} BADTAG.BLT OUTBAD", 1)
            case("creates encrypted directory entries",
                 f"c -m1 -b8k --encrypt {key_opt} --entropy-file DIRRAND.BIN TREE.BLT TREE")
            case("restores encrypted directories and their entries", f"x {key_opt} TREE.BLT OUTTREE", None)
        commands = [argv for _, argv, _, _ in tests]

        if args.platform == "dos":
            results = dos_commands(args, work, commands)
        elif cpm:
            shutil.copyfile(args.mini.resolve(), work / "BPMINI.CMD")
            results = []
            for command in commands:
                invocation = shlex.join([args.emu2, "-c", "8086", "BPMINI.CMD", *command])
                result = run(["script", "-qec", invocation, "/dev/null"], work)
                results.append((result.returncode, result.stdout))
        else:
            results = []
            for command in commands:
                result = run([*shlex.split(args.runner), str(args.mini.resolve()), *command], work)
                results.append((result.returncode, result.stdout))

        for (label, command, status, message), (actual, log) in zip(tests, results):
            exit_ok = cpm or status is None or actual == status
            if not cpm and command[0] == "x" and status is None:
                exit_ok = actual == 0 or (actual == 1 and "attributes were not restored" in log)
            if cpm and command[0] == "c" and status != 1:
                exit_ok = present(work, "NEW.BLT") is not None
            expect(exit_ok and (message is None or message in log), label,
                   f"exit {actual}, expected {status}\n{log}")

        payload_dir = work if cpm else work / "OUT1"
        payload = present(payload_dir, "PAYLOAD.BIN")
        expect(payload is not None and payload.read_bytes() == data, "single volume extracts exact bytes")
        expect(present(work, "NOENT.BLT") is None and present(work, "NOK.BLT") is None,
               "refused creates publish no archive")

        for name in (("NEW.BLT",) if cpm else ("NEW.BLT", "NEWVOL.BLT")):
            archive = present(work, name)
            expect(archive is not None and archive.read_bytes()[4:6] == b"\x08\0",
                   f"{name} is format 8")
            full("t", "--key-file", "KEY.HEX", archive.name)
            target = "LIN" + name.split(".")[0]
            extraction = run([str(args.full.resolve()), "x", "--key-file",
                              "KEY.HEX", "-o", target, archive.name], work)
            if extraction.returncode and "attributes were not restored" not in extraction.stdout:
                raise AssertionError(extraction.stdout)
            result = present(work / target, "INPUT.BIN")
            expect(result is not None and result.read_bytes() == data, f"full BoltPack restores {name}")
        if not cpm:
            output = present(work / "OUT2", "PAYLOAD.BIN")
            expect(output is not None and output.read_bytes() == data, "encrypted volume set extracts exact bytes")
            expect(present(work, "NEWVOL.000") is not None, "Mini creates numbered encrypted volumes")
            expect(not list((work / "OUTBAD").rglob("*")), "no output is published after authentication failure")
            tree = present(work / "OUTTREE", "TREE")
            empty = present(tree, "EMPTY") if tree is not None else None
            item = present(tree, "ITEM.BIN") if tree is not None else None
            expect(empty is not None and empty.is_dir() and item is not None
                   and item.read_bytes() == b"directory payload",
                   "directory round trip preserves the empty directory and file data")
    print(f"check_mini_enc ({args.platform}): {count} checks passed")


if __name__ == "__main__":
    main()
