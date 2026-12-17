# AGENTS.md

Firmware for Tuya/TS0201 Zigbee temperature+humidity sensors on Telink TLSR8258
(TC32). Fork of https://github.com/slacky1965/ts0201_tz3000_zed; baseline commit
`9c2f404`, firmware v1.0.10, board 0x15.

## Project requirements

1. The normal power source is two rechargeable AAA NiMH cells, nominal 2400 mV.
   Operation across the normal NiMH discharge cycle is a requirement: do not
   reintroduce the assumption that a healthy battery is above 2.7 V, and do not
   treat an alkaline discharge curve as the design case.
2. NiMH compatibility is **not yet proven**. The acquisition gate in
   `src/app_sensor.c` uses experimental thresholds; the measurements that would
   support the claim are listed in `docs/VALIDATION.md`.
3. The CHT8305 datasheet minimum supply is 2500 mV. A measurement taken below it
   is not specified and must not be published, so the validity threshold must
   not be lowered to gain NiMH run time.

## Hard rules

1. Do not change firmware behavior unless the current phase in `docs/ROADMAP.md`
   mandates it: reporting/acquisition logic, CHT8305 drivers, bootloader, flash
   layout, persistent configuration, endpoints, attributes.
2. Do not modify, regenerate or delete the published binaries in `bin/`.
3. Do not flash hardware, publish releases, or push/open pull requests without
   explicit authorization.
4. The maintainer controls Git history: do not run `git add`, `commit`, `push`,
   `reset`, `rebase`, `amend`, branch switches or tags unless asked. Leave changes
   unstaged for review.
5. Do not commit proprietary toolchain or SDK binaries; the toolchain is fetched
   locally and verified by checksum.
6. Never patch generated binaries by hand to make a checksum match.

## Build and verify

Windows is the canonical environment (it reproduces the published artifacts):

```sh
./scripts/install-tc32.sh      # once: Telink TC32 1.3, checksum-verified
./scripts/build.sh             # build board 0x15 into out/artifacts/
./scripts/build.sh --baseline  # build and compare with the published hashes
./scripts/build.sh --verify    # verify bin/ only, no toolchain needed
```

Details in `docs/BUILD.md`; expected hashes and limitations in `docs/BASELINE.md`.

## Layout

| Path | Meaning |
|---|---|
| `makefile`, `project.mk`, `make/*.mk` | upstream build system, do not restructure |
| `src/` | application code; `src/common/board_*.h` holds board identity and pins |
| `tl_zigbee_sdk/` | vendored Telink Zigbee SDK 3.7.2.0 |
| `tools/` | firmware post-processing and flashing scripts |
| `bin/` | published release binaries and OTA images; read-only reference data |
| `docs/` | `BUILD.md`, `BASELINE.md`, `ROADMAP.md` |
| `scripts/` | toolchain install, build and verification |
| `tests/` | host regression suite (F01); `./tests/run.sh`, details in `tests/README.md` |

## Conventions

- C sources stay CRLF with tabs and the existing style; do not reformat untouched
  code.
- Shell scripts use LF (`.gitattributes`); `out/` is generated and ignored.
- Host-side tests (F01) build with the host compiler and need no TC32 toolchain.
