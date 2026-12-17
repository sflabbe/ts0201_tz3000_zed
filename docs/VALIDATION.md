# Hardware validation - CHT8305 supply (F03, pending)

**Status: pending.** Nothing in this file has been measured. The thresholds in
`src/include/app_sensor.h` (`SENSOR_UNDERVOLTAGE_MV` 2600 mV,
`SENSOR_RECOVERY_MV` 2700 mV) are experimental placeholders, the supply topology
is unknown, and NiMH operation - a project requirement (`AGENTS.md`) - is not
demonstrated. No result in this repository may claim NiMH compatibility until
this sweep has been run.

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
   - the attribute is `(uint8_t)(mv / 100)`, so it is truncated - `3100` means
     3100-3199 mV, up to 100 mV low by construction;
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

| Date | State of charge | Z2M `voltage` | DMM at cells | DMM at sensor `VCC` | Offset bound |
|---|---|---|---|---|---|
| 2026-12-17 | freshly charged | 3100 | | | |

One row is one comparison, and the last column holds a bound, not a value to
subtract: the gate keeps its integer thresholds.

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
