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

## Setup

- Stable adjustable supply in place of the cells, current limit set well above
  the node's peak (radio transmit), voltage verified with a DMM **at the sensor
  supply pin**, not at the supply terminals.
- Independent temperature/humidity reference next to the sensor, both in still
  air; log the reference, not a second node of the same batch.
- A measurement build: `UART_PRINTF_MODE=ON` with `DEBUG_BATTERY_EN` and
  `DEBUG_SENSOR_EN` on a bench board, or read the battery voltage attribute and
  the two measurement attributes over Zigbee. Record the raw ADC value, not only
  the published attribute.
- Leave the MCU protection enabled. Expect a reboot loop at and below 2200 mV:
  `voltage_detect()` acts on `BATTERY_SAFETY_THRESHOLD`. That is the preserved
  behaviour, not a failure of the F03 gate.

## Procedure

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

- If the deviation starts at or above 2500 mV, the trip point stands and the
  recovery level is set from the observed noise, not from a guessed margin.
- If the deviation starts below 2500 mV, the trip point may be lowered towards
  the observed value, but not the datasheet minimum claim: record the evidence
  and the ADC error in `docs/ROADMAP.md`.
- If question 1 or 2 cannot be answered, the gate stays experimental and this
  section stays open.

Out of scope for this phase and for this procedure: battery chemistry detection,
new Zigbee attributes, configuration frameworks, additional ADC drivers.
