# BoltPack Documentation

BoltPack is a lightweight file archiver designed for maximum portability across
vintage and modern systems. This directory holds a small set of canonical
product documents plus a narrow set of support guides.

Start with [the format overview](format.md) to choose the right format
reference, or [the architecture guide](architecture.md) to understand the code.

## Quick Start

```sh
make
./build/linux/boltpack c archive.bolt myfiles/
./build/linux/boltpack x archive.bolt
```

## Canonical Docs

| File | Purpose |
| --- | --- |
| [architecture.md](architecture.md) | Layer boundaries, core interfaces, progress model, and error flow |
| [format.md](format.md) | Format overview and guidance for opening retired archives |
| [specification-2.0.md](specification-2.0.md) | Standard archive format 7, including volume sets |
| [encryption.md](encryption.md) | Opt-in encrypted format 8, supported builds, and limitations |
| [micro-format-1.2.md](micro-format-1.2.md) | Micro 1.2 directory paths, Micro 1.1 compatibility, and the wire format |
| [algorithms.md](algorithms.md) | BoltLite, BoltLZ, and Fluff implementation behavior |
| [portability.md](portability.md) | Supported environments, C89 constraints, and toolchain reference |
| [frontends.md](frontends.md) | Frontend responsibilities and platform-specific integration notes |

## Support Docs

| File | Purpose |
| ---------------------- | ------------------------------------------------------ |
| [BUILD.md](BUILD.md) | Build prerequisites, native build procedures, and platform-specific caveats |
| [mini.md](mini.md) | Mini architecture, capability limits, and the 16-bit Micro companion |
| [16-bit-resource-accounting.md](16-bit-resource-accounting.md) | Watcom map sizes, 16-bit heap limits, and measured resource bounds |
| [interoperability-requirement-ledger.md](interoperability-requirement-ledger.md) | Format, extraction, naming, metadata, and Profile 1 acceptance by frontend/build |
| [target-compatibility-profiles.md](target-compatibility-profiles.md) | Writer-side target profiles, automatic filename aliases, and compatibility limits |
| [emulator-setup.md](emulator-setup.md) | Setup instructions and recorded emulator runs for vintage targets |
| [same-system-transfer.md](same-system-transfer.md) | What data and filesystem resources survive create-then-extract between two systems of the same type, per system |
| [recovery.md](recovery.md) | `boltpack-recover`: analyse, extract, rebuild and repair damaged archives and volume sets; the `.bpr` recovery file |
| [usable-roundtrip.md](usable-roundtrip.md) | Acceptance gate that runs restored applications, checks essential metadata and verifies failure preservation |
| [hardware-testing.md](hardware-testing.md) | How to test on real machines and report results; per-system test steps |
| [interoperability-matrix.md](interoperability-matrix.md) | Per-frontend capabilities and validation evidence |
| [RELEASES.md](RELEASES.md) | Release workflow (maintainer reference) |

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
