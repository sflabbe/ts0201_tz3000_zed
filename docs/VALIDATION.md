# Hardware validation - consolidated plan (F02, F03, F04, F06; F08 pending)

**Status: one in-situ observation recorded, everything else pending.** The
thresholds in `src/include/app_sensor.h` (`SENSOR_UNDERVOLTAGE_MV` 2600 mV,
`SENSOR_RECOVERY_MV` 2700 mV) remain experimental: the supply topology is
unknown, the ADC error where the gate acts is unmeasured, and NiMH operation - a
project requirement (`AGENTS.md`) - is not demonstrated. The single observation
in Step 0 below bounds the ADC error at 2899 mV only, under the original
firmware; it says nothing about 2200-2600 mV and is not calibration. No result in
this repository may claim NiMH compatibility until the sweep has been run, and no
host test in `tests/` is physical evidence.

This file is the consolidated plan for F02, F03, F04 and F06. Execution order,
equipment, gates and authorisations are in `docs/F08_PLAN.md`; hardware and
programming facts are in `docs/HARDWARE.md`.

The radio module is a Tuya **ZTU** with **1 MiB** of flash (datasheet), while the
firmware is compiled for 512 KiB. That is safe - the MAC and calibration
addresses are found at run time - but it means the flash **dump size must come
from the JEDEC ID**, not from the build (`docs/HARDWARE.md` section 6). Every
gate below runs on **D3**, the experimental unit; **D1** (the LADDA node) and
**D2** (the factory reference) are preserved untouched.

The programming header **P2 is identified** (`docs/hardware/pinout.svg`): P2.1 TX
(PB1) and P2.2 RX (PB7) give a UART, so a `UART_PRINTF_MODE=ON` build can log raw
ADC values, sensor error codes and reporting events for G1, G2, G4 and G5 without
adding a single Zigbee attribute. That is the preferred evidence path where it
applies - and it is why F07's diagnostic counters remain unnecessary. Energy (G6)
is the exception: printing costs time and current, so it is measured on the
**release** build only.

## Open questions

| # | Question | Consequence |
|---|---|---|
| 1 | Which node does `drv_get_adc_data()` measure, and is it the CHT8305 `VCC` pin? | if not, the gate is measuring something else and the thresholds are meaningless |
| 2 | What is the ADC error against a reference meter? | sets the margin between the datasheet minimum and the trip point |
| 3 | At which supply voltage do temperature and humidity first deviate? | the only evidence that could move the trip point away from the datasheet minimum |
| 4 | At which supply voltage do I2C NAKs start? | distinguishes an electrical limit from a measurement limit |
| 5 | Does the node recover at 2700 mV, or does it need a power cycle? | validates or replaces the hysteresis |

## Step 0 - in situ, before the bench (no supply, no build)

Two measurements on the production Slacky node answer questions 2 and part of 3
for the real NiMH case at no cost. Do them first; they may change the sweep.

1. **ADC error bound, not a calibration.** Compare `voltage` in Zigbee2MQTT with
   a DMM at the cells (and at the CHT8305 `VCC` pad if reachable, which also
   answers question 1), at two or more states of charge. The comparison bounds
   the ADC error; it cannot calibrate it:
   - the attribute is `(uint8_t)(mv / 100)`, so it is truncated - `2800` means
     2800-2899 mV, up to 100 mV low by construction;
   - `batteryCb()` samples the ADC every `BATTERY_TIMER_INTERVAL`, which is two
     hours (5 s only in a `DEBUG_BATTERY_EN` build), so the value in Zigbee2MQTT
     can be hours older than the pack the DMM is on, and a NiMH pack drifts tens
     of mV in that time;
   - the reporting configuration delays the frame again (battery `minInterval`
     1 h, `maxInterval` 6 h), so the published value may already have been old
     when it was sampled.
   Record |Z2MQTT - DMM| as a bound of the form "error below X mV" and use it only
   for the direction that matters: an ADC that reads high moves the real trip
   point below the datasheet minimum, and the 100 mV margin absorbs that only
   while the bound stays below 100 mV.
2. **NiMH discharge curve, with hysteresis.** Keep the Home Assistant history of
   `voltage` for one full discharge of the cells actually used (2x IKEA LADDA
   700 mAh) and record how long the pack stays in each 100 mV band. The run time
   the gate removes is **not** the time below 2600 mV alone: once the gate has
   latched it reopens only at 2700 mV, so the 2600-2700 mV band is lost too unless
   the pack climbs back through it. Estimate the loss from the first crossing
   below 2600 mV until the pack is above 2700 mV again; for a monotonic discharge
   that is the whole tail below 2700 mV.

### The recorded observation (original firmware v1.0.10, board 0x15)

Two freshly charged IKEA LADDA AAA NiMH 700 mAh cells. Source:
`docs/BATTERY_ESTIMATION.md` section 2.

| Quantity | Value | Source | Note |
|---|---|---|---|
| Cell 1 | 1448 mV | DMM | |
| Cell 2 | 1451 mV | DMM | |
| Pack | **2899 mV** | DMM | both cells summed |
| `voltage` attribute | **2800** | Zigbee2MQTT | truncated to 100 mV: covers 2800-2899 mV |
| `percentage` attribute | **87 %** | Zigbee2MQTT | raw 174; v1.0.10 arithmetic `2200 + 4 x 174 = 2896 mV`, band 2896-2899 mV |
| Implied ADC error | 0 .. 3 mV high | derivation | only if both readings come from the same acquisition |
| DMM at sensor `VCC` | not recorded | - | question 1 stays open |

What this observation establishes, and what it does not:

- Both attributes come from one `batteryCb()` call and one `drv_get_adc_data()`
  sample, so they are consistent with each other: the percentage implies
  2896-2899 mV and the voltage attribute's truncation band contains it.
- Against the DMM the implied error is 0-3 mV at 2899 mV - inside the 100 mV
  margin, and only in the direction that matters.
- It is one sample, one temperature, one state of charge. `batteryCb()` samples
  every `BATTERY_TIMER_INTERVAL` (two hours) and battery reporting adds min 1 h /
  max 6 h, so the DMM reading may be hours newer than the sample: 0-3 mV is a
  *lower* bound on the true error, not a bound on it. It cannot move a threshold.
- Nothing near 2200-2600 mV is covered, and that is exactly where the gate acts.
- The `3100` first report used by an earlier revision of this table is **not
  evidence** and is removed. Its leading explanation is a retained coordinator
  value or a surface-charge reading straight off the charger, and the record
  cannot separate the two (`docs/BATTERY_ESTIMATION.md` section 2).
- The percentage is on the **original** scale. F06.1 reports 9.5 points lower for
  the same 2899 mV: a scale change, not a discharge.

One row is one comparison, and the implied error is a bound, not an offset to
subtract: the gate keeps its integer thresholds.

**Consequence for the 2600/2700 mV gate.** This observation neither confirms nor
refutes the trip point. It shows that a single sample at 2899 mV is not obviously
wrong, which is necessary but not sufficient: the gate decides near 2400-2600 mV,
and the 100 mV margin can only absorb an error that has been measured there. The
sweep below remains the only measurement that can move these numbers.

## Two firmwares, two questions

The gate hides exactly what question 3 is about, so characterisation and
protection validation use different images.

| Question | Firmware | Why |
|---|---|---|
| Sensor characterisation: questions 3 and 4, and the deviation part of every sweep row | **ungated** - the published v1.0.10 from `bin/`, or the F02 tree, i.e. before the F03 gate | the sensor's own limit has to be observed directly; the F03 build publishes `0x8000` / `0xFFFF` precisely where the answer is |
| Protection validation: questions 1, 2 and 5, and every gate transition | **F03 build** (this tree) | only it has the gate: it shows where the gate trips, that it invalidates at once, and that it reopens at the recovery level |

Never report a deviation measured on the F03 build as a sensor property: below the
trip point the F03 build publishes the invalid values by design, which is the
expected behaviour and not a measurement result. Conversely, the gate cannot be
validated on an ungated build at all.

A third image exists and is not used for either sweep: the **factory Tuya
firmware on D2**. It is the reference for "what did the device do before
conversion" and is never flashed.

## Setup

- Stable adjustable supply in place of the cells, current limit set well above
  the node's peak (radio transmit), voltage verified with a DMM **at the sensor
  supply pin**, not at the supply terminals.
- Independent temperature/humidity reference next to the sensor, both in still
  air; log the reference, not a second node of the same batch.
- A measurement build: `UART_PRINTF_MODE=ON` with `DEBUG_BATTERY_EN` and
  `DEBUG_SENSOR_EN` on a bench board, or read the battery voltage attribute and
  the two measurement attributes over Zigbee. Record the raw ADC value, not only
  the published attribute - the attribute is truncated to 100 mV. Build it
  twice, as above: ungated for the sensor characterisation, with the gate for
  the protection validation.
- Leave the MCU protection enabled. Expect a reboot loop at and below 2200 mV:
  `voltage_detect()` acts on `BATTERY_SAFETY_THRESHOLD`. That is the preserved
  behaviour, not a failure of the F03 gate.

## Procedure

Steps 1 to 3 run on the **ungated** build and characterise the sensor; step 4
runs on the **F03 build** and validates the protection. Do not mix them.

1. Start at 3000 mV, let the node settle, take at least 10 acquisitions, and
   record the reference, the published values and the ADC reading.
2. Step down 100 mV: 2900, 2800, 2700, 2600, 2500, 2400, 2300, 2200 mV,
   repeating the recording at each step. Do not skip a step because a previous
   one looked fine.
3. Around the first step that shows a deviation (or a first I2C NAK), repeat in
   steps of 20-50 mV, both downwards and upwards, to separate the degradation
   threshold from hysteresis in the sensor itself.
4. At least once, drop from 3000 to 2400 mV in one step to check the invalidation
   path, then return to 2800 mV and confirm the sensor recovers without a reset.
5. Repeat the whole sweep on a second board, and once with a real NiMH pack
   through a discharge cycle, before any NiMH claim is made.

## Record per step

| Field | Unit |
|---|---|
| Supply at the sensor pin (DMM) | mV |
| `drv_get_adc_data()` / battery voltage attribute | mV |
| Temperature, reference | 0.01 C |
| Temperature, node | 0.01 C |
| Relative humidity, reference | 0.01 % |
| Relative humidity, node | 0.01 % |
| I2C NAK / failed acquisitions | count |
| Measurement valid (`0x8000` / `0xFFFF` published) | yes/no |
| Gate state and recovery behaviour | text |

## Decision

- Use the Step 0 comparison and the sweep as **bounds**, never as calibration:
  the 100 mV truncation, the two-hour sampling and the report delay are larger
  than any correction worth deriving, so the gate keeps its integer thresholds
  and no offset is subtracted anywhere in the firmware.
- If the deviation starts at or above 2500 mV, the trip point stands and the
  recovery level is set from the observed noise, not from a guessed margin.
- If the deviation starts below 2500 mV, the trip point may be lowered towards
  the observed value, but not the datasheet minimum claim: record the evidence
  and the ADC error bound in `docs/ROADMAP.md`.
- When stating the run time the gate removes, keep the hysteresis in the figure:
  after the first excursion below the trip point the dead band up to the recovery
  level is lost as well (Step 0, item 2).
- If question 1 or 2 cannot be answered, the gate stays experimental and this
  section stays open.

Out of scope for this phase and for this procedure: battery chemistry detection,
new Zigbee attributes, configuration frameworks, additional ADC drivers.

## Consolidated requirements from F02, F03, F04 and F06

Unmeasured unless stated. Gate IDs match `docs/F08_PLAN.md`.

| # | Requirement | Source | Measurement | Gate |
|---|---|---|---|---|
| 1 | Sensor supply topology | F03 Q1 | continuity plus simultaneous DMM at the CHT8305 `VCC` pad and at the cells | G1 |
| 2 | ADC accuracy on the supply node | F03 Q2 | DMM against `voltage_raw` in a `DEBUG_BATTERY_EN` build at 3000/2800/2600/2500/2400/2300/2200 mV, 30 samples per step | G1 |
| 3 | CHT8305 sweep, ungated firmware | F03 Q3, Q4 | 3000 -> 2200 mV in 100 mV steps with fine steps around the first deviation, reference thermometer alongside | G2 |
| 4 | CHT8305 sweep, gated firmware | F03 Q5 | the same supply steps on the F03 build: trip point, invalid values, recovery without a reset | G2 |
| 5 | Invalid measurement handling in the consumers | F02, F03 | force an invalidation, record what Zigbee2MQTT, Home Assistant and Equinox display, then recovery | G3 |
| 6 | I2C failure and recovery | F02 | hold SDA low or remove sensor power for 1, 2, 3 and 10 acquisitions; observe failures, invalidation, re-init, recovery | G4 |
| 7 | Reporting timing, min/max spacing | F04 row 1 | 24 h coordinator log per attribute; >= 95 % of consecutive reports within `[min, max + 1 s]`, none below the minimum | G5 |
| 8 | Periodic report with an unchanged value | F04 row 2 | 24 h in still air: one report per `maxInterval` per attribute, value unchanged | G5 |
| 9 | Configuration persistence | F04 | change intervals and offsets, power-cycle, verify NV restore and timer reconciliation | G5 |
| 10 | Coordinator outage versus local submission failure | F04 row 5 | outage: pull the coordinator during a window and verify delivery after rejoin. A local `af_dataSend()` refusal is **not** produced that way; it stays host-tested unless an instrumented build is authorised | G5, G5b |
| 11 | Physical MCU wake-ups and energy | F04 row 3 | current trace over >= 1 h in the constant and noise cases; count radio events and wakes; compare against the 288 reports per attribute per day model | G6 |
| 12 | Reportable change 0.05 / 0.10 / 0.15 / 0.20 degC | F04 row 8 | 24 h at constant ambient per threshold, change-driven reports counted | G7 |
| 13 | Thermal response and acquisition latency | F04, F05 | step response against a reference sensor: t63, t90, and the delay from a step to the first report | G8 |
| 14 | NiMH usable runtime | F03, F06 | full discharge on the deployed build with voltage and validity transitions logged, plus the measured current model | G9 |
| 15 | Battery percentage telemetry migration | F06 | F06.1 versus v1.0.10 at three states of charge; verify the single step and the anchors | G10 |

Rules for every row: two builds (ungated for sensor characterisation, gated for
protection validation), no calibration claim from a single comparison, and no
result recorded without the DMM reading beside it.

## BLOCKED test mapping

The seven `BLOCKED` cases of `tests/README.md`, and the evidence that closes each.

| # | BLOCKED case | Evidence required | Gate |
|---|---|---|---|
| 1 | How Zigbee2MQTT renders `0x8000` / `0xFFFF` | force an invalidation; record the MQTT payload, the HA entity state and Equinox | G3 |
| 2 | CHT8305 `VCC` versus the node `drv_get_adc_data()` measures | continuity plus simultaneous DMM at the sensor `VCC` pad and at the cells | G1 |
| 3 | ADC accuracy on the supply node | sweep steps at 2600-2200 mV with `voltage_raw` logged | G1 |
| 4 | Cost of the extra ADC sample | current trace of an acquisition with and without the gate, or the supply pulse shape | G6 |
| 5 | Behaviour at a real 2.2 .. 2.5 V supply | sweep steps below 2500 mV on both builds; validity transitions and the 2200 mV protection | G2 |
| 6 | Operation across the NiMH discharge cycle | one full discharge with `voltage` and validity logged | G9 |
| 7 | `minInterval` `0xFFFF` with `maxInterval` 0 | **not a hardware case**: a parser-level host harness, or a coordinator sending the pair plus a sniffer log | - |

Row 7 is test infrastructure, not bench time: the SDK normalises the pair before
the reporting table (`zcl.c:1806-1822`), so no device observation can reach the
table-level behaviour.

## Corrections to earlier statements

| Statement | Where | Correction |
|---|---|---|
| "Nothing in this file has been measured" | this file, header | one in-situ observation exists; everything else is pending |
| fresh-charge row `voltage` 3100 | this file, Step 0 | replaced by 2899 mV DMM / 2800 / 87 %; the 3100 value is not evidence |
| runtime figures in the "Consumption" section | `README.md` | unmeasured upstream estimates, **withdrawn as claims**. No discharge duration is asserted here; G9 records one, it does not predict one |
| flash capacity is 512 KiB | earlier `docs/HARDWARE.md` | the ZTU datasheet documents **1 MiB**; the build still assumes 512 KiB, and the MAC/calibration lookup follows the real size at run time. The JEDEC ID decides the dump size |
| SWire recovery is available after a full erase | earlier `docs/HARDWARE.md` | the ROM loader is the vendor's architecture, but access on *this* board is unproven: no such claim before R4 |
| `--baseline` as the candidate criterion | earlier `docs/F08_PLAN.md` | `--baseline` verifies the **original** v1.0.10 tree. A candidate is verified against its **own** archived artifacts; the published hashes are expected to differ |
| 288 reports per attribute per day | `docs/REPORTING.md` 9.3 | a host simulation of the production translation unit, not airtime and not a radio measurement |
| the sensor is fed from the node the ADC monitors | `docs/ROADMAP.md`, F03 | still an assumption; G1 is the test |
| the P2 assignment was unknown | earlier revisions of these documents | **resolved**: identified by continuity, filed as `docs/hardware/pinout.svg` (`docs/HARDWARE.md` section 2) |
| temperature wake count rises 5.6 % | `docs/REPORTING.md` 9.5 | software timer callbacks in the model, not physical MCU wake-ups |

None of these corrections changes firmware behaviour, a test expectation or the
host suite.
