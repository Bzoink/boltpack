# BoltPack Documentation

BoltPack is a lightweight file archiver designed for maximum portability across
vintage and modern systems. This directory holds a small set of canonical
product documents plus a narrow set of support guides.

Start with `architecture.md` for the layer model, or `specification-1.0.md` when
you need exact format rules.

## Quick Start

```sh
make
./build/linux/boltpack c archive.bolt myfiles/
./build/linux/boltpack x archive.bolt
```

## Canonical Docs

| File | Purpose |
| --- | --- |
| `architecture.md` | Layer boundaries, core interfaces, progress model, and error flow |
| `specification-2.0.md` | Normative rules for archive format 7 (volume sets), used by every CLI (the full CLIs and the mini frontends: 16-bit DOS, Win16, OS/2 16-bit, CP/M-86, Linux mini) |
| `specification-1.0.md` | Normative rules for archive format 6, retired: no current program writes or reads it |
| `format.md` | Concise overview of the `.bolt` / `.blt` file format |
| [encryption.md](encryption.md) | Experimental encrypted archives (format 8): how to use them, what they protect and leak, their limits, and the format specification (Linux CLI, opt-in build) |
| `algorithms.md` | BoltLite, boltlz, and Fluff implementation behavior |
| `portability.md` | Supported environments, C89 constraints, and toolchain reference |
| `frontends.md` | Frontend responsibilities and platform-specific integration notes |

## Support Docs

| File | Purpose |
| ---------------------- | ------------------------------------------------------ |
| `BUILD.md` | Native build procedures and platform-specific caveats |
| `mini.md` | 16-bit mini variant architecture and capability limits |
| [16-bit-resource-accounting.md](16-bit-resource-accounting.md) | Watcom map sizes, 16-bit heap limits, and measured resource bounds |
| [interoperability-requirement-ledger.md](interoperability-requirement-ledger.md) | Format, extraction, naming, metadata, and Profile 1 acceptance by frontend/build |
| [target-compatibility-profiles.md](target-compatibility-profiles.md) | Writer-side target profiles, automatic filename aliases, and compatibility limits |
| [emulator-setup.md](emulator-setup.md) | Verified local Atari and Amiga emulator startup settings |
| [same-system-transfer.md](same-system-transfer.md) | What data and filesystem resources survive create-then-extract between two systems of the same type, per system |
| [recovery.md](recovery.md) | `boltpack-recover`: analyse, extract, rebuild and repair damaged archives and volume sets; the `.bpr` recovery file |
| [usable-roundtrip.md](usable-roundtrip.md) | Acceptance gate that runs restored applications, checks essential metadata and verifies failure preservation |
| [hardware-testing.md](hardware-testing.md) | How to test on real machines and report results; per-system test steps |
| [interoperability-matrix.md](interoperability-matrix.md) | Per-frontend capabilities and validation evidence |
| `DEPENDENCY-CHECKS.md` | Build and packaging dependency-check behavior |
| `RELEASES.md` | Release workflow (maintainer reference) |

## Codec Development and Evaluations

| File | Purpose |
| --- | --- |
| [boltlz-design.md](boltlz-design.md) | BoltLZ representation, token layout, and decoder constraints |
| [boltlz-development.md](boltlz-development.md) | BoltLZ implementation, benchmarks, and reproducible validation commands |
| [boltlz-validation-2026-10-14.md](boltlz-validation-2026-10-14.md) | Independent corpus evaluation and full-block robustness checks |
| [boltlite-evaluation-2026-10-14.md](boltlite-evaluation-2026-10-14.md) | BoltLite format-5 evaluation and measured tradeoffs |
| [fluff-experiments-2026-10-15.md](fluff-experiments-2026-10-15.md) | Measured Fluff ratio experiments and reproduction commands |
| [fluff-memory-2026-10-15.md](fluff-memory-2026-10-15.md) | Fluff allocation accounting, buffer reuse, and memory/speed measurements |

The dated codec reports retain measurements, corpus and source hashes, and
reproduction instructions. They describe the measured revisions; use
`algorithms.md` for current behavior. Current qualification gaps belong in the
interoperability matrix, requirement ledger, and hardware-testing guide.

## Elsewhere in the Repository

| File                  | Purpose                                          |
| --------------------- | ------------------------------------------------ |
| `../README.md`        | Project overview, downloads, and build summary   |
| `../CONTRIBUTING.md`  | Build and test steps, C89 rules, PR expectations |
| `../SECURITY.md`      | How to report a vulnerability                    |
| `../RELEASE-NOTES.md` | What changed in each version                     |
| `../CONTRIBUTORS.md`  | Project author and third-party attributions      |

## Repository Landmarks

| Path               | Purpose                                         |
| ------------------ | ----------------------------------------------- |
| `../src/core/`     | Portable archive core and codec implementations |
| `../src/frontend/` | Platform-specific frontends                     |
| `../test/`         | Unit tests, integration tests, and fixtures     |
| `../scripts/`      | Build, packaging, and release scripts           |

Use `specification-1.0.md` for exact rules, `algorithms.md` for current codec
behavior, and `frontends.md` or `portability.md` when working outward from the
core into platform-specific concerns.
