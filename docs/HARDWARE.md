# Hardware - ZTU module, board 0x15, recovery (F08.0)

Preparation only. No device was opened, probed, powered, read, erased or flashed
by this project; nothing was staged or committed. Every statement is tagged with
its evidence class:

| Tag | Meaning |
|---|---|
| **[DS]** | Tuya *ZTU Module Datasheet*, developer.tuya.com, retrieved 2026-12-17 |
| **[M]** | maintainer measurement on the physical board, 2026-12-17 (continuity) |
| **[PH]** | maintainer-supplied PCB photograph |
| **[SRC]** | this repository's source code, reproducible |
| **[UP]** | upstream documentation (pvvx TLSRPGM, Zigbee2MQTT) |
| **[ASSUMED]** | not established - must be measured, never relied on |

## 1. Identity

| Item | Value | Evidence |
|---|---|---|
| Board | `0x15`, `BOARD_HXDZ_ZBWSD_V02` | [SRC] |
| Radio module | Tuya **ZTU**, P/N **2.01.03.00300**, onboard PCB antenna | [PH], [DS] |
| Module package | three rows of pads at **1.4 +/- 0.1 mm** pitch, 20.3 x 15.8 x 3.0 mm | [DS] |
| Module flash | **1 MiB** (datasheet: 1 MB flash, 64 KB RAM, 48 MHz, 1.8 .. 3.6 V) | [DS] |
| MCU | Telink TLSR8258 | [SRC], [DS] |
| Sensor | CHT8305, hardware I2C | [PH], [SRC] |
| Firmware | Slacky v1.0.10, built with `CHIP_TYPE = TLSR_8258_512K` | [SRC] |
| Programming header | **P2, six contacts, fully identified** (section 2) | [M] |

The module is documented with 18 numbered pins; its pad rows additionally expose
`NC` and the port names drawn in `docs/hardware/pinout.svg`. Pin *numbers* (the
datasheet) and pad *names* (the drawing) are two different labels on the same
package - keep them apart.

## 2. P2 pinout - identified

![Tuya ZTU module top view and P2 header](hardware/pinout.svg)

*Figure: `docs/hardware/pinout.svg`, board `0x15`, ZTU top view and the P2
header. Red = SWS/PA7 and VCC, orange = RESET.*

Verified by continuity on the unpowered board [M], and consistent with both the
datasheet and the firmware's own debug pin:

| P2 contact | Signal | TLSR8258 | Function | Note |
|---|---|---|---|---|
| **P2.1** | TX | **PB1** | UART out | matches `DEBUG_INFO_TX_PIN GPIO_PB1` [SRC] |
| **P2.2** | RX | **PB7** | UART in | firmware never reads it today |
| **P2.3** | RST | RESET | reset | active low, module pin 18 [DS] |
| **P2.4** | SWS | **PA7** | SWire programming | module pin 4 [DS], `AS_SWIRE` [SRC] |
| **P2.5** | GND | - | ground | |
| **P2.6** | VCC | - | supply | 1.8 .. 3.6 V [DS] |

This closes the last unknown of the programming chain:

```
IC pad PA7  ->  module pin 4 (SWS)  ->  P2.4  ->  programmer
   [SRC]            [DS]                [M]        [ASSUMED, untested]
```

Two independent cross-checks agree, which is why this is recorded as identified
and not as an assumption: the datasheet puts SWS on module pin 4, and P2.1
(TX/PB1) coincides with the pin the firmware itself configures for its debug
UART.

**What is still not proven:** that a programmer can *talk* to the target over
P2.4. Identification of a pad is not communication. That is R2.

## 3. How the pinout was established, and the pre-power check

The measurement was made on the unpowered board (cells removed), DMM in
resistance mode, probes on the module pads and on the P2 contacts, every reading
repeated with the probes reversed to separate copper from components. The result
is section 2. The original blank matrix is no longer needed; it is kept in the lab
record as the raw evidence behind the table.

Before the first powered connection, repeat four readings. This is the R1
sign-off, and it takes two minutes:

| # | Probe A | Probe B | Expected | Measured | Pass |
|---|---|---|---|---|---|
| 1 | P2.5 | BAT- | < 1 Ohm | | |
| 2 | P2.6 | module VCC pad (pin 14) | < 1 Ohm, or one diode drop | | |
| 3 | P2.4 | module SWS pad (pin 4) | < 1 Ohm | | |
| 4 | P2.3 | module RESET pad (pin 18) | < 1 Ohm | | |

Additional R1 items: no short between adjacent P2 contacts; P2 pitch measured
(it decides the fixture); harness photographed with the pin numbering marked.

## 4. Electrical rules

| Rule | Why |
|---|---|
| **Cells removed whenever an external supply is connected** [M] | two sources fight through the board; the pack would also be charged |
| One verified target supply, 3.0 .. 3.3 V, current limited | inside the 1.8 .. 3.6 V range [DS]; a mistake cannot deliver more |
| **Never connect P2.6 to the ESP32 devkit 3V3 or 5V pin** | the devkit rail cannot supply transmit peaks, and back-feeds the module |
| Common GND (P2.5) first, and it stays until every other line is removed | avoids a ground return through the ESD diodes |
| Series resistor 100 .. 330 Ohm in the SWS line | limits current if both ends drive |
| Never drive SWS high while the target may drive it low | SWire is bidirectional on one wire |
| 3.3 V logic only | the module tops out at 3.6 V [DS] |

## 5. Programmer options

| Option | Status | Comment |
|---|---|---|
| **BCTP** - ESP32-C6-DevKitC-1 + SWire bridge, built by the maintainer | **primary** | hardware, toolchain, DMM and printer already owned; cost so far 0.00 EUR |
| Commercial TLSRPGM module (TB-04-KIT/TB-03F, or EBYTE ET180-Z6907A) | fallback | a purchase; only if BCTP cannot reach the target, with authorisation |
| `tools/TlsrComProg.py` | not a recovery path | needs a loader already running on the chip (UART `FLOADER` protocol) |
| `tools/TlsrPgm.py` | the host tool, unchanged | speaks the *programmer* protocol; BCTP must implement it |

### 5.1 What BCTP must implement - verified from `tools/TlsrPgm.py`

`TlsrPgm.py` does not touch SWire itself. It sends binary commands to a
programmer board over UART and reads its replies:

- framing `<command:u8, function:u8, value:u16>` plus payload; replies 6-19 bytes
- `CMD_FUNCS` (0) with `CMDF_GET_VERSION`, `CMDF_SWIRE_CFG`, `CMDF_SWIRE_ACTIVATE`,
  `CMDF_UART_BAUD`, `CMDF_EXT_POWER`
- `CMD_FLASH_READ/WRITE/SECT_ERASE/ALL_ERASE/GET_JEDEC_ID/GET_STATUS` (1-6),
  `CMD_SWIRE_READ/WRITE` (7, 8), `CMD_FLASH_WRRD` (13)
- `GetVersion()` returns the programmer version, **target chip ID**, power state,
  `swdiv`, `swaddrlen` and the 6-byte activation buffer; the host prints
  `PGM: ChipID: ...` from it
- `SetPgmConfig(swdiv, swaddrlen, swbuf)` is what the makefile's
  `-z11 -a 100 -s` path exercises

So BCTP is a **programmer-side** implementation: a UART command interpreter plus
a SWire master. The host tool stays unchanged, and the list above is all BCTP
must satisfy on the host side.

### 5.2 Conceptual BCTP wiring

| P2 | Signal | Direction | ESP32-C6 | Protection / note |
|---|---|---|---|---|
| P2.1 | TX (PB1) | target -> host | UART RX (any GPIO) | optional; debug text only |
| P2.2 | RX (PB7) | host -> target | UART TX (any GPIO) | firmware never reads it today |
| P2.3 | RST | host -> target | GPIO, open-drain or series 100 Ohm | reset / activation |
| P2.4 | SWS (PA7) | **bidirectional** | GPIO, open-drain + series 100 .. 330 Ohm | the only timing-critical line |
| P2.5 | GND | - | GND | connect first |
| P2.6 | VCC | - | **not connected** | external supply only: cells removed, verified |

UART is **optional** and not part of the recovery path; SWire alone can read and
write the whole flash. GPIO numbers, level shifting and the exact protection
network remain to be defined in the BCTP repository.

### 5.3 Conceptual evaluation

| Aspect | Assessment |
|---|---|
| Protocol compatibility | achievable: implement the `CMD_FUNCS` / `CMD_FLASH_*` / `CMD_SWIRE_*` subset used by `i`, `rf`, `we`, `ea`. The host never needs to know BCTP exists. [SRC] |
| Bit rate and timing | SWire runs at **0.96 Mbit/s** (the host prints `SWire bit rate: 0.9600 Mbits/s`), about 1.04 us per bit. On a 160 MHz C6 that is ~166 cycles per bit: feasible with a tight loop, better with the RMT peripheral generating and capturing edges, worst case a GPIO ISR. Follow the pvvx `TelinkSWire` reference rather than re-deriving the framing. [UP] |
| Bidirectionality | one wire, open-drain with a target-side pull-up. Every bit may switch direction: keep the pin an input while driving low, and release before sampling. This is the main correctness risk, not the speed. [UP] |
| Contention | software must never push-pull high. A push-pull high while the target answers is a short through two drivers; the series resistor is the second line of defence. |
| Back-powering | if the target is unpowered, a high on SWS feeds its rail through the ESD diode. Sequence: GND, SWire released or low, target power, then talk. |
| Reset and power sequencing | RST is available (P2.3), so both a hard reset (`-t`) and the activation window (`-a`, `CMDF_SWIRE_ACTIVATE`) can be used. Which combination the board needs is **[ASSUMED]** until R2. |
| Read-only first | `TlsrPgm.py -p<PORT> -s i` prints chip ID, revision and **JEDEC ID/size**; `rf` reads. Both are read-only and are the R2 evidence. |
| Mechanical contact | P2 pitch is unmeasured. Dupont male pins are 0.64 x 0.64 mm at **2.54 mm** pitch and cannot contact two adjacent P2 pads if the pitch is ~1.4 mm. They are fine as single-probe DMM extensions, not as a six-line connector. |
| Fixture | printed clamp, soldered 0.1 mm enamel-wire pigtail, or pogo pins. The pigtail costs nothing and is electrically best; pogo pins buy repeatability if P2 must stay untouched. Choose after measuring. |
| Scope | TLSR8656 and SONOFF are out of scope; BCTP lives in its own repository. F08 only consumes it. |

**Verdict.** The pinout was the blocking unknown; it is now resolved and the
programmer work is unblocked. The first milestone is cheap and safe: power the
target from its own source, run `i`, read the chip and JEDEC IDs. The two real
risks that remain are per-bit direction handling in the SWire master and
mechanical contact on P2.

**UART as an instrument.** With P2.1/P2.2 broken out, a `UART_PRINTF_MODE=ON`
build can stream raw ADC values, sensor error codes and reporting events for
G1/G2/G4/G5 without adding a single Zigbee attribute - which is also why F07's
diagnostic counters stay unnecessary. Two caveats: the current firmware only ever
*drives* TX (RX is unused), and printing costs time and energy, so **G6 energy is
measured on the release build**, never on the UART build.

## 6. Flash layout - both capacities, from the SDK

The SDK supports a 512 KiB and a 1 MiB map [SRC]. Which one is live depends on
**two different things**:

- **compile time** `CHIP_TYPE` selects `FLASH_CAP_SIZE_1M`, which fixes
  `NV_BASE_ADDRESS` and the OTA size limit;
- **run time** `internalFlashSizeCheck()` (`proj/drivers/drv_hw.c:92-126`) reads
  the JEDEC MID and moves the **MAC and factory-calibration** addresses.

| Region | 512 KiB layout | 1 MiB layout | Source |
|---|---|---|---|
| Application slot A | `0x00000 .. 0x33FFF` | `0x00000 .. 0x3FFFF` | [SRC] |
| NV modules 0-5 | `0x34000 .. 0x3FFFF` | `0x80000 .. 0x8BFFF` | [SRC] |
| Application slot B (OTA target) | `0x40000 .. 0x73FFF` | `0x40000 .. 0x7FFFF` | [SRC] |
| OTA image size limit | `0x34000` (208 KB) | `0x40000` (256 KB) | [SRC] |
| NV module APP | `0x7A000 .. 0x7BFFF` | `0x8C000 .. 0x8DFFF` | [SRC] |
| NV module KEYPAIR | `0x7C000 .. 0x7FFFF` | `0x8E000 .. 0x95FFF` | [SRC] |
| Pre-install code (16 B) | `0x78000` | `0xFD000` | [SRC] |
| Factory-reset byte | `0x79000` | `0xFC000` | [SRC] |
| **MAC / IEEE address block** | **`0x76000`** | **`0xFF000`** | [SRC] |
| **Factory calibration (`F_CFG`)** | **`0x77000`** | **`0xFE000`** | [SRC] |
| `F_CFG` offsets | +`0x00` frequency, +`0x42` TP gain, +`0x80` 32 kHz, **+`0xC0` ADC**, +`0x100` 24 MHz, +`0x140` T-sensor, +`0x1C0` VDD_F, +`0x280` RX DCOC | same offsets from `0xFE000`, e.g. **ADC at `0xFE0C0`** | [SRC] |

Verified for the 512 KiB layout: `0x76000` (MAC), `0x77000` (`F_CFG`) and the
**ADC calibration at `0x770C0`** follow from `drv_nv.h` and
`FACTORY_CFG_BASE_ADD`.

Three consequences:

1. **The MAC and calibration addresses are runtime-selected; the NV base is
   not.** A 512 KiB build on a 1 MiB part keeps NV at `0x34000` but reads the
   MAC at `0xFF000` and the trim at `0xFE000`. A dump taken as "512 KiB" would
   **miss the identity and calibration of this module**. R1's JEDEC ID decides
   the dump size.
2. **Do not "fix" the capacity by switching `CHIP_TYPE` to `TLSR_8258_1M`.**
   `internalFlashSizeCheck()` calls `while(1)` when the compiled default assumes
   more flash than the part reports (`drv_hw.c:102-109`). A 1 MiB build would hang
   on a 512 KiB board; the current 512 KiB build works on both.
3. **Either slot may hold the running image.** After an OTA the node runs from
   `0x40000`. The published `bin/` file is not required to sit at `0x00000`:
   dump both slots and identify each by its `TLNK` flag and version.

## 7. Backup and recovery

Gates R1-R4 in `docs/F08_PLAN.md` execute this; nothing below is optional.

1. **R1 - identify, do not touch.** The pinout is done (section 2); repeat the
   four checks of section 3, measure the pitch, and confirm no adjacent short.
2. **R2 - two independent dumps.** Read the whole part twice, from two separate
   sessions, at the **JEDEC-confirmed** size (512 KiB or 1 MiB), compare SHA-256.
   Archive the identity sector and the calibration sector separately, with their
   own hashes.
3. **R3 - first authorised write.** Restore the dump to the same addresses and
   read it back; byte-identical over the written range, or stop.
4. **R4 - functional recovery.** Show the node boots, joins and reports from the
   restored image. Until this passes, **no claim is made that SWire recovery
   works** - the ROM loader is the vendor's architecture, but this board's access
   is unproven.

**Confidentiality.** A complete dump contains the Zigbee network key, the IEEE
address and factory trim. Treat every dump as confidential: keep it out of the
repository, issues and chat, and out of the release artifacts. Store hashes, not
dumps. A "rollback image" built from a dump is equally confidential.

**Preservation.** Keep one original Tuya-firmware device (D2) and one Slacky
v1.0.10 device (D1) untouched, and use a third device (D3) for experimental
firmware. The LADDA observation device stays on v1.0.10
(`docs/BATTERY_ESTIMATION.md` section 9.3).

## 8. Verified versus assumed

| Statement | Class |
|---|---|
| Module pin 4 is SWS, 13 GND, 14 VCC, 15 TX, 16 RX, 18 RESET | [DS] |
| Module flash is 1 MiB, supply 1.8 .. 3.6 V, pads at 1.4 mm pitch | [DS] |
| IC SWS is PA7 and the application never reconfigures it | [SRC] |
| P2.1 TX/PB1, P2.2 RX/PB7, P2.3 RST, P2.4 SWS/PA7, P2.5 GND, P2.6 VCC | [M] |
| P2.1 = PB1 agrees with the firmware's own `DEBUG_INFO_TX_PIN` | [SRC] cross-check |
| P2 pitch and whether Dupont pins can bridge it | **[ASSUMED]** - measure |
| The MAC sector of this module holds a valid IEEE address | **[ASSUMED]** - read at R2 |
| A programmer can communicate over P2.4 | **[ASSUMED]** - R2 |
| SWire recovery works on this board | **[ASSUMED]** - R4 |
| BCTP reaches the target first try | **[ASSUMED]** - milestone `i`, not `we` |

## 9. Open questions

1. P2 pitch, measured (decides fixture vs pigtail vs Dupont).
2. Actual flash size and JEDEC ID of this module (datasheet 1 MiB; build assumes
   512 KiB).
3. Which node PC5 measures, and whether it is the CHT8305 `VCC` node.
4. Whether the MAC block is populated (section 8).
5. What reset/activation sequence the board needs before it answers on SWire.

Answers to 1 and 2 are prerequisites for R3; 3 belongs to G1; 4 to R2; 5 to R2.
