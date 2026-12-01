#!/usr/bin/env python3
"""Build the BoltPack Micro creator and extractor for one 8-bit target."""

import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
CORE = ROOT / "src/core/micro"
FRONTEND = ROOT / "src/frontend/micro"
CC65_TARGETS = {"c64": ("c64", "prg"), "apple2": ("apple2", "as"), "atari800": ("atari", "xex")}


def build_6502(src, platform):
    target, extension = CC65_TARGETS[platform]
    flags = ["cl65", "-t", target, "-Osir", "-I.", "-DMU_ASM_CRC16", "-DMU_ASM_NAME"]
    # Apple II has less free main memory after ProDOS and the C runtime load.
    # Keep both BoltLite block buffers at 4 KiB so BPMK fits on a 48 KiB machine.
    if platform == "apple2":
        flags.append("-DMU_BUF_CODE=12")
    common = ["micro_crc.c", "micro_asm_6502_crc_glue.c", "micro_asm_6502_name_glue.c",
              "micro_asm_6502_crc.s", "micro_asm_6502_name.s"]
    subprocess.run(flags + [
        "-DMU_ENABLE_COMPRESS", "-DMU_ASM_LITE_MATCH", "-o", f"BPMK.{extension}", "bpmk.c", "bpmk_stdio.c",
        *common, "micro_enc.c", "micro_asm_6502_match_glue.c", "micro_asm_6502_match.s",
    ], cwd=src, check=True)
    subprocess.run(flags + [
        "-DMU_ASM_LITE_DECODE", "-o", f"BPMX.{extension}", "bpmx.c", "bpmx_stdio.c",
        *common, "micro_dec.c", "micro_asm_6502_dec_glue.c", "micro_asm_6502_dec.s",
    ], cwd=src, check=True)
    return f"BPMK.{extension}", f"BPMX.{extension}"


def write_com(ihx, output):
    # CP/M loads COM files at 0100h. Fill the gap before the code at 0110h with zeros.
    base = 0x100
    image = bytearray(0x10000 - base)
    end = base
    for line in ihx.read_text(encoding="ascii").splitlines():
        if not line.startswith(":"):
            raise ValueError(f"{ihx.name}: invalid Intel HEX record")
        record = bytes.fromhex(line[1:])
        if len(record) < 5 or len(record) != record[0] + 5 or sum(record) % 256:
            raise ValueError(f"{ihx.name}: invalid Intel HEX record")
        if record[3] == 1:  # end-of-file record
            break
        address = int.from_bytes(record[1:3], "big")
        data = record[4:-1]
        limit = address + len(data)
        if record[3] != 0 or address < base or limit > 0x10000:
            raise ValueError(f"{ihx.name}: unexpected record in CP/M program")
        image[address - base:limit - base] = data
        end = max(end, limit)
    if end == base or image[0] != 0xC3:  # JP from 0100h to the startup code
        raise ValueError(f"{ihx.name}: missing CP/M entry point")
    output.write_bytes(image[:end - base])


def build_cpm(src, asm_match=True):
    flags = ["sdcc", "-mz80", "--opt-code-size", "-c", "-DMU_ASM_CRC16", "-DMU_ASM_NAME"]
    asm = ["micro_cpm_asm", "micro_asm_z80_crc", "micro_asm_z80_name", "micro_asm_z80_dec"]
    if asm_match:
        asm.append("micro_asm_z80_match")
    for module in asm:
        subprocess.run(["sdasz80", "-plosgff", module + ".s"], cwd=src, check=True)

    builds = (
        ("bpmk", "-DMU_ENABLE_COMPRESS" + (" -DMU_ASM_LITE_MATCH_Z80" if asm_match else ""),
         ["micro_enc", "micro_asm_z80_crc_glue", "micro_asm_z80_name_glue"] +
         (["micro_asm_z80_match_glue"] if asm_match else []),
         ["micro_asm_z80_crc", "micro_asm_z80_name"] + (["micro_asm_z80_match"] if asm_match else [])),
        ("bpmx", "-DMU_ASM_LITE_DECODE",
         ["micro_dec", "micro_asm_z80_crc_glue", "micro_asm_z80_dec_glue", "micro_asm_z80_name_glue"],
         ["micro_asm_z80_crc", "micro_asm_z80_dec", "micro_asm_z80_name"]),
    )
    for program, define, core, asm in builds:
        modules = [program, program + "_cpm", "micro_cpm", "micro_crc", *core]
        for module in modules:
            subprocess.run(flags + define.split() + ["-I.", module + ".c"], cwd=src, check=True)
        ihx = program + ".ihx"
        rels = ["micro_cpm_asm.rel"] + [module + ".rel" for module in modules + asm]
        subprocess.run(["sdcc", "-mz80", "--no-std-crt0", "--code-loc", "0x0110", "--data-loc", "0x4000",
                        *rels, "-o", ihx], cwd=src, check=True)
        write_com(src / ihx, src / (program.upper() + ".COM"))
    return "BPMK.COM", "BPMX.COM"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("platform", choices=[*CC65_TARGETS, "cpm80"])
    parser.add_argument("--output", type=Path, help="output directory (default: build/micro/PLATFORM)")
    parser.add_argument("--c-encoder", action="store_true", help="use the C BoltLite match loop on CP/M-80")
    args = parser.parse_args()
    output = args.output or ROOT / "build/micro" / args.platform
    try:
        output.mkdir(parents=True, exist_ok=True)
        # cc65 and SDCC emit object files beside their sources.
        with tempfile.TemporaryDirectory(prefix=".build-", dir=output) as temp:
            src = Path(temp)
            for directory in (CORE, FRONTEND):
                for source in directory.iterdir():
                    if source.suffix in (".c", ".h", ".s"):
                        shutil.copyfile(source, src / source.name)
            names = build_cpm(src, not args.c_encoder) if args.platform == "cpm80" else build_6502(src, args.platform)
            for name in names:
                binary = src / name
                size = binary.stat().st_size
                binary.replace(output / name)
                print(f"{output / name} ({size:,} bytes)")
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"build_micro: {error}\n")


if __name__ == "__main__":
    main()
