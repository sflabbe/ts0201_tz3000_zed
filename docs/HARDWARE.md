# Hardware - board 0x15 recovery and programming (F08.0)

Research only. Nothing was connected, opened, erased or flashed, and no physical
statement in this file was measured. Every row is marked **verified** (reproducible
from this repository, or from a cited upstream document) or **assumed** (needs the
bench, `docs/F08_PLAN.md`).

## Identity

| Item | Value | Source |
|---|---|---|
| Board | `0x15`, `BOARD_HXDZ_ZBWSD_V02` | `src/include/version_cfg.h`, `scripts/build.sh` |
| MCU | TLSR8258, TC32, `CHIP_TYPE = TLSR_8258_512K` | `src/common/comm_cfg.h:96` |
| Sensor | CHT8305 over hardware I2C, 200 kHz | `src/common/board_hxdz_zbwsd_v02.h` |
| Published firmware | v1.0.10, 154,484 bytes, SHA-256 `34ab2ee1...54c7e5` | `docs/BASELINE.md` |
| Z2M model | `TS0201-z-SlD`, manufacturer name `Slacky-DIY` | `zigbee2mqtt/ts0201-z-sld.js` |

## Pin map

Verified from `src/common/board_hxdz_zbwsd_v02.h` and the SDK's
`platform/chip_8258/gpio_default.h`:

| Function | Port | Note |
|---|---|---|
| I2C SDA | PC2 | hardware I2C group C2C3, 200 kHz |
| I2C SCL | PC3 | |
| Battery / supply ADC | PC5 | `drv_get_adc_data()`, VBAT mode, also `voltage_detect()` |
| LED status | PB4 | active high per `LED_ON` |
| LED power | PA0 | |
| Button | PC0 | 1 MOhm pull-up, wake source |
| Debug UART TX | PB1 | only in a `UART_PRINTF_MODE` build |
| **SWS (programming)** | **PA7** | SDK default `PA7_FUNC = AS_SWIRE`, `PM_PIN_PULLUP_1M` |

- **Ground.** The programming return is the board's own ground; the practical
  reference point is the battery negative terminal. Which pad is easiest to
  reach, and whether it is a dedicated pad or the cell holder, is a board fact
  that has to be found on the device - no drawing in this repository shows it.
- **No schematic, no board drawing.** `doc/` contains photographs only
  (`doc/images/*.jpg`), and none of them is annotated. The upstream project page
  and pvvx's TS0201 notes document the *sensor*, not this PCB's netlist. There is
  therefore **no public, revision-specific programming procedure**: the
  `flash*` targets in the makefile are the author's procedure, and they have
  never been executed in this repository (F00 recorded "nothing flashed"). The
  procedure in this file is a reconstruction from the firmware and the upstream
  programmer documentation, and it is **unverified until R1-R4 pass**.

- **PA7 is the chip's single-wire programming pad.** The board header does not
  assign it, so the application never reconfigures it. **Assumed:** the PCB
  exposes it (through-hole, test pad or the chip's own pad). The photographs in
  `doc/images/` are unlabelled and do not establish it. Confirm by continuity
  from the candidate pad to the PA7 pin before connecting anything.
- **Do not transfer a pinout from another TLSR8258 board.** The MCU's alternate
  functions are fixed, but which pads are bonded, which rail the sensor sits on
  and where the pull-ups are, are board facts. Board `0x23` (ZG-227Z) and board
  `0x15` share the SDK and nothing else.

## Programming tools in the tree

| Tool | Version | What it is | Use |
|---|---|---|---|
| `tools/TlsrPgm.py` | pvvx TLSRPGM `31.10.23` | SWire programmer over a USB-UART adapter; reads, writes, erases flash, stops/starts the CPU, dumps chip info | the recovery path, and what the makefile's `flash*` targets call |
| `tools/TlsrComProg.py` | pvvx "TLSR825x Floader" `10.11.20` | UART loader protocol (`VER`, `RBF`, `WBF`, `EFS`, `EAF`, `JDC`) against a loader already running on the chip | bulk writes on a working board; useless on a blank or bricked chip |
| `tools/make_ota.py`, `tools/make_ota_tuya.py`, `tools/zigbee_ota.py` | - | image packaging, see `docs/OTA.md` | |
| `tools/tl_check_fw.py` | - | patches the Telink header (magic, length, CRC32) after `objcopy` | called by the makefile |

`TlsrPgm.py` options used by this repository's makefile:
`-p<port>`, `-z11` (wait for the CPU to start), `-a 100` (activation),
`-s` (stop CPU first), `-m` (soft reset afterwards), operations `i` (chip
info), `rf` (read flash), `we` (write with sector erase), `ea` (erase all).

**Address warning.** This build is `BOOT_LOADER_MODE = 0` (`src/common/comm_cfg.h`),
so the application lives at `0x0`. The makefile's `flash0` target is the correct
one; `flash8000` and `flash-bootloader` belong to a bootloader flash map this
board does not use, and writing `bin/bootloader/bootloader.bin` here would
overwrite the application. `bin/bootloader/bootloader.bin` is not part of the
published artifacts for board `0x15`.

## Programmer hardware

Two documented options (pvvx `TLSRPGM` README, verified externally, 2026-12-17):

1. TB-03F/TB-04 kit module (TLSR8253) plus a USB-UART adapter (CH340 or
   PL2303): `PD3` to RESET, `PD4` to SWS, `PB4` to target power, **16 mA max**.
2. EBYTE ET180-Z6907A (TLSR8269) direct USB: `PB1` to RESET, `PA7` to SWS,
   `PC4` to target power, **4 mA max**, `PE2`/`PE3` USB D-/D+.

Rules:

- **3.3 V logic only.** Never a 5 V adapter, never an RS-232 level shifter.
- Common ground is mandatory; connect it before the signal.
- **Do not power the sensor board from the programmer.** 4-16 mA cannot run a
  node that draws tens of milliamps on transmit, and a brown-out during a write
  is the one plausible way to corrupt the dump. Power the board from its own
  cells, or from a bench supply at the measured cell voltage.
- TLSR825x uses the 3-byte SWire address; `-u` is for TLSR826x only.

## Safe voltage levels

| Node | Range | Note |
|---|---|---|
| Board supply | 2.2 .. 3.3 V | the firmware's own `voltage_detect()` acts at 2200 mV |
| SWS line | 3.3 V referenced | PA7 has a 1 MOhm pull-up in the SDK defaults |
| CHT8305 | 2.5 .. 5.0 V | below 2.5 V a measurement is not specified - a sweep below it is a measurement *of* that fact |

While the CPU is stopped by the programmer, the firmware's sensor gate is not
running; the sensor is on the same rail as the MCU, so a low supply during a
write is an electrical condition, not a firmware fault.

## Backup and recovery

Every step is a gate; none may be skipped or reordered (`docs/F08_PLAN.md`, R1-R4).

1. **Identify the part.** `TlsrPgm.py -p<PORT> -s i` reports chip ID, revision,
   flash JEDEC ID and size. **Do not trust the 512 KB assumption before this
   line.** The build assumes `TLSR_8258_512K`; a 1 MB part moves the MAC and NV
   addresses (`drv_nv.h`: MAC at `0xFF000` instead of `0x76000`) and a dump taken
   with the wrong size is worthless.
2. **Full dump, twice.**
   `TlsrPgm.py -p<PORT> -b1500000 -t100 -a200 -s rf 0 0x80000 dump_a.bin`
   (and `dump_b.bin`). Compare SHA-256; they must be identical. The published
   `bin/ts0201_tz3000_0x15_zed_last_version.bin` is the first 154,484 bytes of
   the application slot and must match the start of the dump.
3. **Extract the identity and calibration sector** `0x76000 .. 0x76FFF`
   separately and hash it. It holds the IEEE address and the factory
   calibration; it is never in a published artifact and cannot be regenerated.
4. **Keep the dumps off-repo.** They contain a unique IEEE address and factory
   trim values. Record only hashes and sizes in the validation log.
5. **Prove the restore before trusting it.** After the first authorised write,
   read back the written range and compare byte for byte, and re-run step 2.

Recovery is possible after a full erase because the SWire loader is in the
chip's ROM, not in flash. The only unrecoverable failures are damage to the PA7
pad, to the chip, or loss of the MAC/calibration sector without a backup.

## Flash map

512 KB part, `BOOT_LOADER_MODE = 0`; all addresses verified in
`tl_zigbee_sdk/proj/drivers/drv_nv.h` and `src/common/comm_cfg.h`:

| Range | Content | Note |
|---|---|---|
| `0x00000 .. 0x33FFF` | application slot A | `APP_IMAGE_ADDR = 0x0`; 208 KB limit before NV |
| `0x34000 .. 0x3FFFF` | NV modules (6 x 2 sectors x 4 KB) | Zigbee network state, reporting table, `NV_ITEM_APP_USER_CFG` |
| `0x40000 .. 0x73FFF` | application slot B, the OTA target | `FLASH_ADDR_OF_OTA_IMAGE = 0x40000` |
| `0x76000 .. 0x76FFF` | MAC / IEEE address block | `FLASH_ADDR_OF_MAC_ADDR_512K`; **backup required** |
| `0x77000 .. 0x77FFF` | factory calibration (`F_CFG`) | frequency offset, TP gain, VDD_F trim, RX DCOC |
| `0x79000` | factory-reset byte | any value other than `0xFF` erases NV at boot |
| `0x7A000 ..` | second NV area | `NV_BASE_ADDRESS2` |

- The running slot is selected by the `TLNK` start flag at offset `+8` of each
  slot (`mcuBootAddrGet()`, `zigbee/ota/ota.c:129-149`); an image is valid when
  the flag is `TLNK` and the trailing CRC32 matches.
- `FLASH_OTA_IMAGE_MAX_SIZE` is `0x34000` = 212,992 bytes. The F04.2 build is
  155,876 bytes, so both slots hold the current firmware with about 57 KB spare.
- The custom configuration (`read_interval`, offsets, On/Off limits, repeat) is
  written on every attribute write (`zcl_appCb.c:334` to `config_save()`), inside
  the NV area - not in `F_CFG`.

## Verified versus assumed

| Statement | Status |
|---|---|
| SWS is PA7 on this MCU and the firmware never touches it | **verified** (SDK `gpio_default.h`, board header) |
| A PA7 pad is reachable on the PCB | **assumed** - continuity test required |
| Flash is 512 KB | **assumed** - `CHIP_TYPE` says so; JEDEC ID required |
| Application starts at `0x0` | **verified** (`BOOT_LOADER_MODE = 0`, `APP_IMAGE_ADDR = 0x0`) |
| Writes at `0x0` are safe with the published dump | **assumed** - proven by the first restore gate |
| `TlsrComProg.py` can recover a blank chip | **no** - it needs a loader on the chip; SWire is the recovery path |
| The sensor is fed from the node PC5 measures | **assumed** - F03 open question 1 |
| The factory image's layout equals this build's | **assumed** - the Tuya factory firmware is a different stack; do not write a 512 KB Tuya dump over this map without checking it at `0x76000` |

## Open questions before the first flash

1. Is PA7 bonded to a pad, and is that pad protected from the board's own
   pull-up? (Continuity, then a scope on SWS with the board powered.)
2. Flash size from the JEDEC ID.
3. Which node PC5 measures, and whether it is the CHT8305 `VCC` node.
4. Does the factory dump contain a bootloader, and at which address? This build
   does not use one; a dump restore must reproduce whatever is there, not replace
   it.
5. Does the board survive a 2.5 V supply while the CPU is stopped? (Battery of
   the first sweep; not required for a write, which stays at 3.0 V.)
