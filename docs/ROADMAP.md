# Roadmap

Phases are executed strictly in order. A phase starts only when the previous one is
accepted; F00 established the baseline and did not implement anything beyond build
infrastructure.

| Phase | Title | Status | Scope |
|---|---|---|---|
| F00 | Reproducible baseline build | **Done** | Documented, pinned build environment for the unmodified upstream firmware; toolchain provenance; reference comparison; difference classification; OTA format documentation; verification that the original Windows TC32 `1.3` package reproduces the release byte for byte. No firmware change. |
| F01 | Regression test infrastructure | **Done** | Host-side tests for pure logic, golden-image comparison, CI entry point that builds board 0x15 and checks hashes. Requires the toolchain decision from F00 first. |
| F02 | I2C recovery and measurement validity | **Done** | Bus recovery (clock stretching, stuck SDA), timeout handling, rejecting physically impossible measurements at the driver boundary. |
| F03 | Voltage safety | **Implementation accepted — hardware validation pending** | Battery/voltage measurement validity: ADC reference handling, plausibility gating, low-voltage behavior. |
| F04 | Reporting correctness | Not started | Zigbee attribute/reporting conformance: min/max intervals, reportable change, configurable-report handling, no duplicate or stale reports. |
| F05 | Independent acquisition | Not started | Decouple measurement cadence from reporting cadence; sampling schedule independent of network activity. |
| F06 | Battery estimation | Not started | Model-based battery percentage instead of linear mapping; document the curve and its assumptions. |
| F07 | Measurement diagnostics | Not started | Counters/hooks for measurement errors, I2C failures, resets; observable without a UART build. |
| F08 | Hardware validation and OTA | Not started | Bench validation against physical sensors, power measurements, OTA round-trip on real hardware, release packaging. |

## F00 - what was delivered

- Toolchain identified, pinned and checksum-verified; documented in `docs/BUILD.md`.
- Reproducible environment: `scripts/install-tc32.sh` installs the verified toolchain,
  `scripts/build.sh` is the single build and verification entry point.
- Baseline build of board `0x15`, compared against the published binary.
- Difference classification: 133,200 of 154,484 bytes, in four classes, all traced
  to the compiler package and the build date.
- F00.1: the original Windows TC32 package (`4.5.1-tc32-1.3`) was obtained, verified
  and executed; with the release date it reproduces the published binary and both
  OTA images byte for byte, twice, from independent checkouts (`docs/BASELINE.md`).
- F00.2: compilation separated from baseline verification, generated artifacts moved
  to `out/artifacts/`, and `bin/` kept as read-only reference data.
- OTA formats (Tuya migration vs native update) documented read-only.

## F01 - what was delivered

- One command, `./tests/run.sh`: host compiler only, no TC32 and no hardware.
  81 cases in four suites: 63 pass, 15 reproduce a known defect, 3 blocked.
- Reporting: the supplied harness is reused; its six scenarios are reproduced
  exactly, and the four known defects plus the failed-transmission and
  transient-value behaviour are pinned as deterministic XFAIL cases.
- Acquisition (`app_sensor_get_period()`), battery arithmetic and CHT8305
  failure handling have regression coverage; the autonomous On/Off logic and
  the sensor supply requirement are classified as blocked.
- No firmware, no build script and no published binary was changed.

## F02 - what was delivered

- Measurement validity separated from initialisation: `inited` says the driver
  answered, `valid` says an acquisition succeeded; only a successful
  acquisition sets it, and a failed one never refreshes it.
- After `SENSOR_FAILURE_LIMIT` (3) consecutive failures the measurement is
  invalidated with the ZCL invalid values (temperature `0x8000`, humidity
  `0xFFFF`) on the existing attributes, and the next acquisition reinitialises
  the sensor once, so recovery stays bounded.
- Offset changes cannot republish an invalid measurement; the autonomous On/Off
  logic holds its state and stops its repeat command while the attribute holds
  an invalid value.
- Host suite: the sensor suite is rewritten around validity and now exercises
  `src/app_on_off.c` as well; 200 cases (138 of them sensor), 12 expected
  reporting/battery defects unchanged, no unexpected result.
- F02.1 follow-up: combined temperature/humidity control no longer re-arms the
  repeat timer it just cancelled, both repeat callbacks refuse an invalid
  measurement, an invalid channel cannot suppress the valid one, and the
  repeat resumes after recovery without a state change. Offset changes are
  refused after any failed acquisition, not only after invalidation.
- F02.2 follow-up: the repeat resumes in the OFF state as well, so separate
  actuators recover in both states, and the shared-actuator repeat carries the
  aggregate demand (ON if any valid channel demands ON) instead of the demand of
  the first valid channel.
- F02.3 follow-up: a running repeat timer is reconciled with the aggregate
  demand instead of suppressing the re-arm, so a timer left over from an
  invalidated channel cannot invert the command after recovery. All 81
  transitions between the nine demand states are pinned.
- Not done: I2C bus recovery and plausibility filtering of physically impossible
  values - no demonstrated failure required them.

## F03 - what was delivered

- Datasheet reference: SENSYLINK *CHT8305 Digital Humidity and Temperature
  Sensor*, Oct. 2017 Rev. 1.1 - recommended operating conditions `VCC 2.5 ..
  5.0 V`, electrical characteristics `2.5 / 5.0 V` min/max, feature list
  `2.5 .. 5.5 V`. The 2.5 V minimum is confirmed by both tables.
- Measured quantity: `drv_get_adc_data()`, the value the battery attribute and
  the SDK's `BATTERY_SAFETY_THRESHOLD` (2200 mV) protection already use. On the
  TLSR8258 that is VBAT mode with `ADC_VREF_1P2V`, 14 bits, an input pre-scaler
  of 8 and about 1.2 mV per step; the reference is trimmed at boot from flash.
- Gate: one sample per acquisition, before the sensor is touched. Refused below
  2600 mV (datasheet minimum + 100 mV of margin), restored only above 2700 mV
  and only after a successful acquisition. A refusal invalidates at once
  instead of waiting for `SENSOR_FAILURE_LIMIT`, keeps the I2C error counter
  free, and returns before any initialisation, so a persistent undervoltage
  costs one ADC sample per acquisition and no I2C traffic. The latch lives in
  the acquisition state, so an oscillating supply cannot re-enable the sensor.
- Not implemented: the sensor's own supply register (`0x04`, `VCCEN`) - the
  published scale and accuracy are not documented and the current config leaves
  it disabled; `VCCS` is a coarse `VCC > 2.8 V` status bit. No second voltage
  measurement path without a demonstrated benefit.
- Preserved: the F02 validity/failure mechanism, the offset-write freshness
  rule, the autonomous On/Off hold and repeat logic, and the MCU protection.
  Battery percentage estimation is untouched.
- Experimental until measured: the sensor supply topology, the ADC error, the
  consumption of the extra sample and the behaviour at a real 2.2 .. 2.5 V
  supply are BLOCKED. The gate assumes the sensor is fed from the node the ADC
  monitors; the firmware adds 80 bytes (155,300 -> 155,380).
- Host suite: 218 cases, 200 pass, 12 known reporting/battery defects, 6
  blocked, no unexpected result. 15 new supply cases in `supply_cases()`.

## F03.1 - what was delivered

- NiMH recorded as a project requirement (`AGENTS.md`, "Project requirements"):
  the normal power source is two rechargeable AAA cells, nominal 2400 mV, so an
  assumption that a healthy battery exceeds 2.7 V must not come back.
- `SENSOR_UNDERVOLTAGE_MV` (2600) and `SENSOR_RECOVERY_MV` (2700) are now marked
  experimental in the code, together with what depends on them: topology, ADC
  error, and the fact that a NiMH pack spends most of its cycle below the
  recovery level. The values did not change; the datasheet minimum (2500 mV) is
  the only non-experimental number and is not to be lowered for run time.
- Startup now goes through the gate: `app_sensor_init()` - the call
  `src/app_main.c` makes - evaluates the supply before it touches the driver and
  returns `SENSOR_ERROR` without scanning, addressing or configuring the sensor.
  A recovery acquisition therefore reads the ADC twice, once in the acquisition
  and once in the initialisation; every other acquisition reads it once.
- The MCU protection is untouched: `voltage_detect()` still acts at
  `BATTERY_SAFETY_THRESHOLD` (2200 mV), and `src/app_battery.c` is unchanged.
- Hardware validation stays pending and is now specified: `docs/VALIDATION.md`
  holds the 3000 -> 2200 mV sweep, the equipment, the per-step record and the
  decision rule. No NiMH compatibility is claimed before it is run.
- Host suite: 222 cases, 203 pass, 12 known reporting/battery defects, 7
  blocked, no unexpected result. The supply group is 18 cases plus 5 blocked
  rows, three of the cases covering the startup path.

## F03.2 - documentation closed

- `docs/VALIDATION.md` carries the in-situ Step 0 (Zigbee2MQTT versus DMM, NiMH
  discharge history) and the bench sweep, with the two firmwares kept apart:
  sensor characterisation on an ungated build, protection validation on the F03
  build.
- A Z2MQTT versus DMM comparison is recorded as an **error bound**, never as
  calibration: the battery attribute is truncated to 100 mV, sampled every two
  hours and reported no faster than the configured minimum interval.
- The run time the gate removes is estimated with the hysteresis, so the dead
  band up to the recovery level counts as lost after the first excursion.
- Status: implementation accepted, hardware validation pending. No code, test or
  firmware change in this step.

## Gates for later phases

The following are prerequisites that later phases must respect:

1. Toolchain: the Windows TC32 `1.3` package is canonical and reproduces the released
   artifacts. There is no Linux firmware build; F01 host-side tests use the host
   compiler only and must not depend on TC32.
2. The broken build-date derivation in the makefile. It must not be "fixed" as a
   side effect of a behavior phase; it needs its own decision because it changes a
   reported ZCL attribute.
3. No phase may change bootloader, flash layout or persistent configuration without
   an explicit migration story.
