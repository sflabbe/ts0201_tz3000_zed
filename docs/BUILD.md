# Build

Board 0x15 (`BOARD_HXDZ_ZBWSD_V02`), firmware v1.0.10. The canonical environment is
the original Telink Windows TC32 1.3 toolchain; it reproduces the published firmware
and both OTA images byte for byte.

## 1. Toolchain

| Field | Value |
|---|---|
| Archive | `tc32_130_Windows.tar.xz` |
| URL | `https://doc.telink-semi.cn/tools/vsc/windows/toolchains/tc32_130_Windows.tar.xz` |
| Size | 27,299,736 bytes |
| SHA-256 | `f1763ed4a212000dd0b585fc718a7a602bbe059638b13cc7bb0c8b4e189ee620` |
| Compiler | `tc32-elf-gcc.exe (GCC) 4.5.1-tc32-1.3` |
| Binutils | `GNU ld` / `as` / `objcopy` 2.20 |
| Contents | PE32 i386 compiler plus an MSYS environment (`bin/bash.exe`, `bin/make.exe` 3.81) |

```sh
./scripts/install-tc32.sh                    # installs to $HOME/tc32-win-13
./scripts/install-tc32.sh --prefix /d/tc32   # alternative location, set TC32_ROOT
```

The script verifies the SHA-256, extracts, and restores the `tc32-elf/bin` staging
directory that the gcc driver expects for `as`/`ld`. It is a Windows toolchain: run
it in Git Bash, not in WSL. The toolchain is not redistributed by this repository.

## 2. Build

```sh
./scripts/build.sh             # build into out/artifacts/
./scripts/build.sh --baseline  # build, then compare with the published hashes
```

That drives the unmodified upstream makefile with the MSYS make from the toolchain
archive, equivalent to:

```
make clean
make PROJECT_NAME="ts0201_tz3000_0x15_zed" \
     PROJECT_DEF="-DBOARD=BOARD_HXDZ_ZBWSD_V02" \
     DEBUG="-DUART_PRINTF_MODE=OFF" \
     BIN_PATH=out/artifacts \
     COMPILE_PREFIX=<prefix>/tc32/bin/tc32 \
     ZCL_VERSION_FILE="'2','0','2','6','0','7','1','1'"
```

`BIN_PATH` redirects the firmware and both OTA images to `out/artifacts/`, so `bin/`
stays read-only reference data. `ZCL_VERSION_FILE` sets `BUILD_DATE` explicitly
because the upstream git derivation is broken (`docs/BASELINE.md`). The script also
exposes the host Python as `python3` (the makefile runs `tools/tl_check_fw.py` and
`tools/zigbee_ota.py`) and puts `tc32/bin` on `PATH`, where `cc1.exe` finds its DLLs.

## 3. Verify

```sh
./scripts/build.sh --baseline   # generated artifacts in out/artifacts/ vs baseline
./scripts/build.sh --verify     # published artifacts in bin/, no build
```

Both compare the firmware and both OTA images against the recorded SHA-256 values
(plus the firmware SHA-1) and print `result: PASS|FAIL`. `--verify` needs only
coreutils, so Linux or WSL CI can check the reference artifacts without a
cross-compiler.

## 4. Production settings (board 0x15)

| Setting | Value |
|---|---|
| `PROJECT_NAME` | `ts0201_tz3000_0x15_zed` |
| `PROJECT_DEF` | `-DBOARD=BOARD_HXDZ_ZBWSD_V02` (`0x15`) |
| `DEBUG` | `-DUART_PRINTF_MODE=OFF` (required; `ON` adds 5,296 bytes) |
| `CHIP_TYPE` | `TLSR_8258_512K` (`0x02`) -> `IMAGE_TYPE 0x0215` |
| `FILE_VERSION` | `0x10103001` |
| `BOOT_LOADER_MODE` | `0` (app at flash `0x0`) |
| Identity / sensor | `Slacky-DIY` / `TS0201-z-SlD`, CHT8305 |

## 5. Host-side tests

F01 regression tests build with the host compiler (gcc/clang on Linux, WSL or
Git Bash) and require no TC32 toolchain. Run them with `./tests/run.sh` (all
suites) or `./tests/run.sh <suite>`; results, provenance and mock limitations
are in `tests/README.md`. `./scripts/build.sh --verify` is the only check that
reads the published artifacts.

## 6. Notes

- Expected firmware: 154,484 bytes, SHA-1 `a1740b3d6c1a0a172833a5aa77768adaa4a94072`.
  Full hashes: `docs/BASELINE.md`.
- Serial build with fixed object order; do not use `-j` when comparing hashes.
- `out/` is regenerated on every build; a fresh clone guarantees a clean one.
