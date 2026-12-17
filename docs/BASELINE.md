# Baseline

Board 0x15, firmware v1.0.10, upstream commit `9c2f404`, verified against the
published artifacts in `bin/`.

## Reference artifacts

| Artifact | Size | SHA-256 |
|---|---|---|
| `ts0201_tz3000_0x15_zed_last_version.bin` | 154,484 | `34ab2ee190e99ca35b35a181934f5c7dd74ca5713c891dc0009ba28bb254c7e5` |
| `6565-0215-10103001-...zigbee` (native update) | 154,546 | `02b677236f5d6bd4c28a54d7e067fde65d8a8ef2fe9a5844f0538ea85d0d12ad` |
| `1141-d3a3-1111114b-...zigbee` (Tuya migration) | 154,546 | `4aacc36950468cb8ce7cce8b1b63428b53d05641fe141b0067678b4ec3baae0a` |

Firmware SHA-1: `a1740b3d6c1a0a172833a5aa77768adaa4a94072`.

OTA identity gating: the running firmware advertises manufacturer `0x6565` and
image type `0x0215` (`src/app_main.c`), so updates must use the `6565-0215-10103001`
image; the `1141-d3a3-1111114b` image only exists so the factory Tuya firmware
accepts the migration, and it is not a valid subsequent update.

## Toolchain comparison

| Exp | Compiler | Build date | Bytes differing vs reference |
|---|---|---|---|
| E01 | Linux `4.5.1.tc32-elf-1.5` | fallback `20250726` | 133,200 |
| E02 | Linux `4.5.1.tc32-elf-1.5` | release `20260711` | 133,196 |
| E03 | Windows `4.5.1-tc32-1.3` | fallback `20250726` | 7 |
| E04 | Windows `4.5.1-tc32-1.3` | release `20260711` | **0** |
| E05 | E04 repeated, independent checkout | release `20260711` | **0** |

E04 and E05 produce SHA-1 `a1740b3d6c1a0a172833a5aa77768adaa4a94072`, identical to
the reference, and their OTA images are byte-identical as well.

## What the numbers mean

- The 133,200-byte gap of the Linux package is instruction selection in six
  ZCL/SDK sites (`zcl_parseInWriteRspCmd`, `zcl_parseInReadReportCfgCmd`,
  `zcl_discAttrsHandler`, `zcl_parseInDiscAttrsRspCmd`, `nv_nwkFrameCountSearch`,
  `LoadTblCmdSet`), not a configuration error: sources, flags, link order and
  prebuilt libraries are identical.
- E03 is 7 bytes from the reference: 3 date characters plus the 4-byte trailing
  CRC32. The compiler package accounts for everything else.
- Package `1.3` with the release date is therefore the canonical build.

## Build date

The `makefile` derives `BUILD_DATE` with a `sed` expression whose quoting is broken,
so it silently falls back to `2025-07-26`. `scripts/build.sh` passes the release
value explicitly through `ZCL_VERSION_FILE`. Fixing the makefile is deferred: it
changes a reported ZCL attribute.

## Limitations

- The canonical build is Windows-only; Linux/WSL cannot run the 1.3 toolchain and
  keeps no cross-compiler. `scripts/build.sh --verify` does run anywhere.
- `-j` builds are not characterised; every hash above is from a serial build.
- No hardware validation: nothing was flashed, so behavioral equivalence is NOT RUN.

## F00 acceptance

| ID | Criterion | Result |
|---|---|---|
| B01 | Upstream baseline commit verified | PASS |
| B02 | Reference binary hash verified | PASS |
| B03 | Toolchain version and provenance documented | PASS |
| B04 | Production build completes successfully | PASS |
| B05 | Board and production flags verified | PASS |
| B06 | Two independent clean builds identical | PASS |
| B07 | Generated binary matches published binary | PASS |
| B08 | Binary differences classified | PASS |
| B09 | Build procedure documented and repeatable | PASS |
| B10 | Application firmware behavior unchanged | PASS |
| B11 | Native OTA vs Tuya migration distinguished | PASS |
