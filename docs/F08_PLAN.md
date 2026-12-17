# F08 execution plan - hardware validation and OTA

Preparation for F08. Nothing in this plan has been executed: no device was
opened, no flash was read or written, no image was built for a device, nothing
was flashed, staged, committed or pushed. Firmware, tests, converters and
configuration are untouched.

Companion documents: `docs/HARDWARE.md` (pins, programmer, flash map, recovery),
`docs/OTA.md` (image format, version gating, rollback), `docs/VALIDATION.md` (the
measurements themselves, the recorded observation, the `BLOCKED` mapping).

Two rules govern everything below:

1. **No physical claim from a host test.** The 245-case suite and the 24 h profile
   are host artefacts; they validate logic, not hardware.
2. **Recovery before experiment.** Not one byte is written to the device until R1
   to R4 pass. If any of them fails, the plan stops.

## Required equipment

| # | Item | Specification | Used for |
|---|---|---|---|
| E1 | SWire programmer | TB-04-KIT / TB-03F module, or EBYTE ET180-Z6907A, **3.3 V logic** | R1-R4, all writes |
| E2 | USB-UART adapter | CH340 or PL2303, 3.3 V levels | feeds E1 |
| E3 | Host PC | Python 3 with `pyserial`, this repository | `tools/TlsrPgm.py` |
| E4 | Bench power supply | 0-5 V, 1 mV setting, <= 100 mA, current limit, 4-wire sense | G1, G2, G4 |
| E5 | DMM x2 | 4.5 digits or better | one at the cells, one at the sensor `VCC` |
| E6 | Current analyser | Nordic PPK2, Otii Arc, or INA219 + logger; 10 Ohm shunt + scope as fallback | G6, G9 |
| E7 | Reference thermometer / hygrometer | +/- 0.1 degC, 0.01 degC resolution, logging | G2, G5, G7, G8 |
| E8 | Thermal step source | insulated box with hot/cold pack, or Peltier cell | G8 |
| E9 | Coordinator | Zigbee2MQTT with logging + MQTT recorder, spare radio | G3, G5, G7, G10, G11 |
| E10 | Sniffer (optional) | nRF52840-based, for airtime and retries | G5, G6 |
| E11 | Cells | 2x AAA NiMH 700 mAh (IKEA LADDA), charger, holder with per-cell taps | G9, G10 |
| E12 | Assembly tools | soldering iron, 0.2 mm wire, flux, kapton, magnifier | wiring the SWS pigtail |
| E13 | Thermal chamber (optional) | 0-40 degC | the temperature dependence rows of G7 and G8 |

E1-E3 and E12 are needed before anything else. E6 and E10 are the only items that
can turn a "modelled" energy statement into a measurement; without them, G6 stays
open and no runtime claim may be made.

## Recovery prerequisites

| Gate | Action | Acceptance | Evidence |
|---|---|---|---|
| **R1** | `TlsrPgm.py -p<PORT> -s i` | chip ID reads TLSR825x, revision logged, flash JEDEC and size logged. **Stop if the size is not the assumed 512 KB:** the map in `docs/HARDWARE.md` moves | console log with the JEDEC line |
| **R2** | full dump twice, `rf 0 0x80000` (or the size from R1) | two files, SHA-256 identical, application region matches the start of `bin/ts0201_tz3000_0x15_zed_last_version.bin` up to 154,484 bytes | both files + hashes in the log; the sector `0x76000-0x76FFF` extracted and hashed separately |
| **R3** | first authorised write: the dump back at `0x0` (`we 0`) | readback byte-identical to the dump over the written range | write log + readback hash |
| **R4** | archive | dumps and hashes stored off-repo, restore procedure re-run once from the archive only | archive inventory, no device data in the repository |

R2 and R3 together are the only proof that the recovery path works **before** it
is needed. Do not merge them into one step, and do not proceed on a single dump.

## Test sequence

Order is deliberate: each phase uses what the previous one proved. Gates marked
**M** are mandatory release gates; **O** is optional characterisation.

| Gate | Class | Purpose | Procedure (short) | Duration |
|---|---|---|---|---|
| R1-R4 | **M** | recovery proven | see above | 1 h |
| **G1** | **M** | supply topology and ADC accuracy | 3.0 V from E4; DMM at the cells and at the sensor `VCC`; 30 samples per step at 3000/2800/2600/2500/2400/2300/2200 mV; `DEBUG_BATTERY_EN` build logs `voltage_raw` | 2 h |
| **G2** | **M** | CHT8305 sweep, ungated then gated | v1.0.10 from `bin/` first: 3000 -> 2200 mV in 100 mV steps, fine steps around the first deviation, reference sensor alongside. Then the F03 build: trip point, `0x8000`/`0xFFFF`, recovery without reset | 1 day |
| **G3** | **M** | invalid values in the consumers | force invalidation through the supply gate; record the MQTT payload, the HA entity state and Equinox, then recovery | 1 h |
| **G4** | O | I2C failure and recovery | hold SDA low or remove sensor power for 1/2/3/10 acquisitions if the pads are reachable; otherwise note that G2 already exercises the invalidation path | 2 h |
| **G5** | **M** | reporting timing, persistence, failed submission | 24 h log, deployed 10/300/5 profile: spacing within `[min, max+1 s]`, no report below min; unchanged value repeats once per `maxInterval`; power-cycle after reconfiguration; pull the coordinator during a window | 2 days |
| **G6** | **M** | wake-ups and energy | current trace >= 1 h constant input, then a step series; count radio events; compare with 288 reports per attribute per day and the 10,823 modelled sample-plus-timer events | 3 h |
| **G7** | **M** | reportable change 0.05 / 0.10 / 0.15 / 0.20 degC | one stable-ambient run per threshold (>= 6 h each, 24 h for the chosen one); count change-driven reports; apply the acceptance rule below | 3-5 days |
| **G8** | O | thermal response and acquisition latency | step from 20 to 30 degC; t63 and t90 against the reference; delay from step to first report | 2 h |
| **G9** | **M** | NiMH usable runtime | one full discharge on the deployed build with `voltage` and validity transitions logged; combine with the G6 current model | 2-4 weeks |
| **G10** | **M** | percentage telemetry migration | v1.0.10 versus F06.1 at three states of charge; verify the single step (-9.5 points at 2899 mV) and the new anchors | 3 h |
| **G11** | **M** | OTA round-trip and rollback | native `0x6565`/`0x0215` image with a version **above** the installed one; install, verify the version and behaviour; then roll back by R2 and by R1 | 1 day |
| **G12** | **M** | release packaging | build with the pinned TC32 1.3, `--baseline` comparison, artifact hashes, release notes with the telemetry step | 2 h |

Practical priority if time is short: **R1-R4, G1, G2, G11** first - they decide
whether the gate thresholds mean anything and whether the node can be recovered.
G5 and G6 can run unattended in parallel with the discharge (G9). G7 and G8 can
follow a release **only** if the deployed threshold stays unchanged; if a
threshold change is wanted, G7 must precede the release.

## Acceptance criteria

| Gate | Criterion |
|---|---|
| R1 | chip and flash identified; no writes performed |
| R2 | two dumps, identical SHA-256; calibration sector extracted |
| R3 | readback identical to the dump; node boots the restored image |
| R4 | archive complete; restore reproducible from it |
| G1 | sensor `VCC` proven or disproven to be the node PC5 measures; ADC error bound stated in mV per voltage step, small enough at 2600/2400/2200 mV that the 100 mV margin still holds - or the margin is recorded as insufficient |
| G2 | deviation and first I2C NAK reported per step on the ungated build; on the gated build the trip, invalidation and recovery are observed at the documented levels; either the 2600/2700 mV values are confirmed or new values are proposed with the evidence |
| G3 | what the three consumers display for `0x8000` / `0xFFFF` is recorded, including recovery; no firmware expectation is changed by the outcome |
| G5 | >= 95 % of consecutive reports within `[min, max + 1 s]`; none below `min`; unchanged values repeat on the maximum interval; configuration survives a power cycle; a change held during a coordinator outage is delivered after rejoin |
| G6 | measured current per day in the constant case, and the measured radio-event count against the modelled 576 commands per day; a runtime estimate with an explicit uncertainty |
| G7 | see the threshold rule below |
| G9 | measured runtime from a full pack to the sensor gate, and from the gate to the 2200 mV protection, with the hysteresis loss included; the README's "2 years" is either supported within its uncertainty or withdrawn |
| G10 | percentage differs from v1.0.10 by the predicted amount at all three states of charge; exactly one step in the history; no repeated step after a reboot |
| G11 | OTA install completes; the installed image runs; rollback returns to a working v1.0.10; the network key is either preserved or the re-pair is documented |
| G12 | `./scripts/build.sh --baseline` passes; artifact hashes recorded; release notes list the telemetry step and the threshold decision |

**Threshold rule (G7).** Choose the lowest reportable change whose measured
report rate at constant ambient (normalised to 24 h) does not exceed the periodic
rate it accompanies - 288 reports per attribute per day at `maxInterval` 300 s -
while a real step of 0.5 degC is still reported within one `minInterval`. If
0.05 degC exceeds the rate, the deployed threshold is raised; if all four pass, it
stays at 0.05 degC.

## Evidence required at each gate

| Gate | Keep |
|---|---|
| R1-R4 | console logs, dump files and hashes, readback comparison, archive inventory |
| G1 | per-step table: DMM cells, DMM sensor `VCC`, `voltage_raw`, published `voltage`, 30-sample min/max/spread |
| G2 | per-step table from `docs/VALIDATION.md` "Record per step", one table per firmware, plus photographs of the setup |
| G3 | MQTT payload captures, HA entity history screenshots, Equinox capture, timestamps |
| G4 | fault-injection method, acquisition counters from the debug log, recovery times |
| G5 | raw coordinator log with timestamps, 24 h, plus the reconfiguration and outage logs |
| G6 | current trace files, event counts, the derivation from trace to daily energy |
| G7 | one log per threshold, ambient stability record, report counts |
| G8 | reference and node curves, t63/t90, report delay |
| G9 | discharge log (voltage, validity, percentage), cell voltages, ambient temperature |
| G10 | three-point comparison table per firmware, HA history excerpt |
| G11 | OTA server log, device log, image hashes and versions, rollback transcript |
| G12 | build log, `--baseline` result, artifact hashes, release notes |

Everything except the dump files and the calibration sector belongs in the lab
record; the dumps never enter the repository (they carry the IEEE address and
factory trim).

## Activities that require explicit maintainer authorisation

| # | Activity | Why it is gated |
|---|---|---|
| A1 | Connecting the programmer and **reading** flash (R1, R2) | physical access, and the first contact with the device |
| A2 | The first **write or erase** (R3) | irreversible without the R2 backup |
| A3 | Flashing an **experimental build** (G2 gated, G10) | changes the device under test |
| A4 | Powering from a bench supply, injecting I2C faults, desoldering (G1, G2, G4) | risk to the board |
| A5 | Changing the **deployed coordinator configuration** (intervals, thresholds) for G5/G7 | shared system, affects other devices and history |
| A6 | Building and packaging an OTA image with a **raised version** (G11) | a firmware version change, which F08.0 is not authorised to make |
| A7 | Serving a **local OTA image** to the coordinator (G11) | shared system, and `docs/OTA.md` rule 2 applies |
| A8 | Flashing the **production node that holds the NiMH history** | `docs/BATTERY_ESTIMATION.md` 9.3: use another board or start a new record |
| A9 | Publishing, tagging, pushing, or opening a pull request | out of scope for F08 entirely |

## Stop conditions

- R2 hashes differ, or the calibration sector cannot be read: **stop**, no writes.
- R3 readback differs: **stop**, re-dump and investigate before any further write.
- The board browns out during a write: **stop**, re-run R2 and R3 from scratch.
- G1 shows the ADC error exceeds the margin near 2600 mV: **do not** lower the
  gate to gain runtime; record the finding and escalate the threshold decision.
- G9 ends before the gate trips (pack dies at 2.2 V protection first): record it;
  it means the gate protects nothing on that pack, which is a finding, not a bug.
