# Roadmap

Phases are executed strictly in order. A phase starts only when the previous one is
accepted; F00 established the baseline and did not implement anything beyond build
infrastructure.

Execution order: one authorised deviation is on record. The orchestrator moved F06
(battery estimation) ahead of F04 (reporting correctness) so that the battery
attribute would stop being misreported before the reporting work began. F04 resumed
after F06.1 was accepted. The deviation changed the order only: no phase gained or
lost scope, and F05 and F07 keep their original scope and conditional status (see
the assessment at the end of this file). F06 returns to its normal place in the
sequence, and F04 continues into F04.1.

| Phase | Title | Status | Scope |
|---|---|---|---|
| F00 | Reproducible baseline build | **Done** | Documented, pinned build environment for the unmodified upstream firmware; toolchain provenance; reference comparison; difference classification; OTA format documentation; verification that the original Windows TC32 `1.3` package reproduces the release byte for byte. No firmware change. |
| F01 | Regression test infrastructure | **Done** | Host-side tests for pure logic, golden-image comparison, CI entry point that builds board 0x15 and checks hashes. Requires the toolchain decision from F00 first. |
| F02 | I2C recovery and measurement validity | **Implementation accepted — hardware validation pending** | Bus recovery (clock stretching, stuck SDA), timeout handling, rejecting physically impossible measurements at the driver boundary. |
| F03 | Voltage safety | **Implementation accepted — hardware validation pending** | Battery/voltage measurement validity: ADC reference handling, plausibility gating, low-voltage behavior. |
| F04 | Reporting correctness | **Implementation accepted — hardware validation pending** | Zigbee attribute/reporting conformance: min/max intervals, reportable change, configurable-report handling, no duplicate or stale reports. |
| F05 | Independent acquisition | **Conditional — assessed, not implemented (SKIP)** | Decouple measurement cadence from reporting cadence; sampling schedule independent of network activity. |
| F06 | Battery estimation | **Implementation accepted** | Arithmetic correction of the battery percentage mapping: exact scaling of the declared voltage window, saturation, and the curve with its assumptions documented. Chemistry-specific estimation is deferred and is not part of this phase. |
| F07 | Measurement diagnostics | **Conditional — assessed, not implemented (DEFER)** | Counters/hooks for measurement errors, I2C failures, resets; observable without a UART build. |
| F08 | Hardware validation and OTA | **F08.0 — pinout identified, R1 electrical check pending** | Bench validation against physical sensors, power measurements, OTA round-trip on real hardware, release packaging. Includes the reporting-threshold evaluation handed over by F04 (`docs/REPORTING.md` section 10, row 8): whether the deployed reportable change should stay, decided from the real noise floor and airtime cost. |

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
- Status: implementation accepted; **hardware validation pending**. Neither the
  invalid-value transitions nor a real failed acquisition has ever been observed
  on hardware: the failure path is exercised only by the stubbed mock
  (`tests/README.md`, `BLOCKED`) and the measurement is row 7 of
  `docs/REPORTING.md` section 10, run with the supply sweep in
  `docs/VALIDATION.md`.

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

## F04.0 - audit delivered

`docs/REPORTING.md` holds the whole audit; this is the summary. Research and
documentation only: no code, test, SDK, reporting configuration, acquisition or
persistent-configuration change, and nothing was flashed, staged, committed or
pushed.

- Protocol semantics verified against ZCL 07-5123 revision 8 §2.5.7.1.5,
  §2.5.7.1.6, §2.5.7.1.7 and §2.5.11, the pinned pvvx `v0.1.4.1` (`8935477`),
  and the SDK's own statement of the same rules. Requirements and implementation
  preferences are separated in a single table.
- The ten reporting `XFAIL` cases and the one `BLOCKED` case are each classified:
  **4 confirmed protocol defects** (two `maxInterval` overruns at different
  intervals, the reportable-change baseline, and `minInterval` bypassed when
  `maxInterval` is 0), **4 implementation reliability defects**, **2 incorrect
  or overly restrictive expectations**, and 1 case that is blocked but not
  defective. Converting every `XFAIL` to `PASS` is explicitly not the objective:
  cases 6 and 7 ask for behaviour the protocol does not require, and case 7's
  stated rationale conflicts with the periodic reporting rule that case 1
  asserts.
- Root causes traced to seven items in `src/zigbee/zcl/zcl_reporting.c`, of which
  two pairs share a single design cause: one timer per table slot makes the
  minimum and maximum countdowns mutually exclusive, and `prevData` is written
  in two places with two different meanings.
- Three strategies compared. The recommendation is the smallest justified
  correction: keep the countdown fields and one timer per slot, let both
  countdowns run concurrently, arm the timer at the earliest deadline, advance
  `prevData` only on a successful submission, and re-test the change at send
  time. No `reportCfgInfo_t` change, so no NV migration, no new RAM and no new
  wake source. The elapsed-time/absolute-deadline alternative is rejected on the
  `clock_time()` 268.4 s wrap and the migration it would force.
- Production profile measured against the deployed configuration with the
  unmodified translation unit: 576 commands/day for a constant input (optimal),
  unchanged by a slow ramp, 0 of 144 one-acquisition transients delivered, and
  a 19 s minimum spacing where the configured minimum is 10 s.
- No energy or Equinox benefit is claimed. The wake count does not change, and
  the transmission count under changing or noisy input rises when the defect is
  fixed.
- Status: audit complete, `F04.1` not started, awaiting orchestrator review.

## F04.1 - what was delivered

- `src/zigbee/zcl/zcl_reporting.c` rewritten around the recommendation accepted
  in `docs/REPORTING.md`: one timer per table slot armed at the **earliest** of
  the pending events, both countdowns advanced together, and the elapsed time
  taken from the timer layer (`period - timeout`) so it stays correct across
  deep sleep. No absolute `clock_time()` deadline.
- `prevData` and both countdowns are now committed only after the SDK reports the
  command as submitted. A rejected submission leaves the entry eligible with its
  deadlines intact and retries after 1, 2, 4 ... 60 s.
- The dispatcher marks each slot attempted before it is batched, so the number of
  Report Attributes commands per invocation is bounded by the table size (8) and
  a failed submission cannot loop.
- `minInterval` is enforced when `maxInterval` is 0; disabled reporting
  (`0xFFFF`) and the default reset path are unchanged in behaviour. Reconfiguration,
  clear and slot reuse reconcile the runtime timer.
- `reportCfgInfo_t`, the NV item, the Zigbee configuration, `app_sensor_get_period()`
  and the Telink SDK are untouched. Runtime state: one byte per slot
  (`retryLevel`), 8 bytes of `.bss` in total.
- Host suite: 235 cases, 235 pass, **0 xfail**, 6+1 blocked. The reporting suite is
  29 pass + 1 blocked; every former reporting `XFAIL` is now `PASS` except the two
  whose expectations were wrong (see `docs/REPORTING.md` section 9).
- Target build (TC32 1.3, board 0x15, release date 2026-07-11): text 154,600 ->
  155,016 (+416), data 812 -> 812, bss 13,228 -> 13,236 (+8), `_last_version.bin`
  155,428 -> 155,844 (+416). `./scripts/build.sh --verify` still passes: the
  published artifacts in `bin/` are untouched.
- 24 h profile reproducible in the repository (`./tests/run.sh profile`), which
  builds the same driver against a frozen pre-F04.1 baseline and against
  production code and prints both tables. Constant input keeps 288 reports per
  attribute per day; transient delivery, noisy-input volume and wake count all
  change and are reported with numbers in `docs/REPORTING.md` section 9.
- Not claimed: lower energy consumption, unchanged wake count, better Equinox
  latency. The wake count **rises** and is measured. Hardware validation of the
  new spacing, and of the airtime cost on a real network, remains outstanding and
  is specified in `docs/REPORTING.md` section 10.
- Not started: F05, F07, F08.

## F04.2 - what was delivered

Final reporting correction. Small on purpose: three behavioural decisions and one
added test group, no architectural change.

- **Reconfiguration restarts the intervals.** `zcl_reportCfgInfoEntryUpdate()` and
  `zcl_reportCfgInfoEntryRst()` now discard the pending wait instead of crediting
  its elapsed time to the new intervals, so a new `minInterval` counts in full.
  `prevData` survives a reconfiguration; `retrySec`/`retryLevel` do not.
  `docs/REPORTING.md` section 8.1, with the measured counterfactual: the same
  scenario reports at 141.1 s with crediting and 190.1 s without.
- **The cancellation window is documented, not fixed.** Deadline servicing is
  deferred by the inherited 100 ms batching delay, so an excursion that reverts
  inside it is dropped. It is not categorically unreachable: expiry of the
  minimum interval schedules the dispatcher independently of acquisition, which
  is why 144 of 145 profiled excursions survive. Deferred until hardware evidence
  shows a practical problem (`docs/REPORTING.md` section 8.2).
- **Restoration reconciles runtime state.** The counters v1.0.10 persisted resume
  (maxIntCnt 200 gives a report at 200.1 s, not 300.1 s); the timer slots are
  stopped and their retry state cleared, so nothing from the previous life
  outlives the restored table. 14 bytes of flash, no RAM
  (`docs/REPORTING.md` section 8.3).
- New regression cases: reconfiguration restart, restored v1.0.10 table with
  retry verification, and humidity invalidation/recovery on the deployed uint16
  attribute using `0xFFFF`. Binding behaviour is unchanged and its cases still
  pass. Reporting suite 32 pass + 1 blocked; all suites 238 pass, 7 blocked.
- Constant-input timer events explained by measurement rather than arithmetic: the
  profile now prints `slot`, `disp` and `minE` per row, and the +576 wake events
  are exactly the minimum-interval expiries, one per periodic report per
  attribute. The dispatcher count is unchanged. Timer callbacks, event-loop
  iterations and physical MCU wake-ups are distinguished, and no wake-up or energy
  claim is made (`docs/REPORTING.md` section 9.5).
- Target build: text 155,016 -> 155,048 (+32), data and bss unchanged, bin
  155,844 -> 155,876 (+32). `--verify` passes.
- The deployed reporting configuration is **unchanged**. Whether the reportable
  change should be raised is handed to F08 as a bench measurement, because the
  threshold sits at or below the sensor noise floor and that is a deployment
  decision, not a reporting defect.
- Not started at the time: F05, F07, F08. Nothing flashed, staged, committed or
  pushed.
- **Status: implementation accepted** on the independent verification - 245
  cases (238 pass, 0 `XFAIL`, 7 `BLOCKED`), published artifact verification
  passes, 24 hour profile reproducible. **Hardware validation pending**, rows 1
  to 8 of `docs/REPORTING.md` section 10. F05 and F07 remain conditional; the
  assessment and recommendation follow the F06 section.

## F06 - what was delivered

- F06.1 accepted on the independent regression result: 233 cases, 216 pass, 10
  expected reporting defects, 7 blocked, no unexpected result. The battery suite
  is 33 cases, all `PASS`.
- `get_battery_level()` (`src/app_battery.c:7-17`) now scales the declared
  2200..3100 mV window exactly, with explicit saturation and no truncated
  divisor, replacing `(mv - 2200) / ((3100 - 2200) / 0xC8)` and its 4 mV step.
  Cost: 16 bytes of flash, no new arithmetic helper, no change to `batteryCb()`,
  the ADC path, the sampling cadence or the reporting configuration.
- The original scope is the **arithmetic correction**, and it is delivered: the
  truncated linear mapping is replaced and the curve with its assumptions is
  documented. The mapping is stated with its anchors, resolution,
  quantisation and saturation (`docs/BATTERY_ESTIMATION.md` sections 1, 6.1 and
  9) and its assumptions are explicit - a normalised voltage window, not a state
  of charge. **Chemistry-specific estimation is deferred**: it is an extension
  beyond the original scope, not an outstanding F06 deliverable, and what blocks
  it is the missing measurements in `docs/BATTERY_ESTIMATION.md` section 7, not
  work left undone.
- The attribute value `0` is **not** zero battery capacity. `0` means the measured
  voltage is at or below the 2200 mV lower anchor of the normalised window; a
  cell at 2200 mV still holds energy and is at the point where `voltage_detect()`
  protects the node. Zero *usable runtime for this product* is a third quantity,
  at the 2600 mV sensor gate. `docs/BATTERY_ESTIMATION.md` §4.4 states all three.
- Two items are recorded as open and outside F06 and outside F04.1: the `0x64`
  power-on default of the percentage attribute and the 100 mV quantisation of the
  voltage attribute. Both change a published attribute value and need their own
  decision.
- The authorised execution-order deviation is recorded at the top of this file.
  F05 and F07 keep their original scope and status.

## F05 and F07 - conditional assessment

Read-only assessment. No firmware, test, attribute, converter or configuration
change; nothing flashed, staged, committed or pushed. Both phases keep their
conditional status: **F05 is recommended for `SKIP`, F07 for `DEFER`**, and
neither is implemented or authorised. Evidence: `app_sensor_get_period()`
(`src/app_sensor.c:685-731`), the acquisition call in `app_task()`
(`src/app_main.c:196-202`), the poll-rate coupling
(`src/app_utility.c:76-93`, `POLL_RATE` 1 s), `src/include/app_cfg.h:44-47`,
`tests/acquisition/acquisition_test.c` (the pinned contract), and
`docs/REPORTING.md` sections 2.8, 5, 9.3-9.5 and 10. The numbers below are the
documented profile, not new measurements.

### What the acquisition path actually does

- The cadence is **derived from the reporting table**, not configured: the
  smallest `minInterval` of the temperature and humidity entries, `maxInterval`
  when `minInterval` is 0 or `maxInterval` is `0xFFFF`, the configured
  `read_interval` (default 10 s) when no bound entry yields a usable value or
  the result exceeds 600 s, and the arm threshold is 95 % of it.
- Sampling runs inside the main loop with no timer of its own, only while the
  node is joined, once after any sleep however long it lasted, and it also sets
  the Zigbee poll rate to the same period.
- Deployed 10/300/5 profile: temperature 10 s / 300 s / change 5, humidity
  30 s / 300 s / change 100, read interval 10 s. Acquisition therefore follows
  the **temperature** minimum: 9.5 s, about 9,100 samples a day feeding 288
  reports per attribute and 576 commands a day. Roughly 94 % of acquisitions
  cannot produce a transmission, because `minInterval` 10 s forbids it.

### F05 - limitations that remain after F04

| # | Limitation | Consequence |
|---|---|---|
| 1 | Cadence follows the coordinator's `minInterval` | sampling is already faster than any report the protocol allows; the latency floor is the minimum interval, not the sample rate |
| 2 | `minInterval` 0 selects `maxInterval` | a coordinator asking for immediate change reports gets 300 s sampling - the inversion in `docs/REPORTING.md` 2.8, pinned by the acquisition suite |
| 3 | One cluster configured forces the 10 s fallback | the other cluster's configured period is ignored |
| 4 | The last matching entry wins per cluster | two temperature entries on different endpoints select the last, not the smallest |
| 5 | No sampling while unjoined, no catch-up after sleep | nothing to report while unjoined, one sample after a rejoin, no burst |
| 6 | `read_interval` (`0xF000`, 5..600 s) is only a fallback | the user-visible "Sensors reading period" control is inert with the deployed configuration |
| 7 | The acquisition period also sets the poll rate | the radio polls every 10 s because the sensor samples every 9.5 s |

Assessment against the three possible benefits:

- **Latency: not demonstrable.** A report cannot precede its `minInterval`, so
  sampling faster than 10 s buys nothing in the deployed profile. A gain exists
  only where `minInterval` is much larger than the read interval - at 300 s the
  detection delay could fall from up to 300 s to under 10 s - at 30x the
  acquisitions and 30x the poll rate, in a configuration that is not deployed
  and that the coordinator is entitled to choose.
- **Reliability: no failure traced to the coupling.** F02, F03 and F04 own the
  failure modes; the acquisition suite pins the derivation, including the
  fallbacks, and nothing in the suite or the profile attributes a lost or stale
  measurement to the coupling.
- **Energy: the coupling is not the problem.** Item 7 is the only energy-relevant
  part and it is a measurement question - the cost of one sample is a `BLOCKED`
  row - not a scheduling gap. Decoupling to sample *more* often spends energy;
  decoupling to sample *less* often degrades change detection. No saving is
  measured or implied.

Items 2, 3 and 4 are **derivation defects, not architecture**: each is a
targeted correction in `app_sensor_get_period()`. If a deployment ever needs
them, that correction should be scoped on its own, and it is not what F05
describes.

**Recommendation: `SKIP`.** "Sampling independent of the reporting configuration
and of network activity" is an architectural preference. The requirement it
would serve - a fresh measurement and change detection at the configured
intervals - is already met, and the coordinator's configuration being
authoritative is the correct precedence. Reopen only with a deployment that uses
`minInterval` 0 or a single configured cluster (items 2 and 3), or with a
measured sampling-energy problem.

### F07 - the four items, separately

| Item | Available today | Verdict |
|---|---|---|
| Successful acquisition counter | not in the firmware; success is visible only as the absence of invalidation; about 9,100 increments a day | **SKIP** - a value that changes every acquisition defeats the 100 ms batching and reports at `minInterval`: about +8,640 commands a day against the current 576, which on the F04.1 model adds roughly 8,640 timer expiries to the 10,823 of the constant case. Nothing in Home Assistant consumes per-sample counts |
| Measurement age | no wall clock: no Time cluster, `clock_time()` is uptime only. Age is derivable centrally from the 300 s heartbeat, Z2M `last_seen` and HA `last_updated` / `last_changed` | **SKIP** - central age differs from firmware age only by the sample age (<= 9.5 s) against a 300 s heartbeat, and as a reported value it changes every sample with the same cost as the counter |
| Validity and fault status | delivered by F02: `0x8000` / `0xFFFF` on the standard attributes after `SENSOR_FAILURE_LIMIT` failures, recovery through reinitialisation, battery voltage as its own attribute | **No work** - the information is on the wire. The remaining gap is presentation: whether zigbee-herdsman-converters renders the ZCL invalid values as unavailable is unverified and is the `BLOCKED` row in `tests/README.md`. That is a converter change, not firmware, and it is not authorised here |
| Detailed error counters | nothing persistent: `sensor.failures` is consecutive-only and cleared on success or invalidation. Debug builds already print every cause per failure (`sensor_error_codes_print_result`) | **DEFER** - the only item with information available nowhere else: cause attribution and the failure *rate* in the field, since one or two failed acquisitions are currently invisible. Cheap while healthy (change-driven, no reports), but it needs attribute IDs (`0xF00A..`), attribute-table entries, a converter entry, and - to survive a power cycle - an NV item, which trips gate 3 |

Two further points:

- **Unchanged temperature is not evidence of failure** and is not a reason for
  diagnostics. ZCL requires periodic reports carrying an unchanged value
  (`docs/REPORTING.md` 1.6), F04.1 and F04.2 restored exactly that behaviour, and
  failure is signalled by the invalid values instead. A diagnostic design
  premised on "unchanged = broken" would solve a problem the device does not
  have, and would duplicate `last_seen`.
- **Compatibility and payload.** Extra attributes are backward compatible in ZCL
  (an uninterested coordinator never reads them), but each reported record adds
  3 bytes of attribute-id and type header, each entry consumes one of the 8
  table slots (4 used) and one timer, and the shipped converter declares no
  diagnostic attribute: neither Home Assistant nor Equinox would see anything
  without a converter change.

**Recommendation: `DEFER`, narrowed to the failure counter.** Items 1 and 2 are
`SKIP`, item 3 is already delivered; only a field failure counter is potentially
useful, and whether failed acquisitions occur at all is precisely what F08
measures. If the bench shows none, that item becomes `SKIP` as well.

### Status

- F02 and F04: implementation accepted, hardware validation pending.
- F05: conditional, assessed, **`SKIP`**, not implemented.
- F07: conditional, assessed, **`DEFER`** (failure counter only), not implemented.
- Nothing in F05 or F07 is authorised before the F08 hardware results, and no
  code, test, attribute, converter or configuration change follows from this
  assessment. Awaiting orchestrator review.

## F08.0 - preparation revised (physical identification)

Documentation and technical assessment only: no firmware, test, SDK, converter or
configuration change, no version field touched, nothing probed, powered, read,
erased or flashed, nothing staged or pushed.

New physical evidence changes the plan. The radio module is a Tuya **ZTU**
(module P/N `2.01.03.00300`): the datasheet gives 18 pins in three rows at
1.4 +/- 0.1 mm, **SWS on module pin 4** (IC SWS pin 5), GND 13, VCC 14, TX 15,
RX 16, RESET 18, and **1 MiB of flash**.

- **Pinout identified.** Continuity on the unpowered board gives P2.1 TX (PB1),
  P2.2 RX (PB7), P2.3 RESET, P2.4 SWS (PA7), P2.5 GND, P2.6 VCC, filed as
  `docs/hardware/pinout.svg` and `docs/HARDWARE.md` section 2. The chain is now
  complete: IC PA7 -> module pin 4 [DS] -> P2.4 [M]. Two independent checks
  agree: the datasheet places SWS on module pin 4, and P2.1/PB1 is the pin the
  firmware itself configures for its debug UART. Identification is not
  communication - that is R2.
- **UART is available.** P2.1/P2.2 expose the debug UART, so a
  `UART_PRINTF_MODE=ON` build can stream raw ADC values, sensor error codes and
  reporting events for G1, G2, G4 and G5 without adding Zigbee diagnostic
  attributes - F07 stays `DEFER` with its rationale intact. Energy (G6) is still
  measured on the release build: printing costs time and current.
- **Flash capacity corrected.** The build assumes 512 KiB; the module has 1 MiB.
  `internalFlashSizeCheck()` selects the MAC and calibration addresses at run
  time (`0xFF000` / `0xFE000` on 1 MiB, `0x76000` / `0x77000` on 512 KiB, ADC
  trim at `0xFE0C0` / `0x770C0`), while the NV base stays at the compiled
  `0x34000`. A 512 KiB dump would miss the identity block entirely, so the dump
  size comes from the JEDEC ID. Switching the build to `TLSR_8258_1M` is
  rejected: `drv_hw.c:102-109` spins forever on a 512 KiB part, and the current
  build runs on both.
- **Both application slots.** A node updated by OTA runs from `0x40000`; slot
  `0x0` may be older or erased. A slot is identified by its `TLNK` flag and
  version, never by address, and the published image is not required to sit at
  zero.
- **Confidentiality.** A complete dump contains the Zigbee network key, the IEEE
  address and the factory trim: dumps stay out of the repository, the issue
  tracker and the release artifacts; only hashes are recorded.
- **BCTP** (`docs/HARDWARE.md` section 5): the ESP32-C6 bridge is the primary
  programmer, evaluated only. `TlsrPgm.py` speaks a programmer-side command set
  (`CMD_FUNCS`, `CMD_FLASH_*`, `CMD_SWIRE_*`) over UART, so BCTP implements that
  interpreter plus a bidirectional SWire master at about 0.96 Mbit/s, and the
  host tool stays unchanged. The risks are per-bit direction handling, not
  speed, and mechanical contact: Dupont pins are 2.54 mm pitch and cannot bridge
  a 1.4 mm row, so R1 measures the P2 pitch before a fixture or pigtail is
  chosen. Nothing has to be bought to start, and no purchase is authorised
  without R1 evidence. BCTP lives in its own repository; TLSR8656 and SONOFF
  stay out of scope.
- **Recovery gates**: R1 physical verification (pinout **done**, pitch and
  electrical checks pending) - R2 read-only communication and two independent
  dumps with identical SHA-256 - R3 first authorised write with readback - R4
  demonstrated functional recovery. R1 and R2 precede R3, and **no SWire
  recovery claim is made before R4**.
- **Validation corrections**: G4 (physical I2C failure) is mandatory for closing
  F02; G5 covers coordinator outages and G5b the local submission failure, which
  an outage does not demonstrate; G9 records a measured runtime with no prior
  duration estimate; G12 separates the original-baseline check from candidate
  reproducibility against its own artifacts. The deployed 10/300/5 reporting
  configuration stays in force until G7 concludes.
- **Preserved devices**: D1 the LADDA observation node on v1.0.10 (never
  flashed), D2 an unconverted factory device, D3 the experimental unit.
- **BCTP unblocked.** With the pinout resolved, the programmer can be developed
  in its own repository against a fully documented header. Its wiring is
  conceptual only (`docs/HARDWARE.md` section 5.2); nothing is implemented here,
  and no purchase is required: cost to date is 0.00 EUR.
- Status: documentation revised, **no device action taken by this project**,
  awaiting orchestrator review. R1's continuity part was performed by the
  maintainer and is filed; the next step is R1's electrical check, then A2 (the
  first powered, read-only connection).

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
