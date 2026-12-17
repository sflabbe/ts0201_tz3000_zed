# F08 execution plan - hardware validation and OTA

Preparation only. Nothing here has been executed: no device was opened, probed,
powered, read or written; no image was built or served; nothing was staged,
committed or pushed. Firmware, tests, SDK, configuration, converters and version
fields are untouched.

Companions: `docs/HARDWARE.md` (module pinout, P2 procedure, BCTP evaluation,
flash map), `docs/OTA.md` (image format, version gating, rollback),
`docs/VALIDATION.md` (measurements, recorded observation, `BLOCKED` mapping).

## Roles and preserved devices

| ID | Device | Firmware | Rule |
|---|---|---|---|
| **D1** | the LADDA observation node | Slacky **v1.0.10** | **never flashed** during F08; it carries the NiMH discharge history (`docs/BATTERY_ESTIMATION.md` 9.3) |
| **D2** | original Tuya reference | factory firmware | **preserved unconverted**; the comparison point for every "what did the factory do" question |
| **D3** | experimental unit | any candidate | the **only** device that may be flashed, erased or rolled back |

If fewer than three devices exist, stop and escalate: D1 and D2 cannot both be
preserved by demoting one of them. A fourth device is not required.

## Current status

| Item | State |
|---|---|
| Board identified (`0x15`, HXDZ ZBWSD V02) | done |
| Module identified (Tuya ZTU, P/N 2.01.03.00300, 1 MiB) | done |
| **P2 pinout** (TX, RX, RST, SWS, GND, VCC) | **done, continuity, 2026-12-17** |
| Evidence filed (`docs/hardware/pinout.svg`, continuity record) | done |
| ESP32-C6-DevKitC-1 and Dupont leads | available |
| Programming fixture | pending (after the pitch measurement) |
| SWire implementation (BCTP, separate repository) | pending |
| Chip ID and JEDEC ID read | pending (R2) |
| Full backup and recovery proven | pending (R2-R4) |
| Cost to date | **0.00 EUR** |

## Rules

1. **No physical claim from a host test.** The 245-case suite and the 24 h profile
   are host artefacts; they validate logic, not hardware.
2. **Recovery before experiment.** R1 and R2 must pass before R3; R3 before R4;
   R4 before any experimental firmware.
3. **No purchase before a measurement justifies it.** The programmer, toolchain,
   DMM and printer are owned. Pogo pins or a commercial TLSRPGM module are bought
   only if R1 shows Dupont pins cannot do the job.

## Required equipment

| # | Item | Specification | Status / use |
|---|---|---|---|
| E1 | Programmer | **BCTP**: ESP32-C6-DevKitC-1 + ESP-IDF + Dupont leads (owned) | primary, R1-R4 and all writes |
| E1b | Fallback programmer | commercial TLSRPGM module (TB-04-KIT / TB-03F, or EBYTE ET180-Z6907A) | purchase, only with authorisation |
| E2 | USB cable + host | Python 3 with `pyserial`, this repository | `tools/TlsrPgm.py` |
| E3 | DMM | resistance mode, 4.5 digits preferred; fine probes | R1 continuity, G1 |
| E4 | Bench power supply | 0-5 V, 1 mV setting, <= 100 mA, current limit | G1, G2, G4 |
| E5 | Current analyser | Nordic PPK2, Otii Arc, or INA219 + logger; 10 Ohm shunt + scope as fallback | G6, G9 |
| E6 | Reference thermometer / hygrometer | +/- 0.1 degC, 0.01 degC resolution, logging | G2, G5, G7, G8 |
| E7 | Thermal step source | insulated box + hot/cold pack, or Peltier | G8 |
| E8 | Coordinator | Zigbee2MQTT with logging + MQTT recorder | G3, G5, G7, G10, G11 |
| E9 | Sniffer (optional) | nRF52840-based, for airtime and retries | G5, G6 |
| E10 | Cells | 2x AAA NiMH 700 mAh (IKEA LADDA), charger, holder with per-cell taps | G9, G10 |
| E11 | Fixture materials | 3D printer (owned), 0.1 mm enamel wire; pogo pins **optional**, only if justified | P2 contact |
| E12 | Pitch measurement | calipers, or a ruler photographed beside P2 and measured by pixel ratio | R1 |
| E13 | Thermal chamber (optional) | 0-40 degC | temperature rows of G7 and G8 |

E3, E11 and E12 decide whether the first electrical contact is a probe, a
soldered pigtail or a printed fixture. Measure before choosing.

## Recovery prerequisites

| Gate | Action | Acceptance | Evidence |
|---|---|---|---|
| **R1** | **Physical verification, unpowered.** Pinout is already identified (`docs/HARDWARE.md` section 2, evidence `docs/hardware/pinout.svg`). Remaining: repeat the four continuity checks of section 3, measure the P2 pitch, check adjacent contacts for shorts, review electrical compatibility (supply, levels, series resistor, common GND) | the four checks pass (P2.5 to BAT-, P2.6 to module pin 14, P2.4 to pin 4, P2.3 to pin 18); pitch recorded; no adjacent short; harness photographed | four-check table, pitch, photograph |
| **R2** | **Read-only communication and two independent backups.** Power D3 from one source at 3.3 V, run `i`, then `rf` twice at the **JEDEC-confirmed** size | chip ID and JEDEC logged; two dumps from separate sessions with **identical SHA-256**; identity sector (`0x76000` or `0xFF000`) and calibration sector (`0x77000` or `0xFE000`) extracted and hashed separately | `i` log, both dumps, both hashes, sector hashes, archive inventory |
| **R3** | **First authorised write**, restore the dump, read back | readback byte-identical over the written range; node boots the restored image | write log, readback comparison |
| **R4** | **Functional recovery**: erase and reflash D3 from the archive only, then let it join and report | node joins, reports temperature and humidity, survives a power cycle; recovery time recorded | coordinator log, serial log, timing |

R1 and R2 are the gates that prove the *plan*, not the device. The pinout part of
R1 is complete; its electrical part is not. Until R4 passes, no claim is made
that SWire recovery works on this hardware.

**Confidentiality.** Dumps carry the Zigbee network key, the IEEE address and the
factory trim. They stay out of the repository, the issue tracker and the release
artifacts; only hashes are recorded. `docs/HARDWARE.md` section 7.

## Test sequence

Order is deliberate. **M** = mandatory release gate, **O** = optional
characterisation. R1-R4 precede everything.

| Gate | Class | Purpose | Procedure (short) | Duration |
|---|---|---|---|---|
| R1-R4 | **M** | recovery proven on D3 | see above | 1-2 h |
| **G1** | **M** | supply topology and ADC accuracy | 3.0 V from E4; DMM at the cells and at the sensor `VCC`; 30 samples per step at 3000/2800/2600/2500/2400/2300/2200 mV; `DEBUG_BATTERY_EN` build logs `voltage_raw` over **P2.1 UART** | 2 h |
| **G2** | **M** | CHT8305 sweep, ungated then gated | v1.0.10 first: 3000 -> 2200 mV in 100 mV steps, fine steps around the first deviation, reference sensor alongside; then the gated build: trip point, `0x8000`/`0xFFFF`, recovery without reset | 1 day |
| **G3** | **M** | invalid values in the consumers | force invalidation through the supply gate; record the MQTT payload, the HA entity state and Equinox, then recovery | 1 h |
| **G4** | **M** | physical I2C failure and recovery | with the sensor powered separately or its SDA pulled low (whichever R1 shows is reachable), fail 1/2/3/10 acquisitions; observe the failure count, invalidation, re-init and recovery on the **P2.1 UART** log | 2 h |
| **G5** | **M** | reporting timing, persistence, **coordinator outage** | 24 h log at the deployed configuration; spacing within `[min, max + 1 s]`, none below `min`; unchanged value once per `maxInterval`; power-cycle after reconfiguration; pull the coordinator and verify delivery after rejoin | 2 days |
| **G5b** | O | **local SDK submission failure** | not reproducible by a coordinator outage. Needs an instrumented build (`af_dataSend()` forced to fail) or stays a host-only result - do not claim it from G5 | - |
| **G6** | **M** | wake-ups and energy | current trace >= 1 h constant input, then a step series; count radio events; compare with 288 reports per attribute per day and the 10,823 modelled sample-plus-timer events. **Release build only** - a UART build costs time and energy | 3 h |
| **G7** | **M** | reportable change 0.05 / 0.10 / 0.15 / 0.20 degC | one stable-ambient run per threshold (>= 6 h, 24 h for the chosen one); count change-driven reports; apply the threshold rule | 3-5 days |
| **G8** | O | thermal response and acquisition latency | step from 20 to 30 degC; t63/t90 against the reference; delay from step to first report | 2 h |
| **G9** | **M** | NiMH usable runtime | one full discharge on the **deployed configuration**, `voltage` and validity logged until the gate trips or the pack ends; elapsed time is **recorded, never predicted** | open-ended |
| **G10** | **M** | percentage telemetry migration | v1.0.10 versus F06.1 at three states of charge; verify the single step (-9.5 points at 2899 mV) and the anchors | 3 h |
| **G11** | **M** | OTA round-trip and rollback | native `0x6565`/`0x0215` image with a version **above** the installed one; install, verify; roll back by the OTA path and by R1 on D3 | 1 day |
| **G12** | **M** | packaging and reproducibility | baseline check on the pristine v1.0.10 tree, **separately** from candidate reproducibility (see below) | 2 h |

Practical priority: **R1, R2, G1, G2, G11** first - they decide whether the
thresholds mean anything and whether the node can be recovered. G5 and G6 can run
unattended alongside G9. G7 must precede a release **only** if a threshold change
is wanted; the deployed 10/300/5 configuration stays in force until then.

## Acceptance criteria

| Gate | Criterion |
|---|---|
| R1 | pinout resolved or explicitly marked unknown; numbering self-check passes; pitch recorded; no adjacent-contact short; levels compatible (3.3 V, common GND, series resistor) |
| R2 | `i` returns the chip and JEDEC IDs; two dumps with identical SHA-256 at the JEDEC size; identity and calibration sectors archived separately |
| R3 | readback identical; restored image boots |
| R4 | D3 erased, restored from the archive, joins and reports; recovery time recorded |
| G1 | sensor `VCC` proven or disproven to be the node PC5 measures; ADC error bound stated per voltage step; the 100 mV margin holds at 2600/2400/2200 mV - or is recorded as insufficient |
| G2 | deviation and first I2C NAK per step on the ungated build; trip, invalidation and recovery on the gated build; the 2600/2700 mV values confirmed or replaced with evidence |
| G3 | what Zigbee2MQTT, Home Assistant and Equinox show for `0x8000`/`0xFFFF`, including recovery; no firmware expectation changes |
| G4 | the failure path is observed physically: failures counted, invalidation after the limit, re-init, recovery; F02 cannot close without this |
| G5 | >= 95 % of consecutive reports within `[min, max + 1 s]`; none below `min`; unchanged values repeat on the maximum interval; configuration survives a power cycle; a change held during a **coordinator outage** is delivered after rejoin |
| G5b | not claimed unless an instrumented build is authorised; otherwise the host suite remains the only evidence for the local submission path |
| G6 | measured current per day and measured radio events, against the modelled 576 commands per day; runtime estimate carries an explicit uncertainty |
| G7 | lowest threshold whose normalised 24 h report rate at constant ambient does not exceed the periodic rate (288 per attribute per day at `maxInterval` 300 s), while a real 0.5 degC step is still reported within one `minInterval` |
| G8 | t63/t90 recorded; acquisition latency reported against the `minInterval` floor, no claim below it |
| G9 | measured runtime from a full pack to the gate and from the gate to the 2200 mV protection, hysteresis included; **no duration is asserted in advance** and no earlier estimate is retained |
| G10 | percentage differs from v1.0.10 by the predicted amount at all three states of charge; exactly one step in the history; no repeat after a reboot |
| G11 | OTA install completes and the image runs; rollback returns to a working v1.0.10; network key preserved or the re-pair documented |
| G12 | **baseline**: the pristine v1.0.10 tree reproduces the published `bin/` hashes with the pinned toolchain. **Candidate**: two clean builds of this tree are identical to each other and to the candidate's own archived artifacts. The published v1.0.10 hashes are *expected to differ* and are **not** the candidate's criterion |

## Evidence required at each gate

| Gate | Keep |
|---|---|
| R1 | completed four-check table, measured pitch, photograph of the probe placement, short-circuit check, `docs/hardware/pinout.svg` |
| R2 | `i` log, both dumps and hashes, identity and calibration sector hashes, archive inventory |
| R3-R4 | write and readback logs, coordinator log, recovery timing, archive-only restore transcript |
| G1 | per-step table: DMM cells, DMM sensor `VCC`, `voltage_raw`, published `voltage`, 30-sample min/max/spread |
| G2 | the "Record per step" table of `docs/VALIDATION.md`, one per firmware, plus setup photographs |
| G3 | MQTT payloads, HA entity history, Equinox capture, timestamps |
| G4 | fault method, acquisition counters from the debug log, recovery times |
| G5 | raw coordinator log (24 h), reconfiguration and outage logs, explicitly labelled as outage evidence |
| G6 | current traces, event counts, derivation from trace to daily energy |
| G7 | one log per threshold, ambient stability record, report counts |
| G8 | reference and node curves, t63/t90, report delay |
| G9 | discharge log (voltage, validity, percentage), cell voltages, ambient |
| G10 | three-point comparison per firmware, HA history excerpt |
| G11 | OTA server and device logs, image hashes and versions, rollback transcript |
| G12 | baseline build log and hashes, two candidate build logs and hashes, release notes |

Dumps and the identity/calibration sectors never enter the repository. Everything
else belongs in the lab record.

## Activities that require explicit maintainer authorisation

| # | Activity | Why it is gated |
|---|---|---|
| A1 | Probing the unpowered board (R1) | first physical contact; probe slip can damage the module |
| A2 | First **powered** read-only connection: `i`, `rf` (R2) | power sequencing and SWire contention are the two risks |
| A3 | First **write or erase** (R3) | irreversible without the R2 backup |
| A4 | Bench supply, fault injection, desoldering (G1, G2, G4) | risk to the board |
| A5 | Changing the **deployed coordinator configuration** (G5, G7) | shared system and history; the deployed 10/300/5 profile stays until G7 concludes |
| A6 | Building and packaging an OTA image with a **raised version** (G11) | a firmware version change, outside F08.0 |
| A7 | Serving a **local OTA image** (G11) | shared system; `docs/OTA.md` version rules apply |
| A8 | Flashing **D1** (the LADDA node) | refused: it is the NiMH reference |
| A9 | Publishing, tagging, pushing | out of scope for F08 |
| A10 | **Purchase** of pogo pins or a commercial programmer | only after R1 shows Dupont pins or probes cannot do the job |

**A1 is closed**: the maintainer performed the continuity measurement on the
unpowered board and the pinout is filed as `docs/hardware/pinout.svg`. A2 is the
next gate and the first one that applies power.

## Stop conditions

- P2 contacts bridge, or the pitch cannot be measured: **stop**, no power applied.
- R1 numbering self-check fails: **stop**, the pin-1 corner is wrong.
- The JEDEC size is neither 512 KiB nor 1 MiB: **stop**, the map in
  `docs/HARDWARE.md` does not apply.
- R2 hashes differ: **stop**, no writes.
- R3 readback differs: **stop**, re-dump before anything else.
- BCTP cannot complete `i` after the SWire timing work: escalate; the commercial
  fallback is A10, not a workaround with a higher voltage.
- G1 shows the ADC error exceeds the margin near 2600 mV: **do not** lower the
  gate; record the finding and escalate the threshold decision.
- G9 ends before the gate trips: record it as a finding, not a defect.
