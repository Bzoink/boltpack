#!/usr/bin/env python3
"""Verify that the Classic Mac 68k kit's copied core matches src/core."""
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
SHARED = ROOT / "src/core"
COPIED = ROOT / "src/frontend/macos9/68k/Source"
CORE_FILES = (
    "archive_micro_read.h",
    "archive_name.h",
    "archive_peek.h",
    "archiver.c",
    "archiver.h",
    "boltlite.c",
    "boltlite.h",
    "boltlz.c",
    "boltlz.h",
    "boltlz_config.h",
    "bp_codepage.c",
    "bp_codepage.h",
    "bp_sjis_table.h",
    "bp_metadata.h",
    "bp_types.h",
    "compress.c",
    "compress.h",
    "fluff.c",
    "fluff.h",
)
SUPPORT_FILES = ("mini/stack_probe.h", "micro/micro.h", "micro/micro_crc.c", "micro/micro_dec.c")
SHARED_CORE_FILES = {
    "archive_micro_read.h",
    "archive_name.h",
    "archive_peek.h",
    "archiver.c",
    "archiver.h",
    "boltlite.c",
    "boltlite.h",
    "boltlz.c",
    "boltlz.h",
    "boltlz_config.h",
    "bp_codepage.c",
    "bp_codepage.h",
    "bp_sjis_table.h",
    "bp_metadata.h",
    "bp_types.h",
    "compress.c",
    "compress.h",
    "fluff.c",
    "fluff.h",
}
INTENTIONALLY_NOT_COPIED = {
    "archive_any.c",      # the dispatcher between format 7 and the encrypted format 8: not built for classic Mac yet
    "archive_any.h",
    "archiver_enc.c",     # the format 8 (encrypted) reader: not built for classic Mac yet (plan phase 8)
    "archiver_enc.h",
    "archiver_micro.c",   # Micro creation currently uses the Linux CLI
    "archiver_micro.h",
    "boltpack_dll.c",
    "boltpack_dll.h",
    "bp_time.h",
    "fluff_fast.c",
    "fluff_fast.h",
    "fluff_json.c",
    "fluff_json.h",
    "fluff_simd.h",
    "fluff_trace.c",
    "fluff_trace.h",
}


def main() -> int:
    mismatches = []
    actual_shared = {path.name for path in SHARED.iterdir()
                     if path.suffix in (".c", ".h")}
    accounted = SHARED_CORE_FILES | INTENTIONALLY_NOT_COPIED
    if actual_shared != accounted:
        missing = sorted(actual_shared - accounted)
        stale = sorted(accounted - actual_shared)
        if missing:
            mismatches.append("new or uncategorized src/core files: " + ", ".join(missing))
        if stale:
            mismatches.append("accounted src/core files no longer present: " + ", ".join(stale))
    copied_shared = {path.name for path in COPIED.iterdir()
                     if path.suffix in (".c", ".h") and path.name != "main.c"}
    if copied_shared != SHARED_CORE_FILES:
        absent = sorted(SHARED_CORE_FILES - copied_shared)
        extra = sorted(copied_shared - SHARED_CORE_FILES)
        if absent:
            mismatches.append("missing copied core files: " + ", ".join(absent))
        if extra:
            mismatches.append("uncategorized files in copied core directory: " +
                              ", ".join(extra))
    for name in CORE_FILES:
        shared = SHARED / name
        copied = COPIED / name
        if not shared.is_file() or not copied.is_file():
            mismatches.append(f"{name}: missing shared or copied file")
        elif shared.read_bytes() != copied.read_bytes():
            mismatches.append(f"{name}: copied source differs from src/core")
    for name in SUPPORT_FILES:
        shared = SHARED / name
        copied = COPIED / name
        if not shared.is_file() or not copied.is_file():
            mismatches.append(f"{name}: missing shared or copied support file")
        elif shared.read_bytes() != copied.read_bytes():
            mismatches.append(f"{name}: copied support file differs from src/core")
    if mismatches:
        print("Classic Mac 68k copied-core check failed:", file=sys.stderr)
        for mismatch in mismatches:
            print(f"  {mismatch}", file=sys.stderr)
        return 1
    print("Classic Mac 68k copied core matches src/core "
          f"({len(CORE_FILES)} source files, {len(SUPPORT_FILES)} support files)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
