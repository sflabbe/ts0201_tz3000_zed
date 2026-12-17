# Host regression tests (F01)

One command, host compiler only:

```sh
./tests/run.sh            # all suites
./tests/run.sh reporting  # one suite: reporting, acquisition, battery, sensor
CC=clang ./tests/run.sh   # another compiler
```

The suite needs `gcc`, `cc` or `clang` and nothing else: no TC32 toolchain, no
Zigbee stack, no hardware. `out/tests/` holds the binaries.

## Result vocabulary

| Result | Meaning | Exit status |
|---|---|---|
| `PASS` | the expected correct behaviour was observed | 0 |
| `XFAIL` | the known defect was reproduced | 0 |
| `XPASS` | the known defect did **not** occur: the expectation needs review | 1 |
| `FAIL` | an expected correct behaviour did not occur | 1 |
| `BLOCKED` | needs hardware, the Zigbee stack or Zigbee2MQTT | 0 |

`run.sh` exits 2 when a suite cannot be built or no compiler is found.

## What is executed

No production behaviour is re-implemented. Every assertion is made against a
production translation unit compiled unmodified; only its SDK, driver and ZCL
dependencies are stubbed.

| Suite | Production sources | Stubs |
|---|---|---|
| `reporting` | `src/zigbee/zcl/zcl_reporting.c` (included as a unit so its statics are reachable) | `tests/mock/zcl_include.h`, scheduler in `reporting_test.c` |
| `acquisition` | `src/app_sensor.c`, `src/zigbee/zcl/zcl_reporting.c`, `src/sensors/cht8305.c` | `tests/mock/stub.c` |
| `battery` | `src/app_battery.c` (included; `get_battery_level()` is static) | `tests/battery/mock/` |
| `sensor` | `src/sensors/cht8305.c` (own device model), `src/app_sensor.c` (I2C and supply model), `src/app_on_off.c` (APS/ZCL command model) | `tests/mock/stub.c` |

Nothing under `src/` was modified. Sources are read only.

### Provenance of the reporting harness

`tests/reporting/reporting_test.c` reuses the supplied `reporting_harness.zip`:
the same millisecond event loop (`ev_on_timer`/`ev_unon_timer`/`ev_timer_exist`
with a `report_handler()` call on every wake, as `app_task()` does), the same
mock header, and the same six scenarios, which reproduce the supplied numbers
exactly:

| Scenario | Reports (s) |
|---|---|
| A 30/300 constant | 30.1, 330.1, 630.1, 930.1 |
| B 30/300 step at 323 | 30.1, 353.1, 653.1 |
| C 30/300 step at 199 | 30.1, 229.6, 529.6 |
| D 300/3600 step at 3890 | 300.1, 4190.1, 7790.1 |
| E 30/300 up 199, back 215 | 30.1, 229.6, 529.6 |
| F max 0 / min 60, step at 19 | 0.1, 19.1 |

The harness was extended only where the supplied one could not express a
required case: more than one attribute (the mock attribute table), and the
status returned by `zcl_sendReportAttrsCmd()` (failed transmission).

`pvvx_reporting_harness.zip` was inspected and run against the same production
file as a comparative reference. With `minInterval` 30 s and continuous
changes, pvvx `app_chk_report()` reported every 30 s; the Slacky path spaces
the same reports 38 s apart, and 19 s apart for `minInterval` 10 s -- i.e. about
twice the configured minimum. It is a comparison only: no pvvx code is linked
into this suite and none was imported into the firmware.

## Classification notes

Special interval values were checked against the ZCL definition as quoted by
the SDK and vendor documentation before being classified:

- `minInterval` 0: no minimum limit; `maxInterval` `0xFFFF`: no reports for the
  attribute; `maxInterval` 0 with `minInterval` != `0xFFFF`: no periodic
  reporting, change-driven reporting stays operational; reportable change 0:
  any change triggers. See `tl_zigbee_sdk/zigbee/zcl/zcl.h:395-398`, and the
  ZCL text as reproduced by the Espressif ESP Zigbee SDK (3.2, "Zigbee ZCL
  General Report") and NXP JNUG3132 Appendix B.3.
- `maxInterval` 0 with `minInterval` 60 is `XFAIL`: ZCL defines the minimum
  reporting interval as the minimum interval between issuing reports and only
  the periodic mechanism is disabled by `maxInterval` 0.
- `minInterval` `0xFFFF` with `maxInterval` 0 is `BLOCKED`: the ZCL parser
  (`tl_zigbee_sdk/zigbee/zcl/zcl.c`) normalises that pair before the table is
  written, so table-level behaviour is not the deployed one.
- Recorded, not classified: the initial `prevData` copy in
  `zcl_reportCfgInfoEntryUpdate()` is commented out
  (`zcl_reporting.c:235-236`), so the first report is delayed by
  `minInterval`; and a single-cluster reporting configuration makes
  `app_sensor_get_period()` fall back to the configured period because the
  missing cluster contributes 0 to the `min()`.

## Measurement validity (F02)

`src/app_sensor.c` keeps two independent states: `inited` (the driver answered)
and `valid` (an acquisition succeeded). A successful init never sets `valid`;
every acquisition that returns `SENSOR_OK` sets it and clears the failure count.
`SENSOR_FAILURE_LIMIT` (3) consecutive failures publish the ZCL invalid values
(temperature `0x8000`, humidity `0xFFFF`), clear `valid` and leave `inited`
false, so the next acquisition reinitialises once. No timestamp is stored:
freshness is the flag plus the counter, and nothing in the firmware would read
a timestamp. `app_sensor_set_temperature()`/`_humidity()` refuse to republish
when the measurement is not valid, and `src/app_on_off.c` treats the invalid
values as "hold the current state, cancel the repeat command".

Two F01 assumptions were wrong and are gone: keeping the last raw values after
a failed acquisition is acceptable (the status is the contract), and a
different published value is not proof of invalidation. The three F01 XFAILs
in this suite are now PASS cases for invalidation, bounded recovery and
On/Off gating; the reporting and battery XFAILs are untouched.

The freshness rule also covers the interval below the failure limit: a value
retained across one or two failed acquisitions is still `valid`, but the
offset paths refuse to publish it, so an offset change cannot turn a stale
reading into a fresh report.

Repeat commands (F02.1): `stub_timer_entry()` exposes an armed timer, so the
tests execute the real repeat callback instead of trusting a post counter. A
callback invoked with an invalid attribute returns -1 and sends nothing. In
one-device mode `procTempHumOnOff()` owns the scheduling, so the tests check
that invalidation cancels without re-arming, that only the valid channel keeps
control, and that the repeat resumes after recovery even when the value stays
inside the hysteresis band. The callback only repeats while the value is still
on the side of `temp_save`/`hum_save` it commanded for; that is upstream
behaviour and is not changed.

Recovery cases are table-driven: `separate_recovery_cases()` runs the ON and
OFF demand of each actuator, `shared_recovery_cases()` runs the four ON/OFF
combinations plus the three invalid masks. Each row executes the armed timer
through `run_repeat_timer()` and compares the transmitted command, not just
the post counter. The shared repeat follows the state machine's OR rule: an ON
demand from either valid channel wins, OFF is repeated only when no valid
channel demands ON, and an invalid channel does not vote.

`shared_demand_transition_cases()` pins all 81 transitions between the nine
demand states (ON, OFF and invalid per channel). The values sit outside the
hysteresis band, so every state forces its demand from any previous state and
the expected command is path independent. `shared_repeat_chain_cases()` keeps
the reported sequence (ON, invalid, restored) explicit. Both use
`run_repeat()`, which reports the number of armed timers and the number of
transmitted commands separately: `run_repeat_timer()` returns -1 for "no
command", "two commands" and "one command" alike, so the both-invalid cases
assert zero armed timers and zero commands explicitly.

`shared_repeat_resume()` reconciles a running timer with the aggregate demand
instead of returning early when one exists: a timer left over from a channel
that has since been invalidated is replaced, which is what keeps the command
consistent after recovery.

## Voltage gate (F03, F03.1)

The CHT8305 is specified from 2.5 V only: SENSYLINK, *CHT8305 Digital Humidity
and Temperature Sensor*, Oct. 2017 Rev. 1.1, recommended operating conditions
`VCC 2.5 .. 5.0 V` (the feature list quotes 2.5 .. 5.5 V; the electrical
characteristics use 5.0 V as the maximum). `src/app_sensor.c` samples the supply
before the sensor is touched and refuses to work below
`SENSOR_UNDERVOLTAGE_MV` (2600 mV = datasheet minimum + 100 mV).

Both thresholds are **experimental** (F03.1): the supply topology and the ADC
error are unknown, and the normal power source is two NiMH cells, nominal
2400 mV - a level below the 2700 mV recovery point, so these numbers may keep
the sensor inactive for much of the discharge cycle. That is a known limitation
of the thresholds, not a property of the battery, and no NiMH compatibility is
claimed; `docs/VALIDATION.md` lists the measurements that would settle it. The
datasheet minimum itself is not experimental and must not be lowered.

The gate is evaluated in two places, and it is the same latch:

- `app_sensor_init()` - the call `src/app_main.c` makes at startup. Below the
  trip point it returns `SENSOR_ERROR` without scanning, addressing or
  configuring the sensor at all, so a node that boots on a discharged pack never
  powers the measurement path. `SENSOR_ERROR` there means "not attempted".
- `app_sensor_measurement()` - every acquisition. A refusal invalidates at once
  instead of waiting for `SENSOR_FAILURE_LIMIT` (3), which stays what it is, an
  I2C error budget; it sets `inited` false so recovery starts from one
  reinitialisation, and returns before any I2C access. Validity comes back only
  above `SENSOR_RECOVERY_MV` (2700 mV, 100 mV of hysteresis) *and* only after a
  successful acquisition, so an oscillating supply cannot re-enable the sensor.

A recovery acquisition reads the ADC twice (once in `app_sensor_measurement()`,
once in `app_sensor_init()`); the second sample is the price of gating
initialisation itself. Every other acquisition reads it once.

The measured quantity is `drv_get_adc_data()`, the same value the battery
attribute and the SDK's own `BATTERY_SAFETY_THRESHOLD` (2200 mV) protection use;
that protection is untouched. On the TLSR8258 the function is VBAT mode:
`ADC_VREF_1P2V` reference, 14-bit result, input pre-scaled by 8,
`adc_vol_mv = code * 8 * vref >> 13`, i.e. about 1.2 mV per step from 1175 mV
nominal, trimmed at boot from the flash calibration. The gate costs one sample
(about 0.7 ms at the 23 kHz sample rate) per acquisition; the main loop already
calls the same function every 200 ms.

Not implemented, deliberately:

- the sensor's own supply-voltage register (`0x04`, enabled by `VCCEN` bit 2 of
  the config register). It would measure the right node, but the public datasheet
  does not document its scale or accuracy, the current config leaves `VCCEN` at
  0, and it would add a second measurement path with no demonstrated benefit;
- `VCCS` (config bit 11), which is a `VCC > 2.8 V` status bit, too coarse and
  too high to implement a 2.5 V limit;
- any form of battery chemistry detection, with the thresholds above kept as the
  single place that would change.

Tests: `supply_cases()` in `tests/sensor/sensor_test.c`, 18 cases plus five
BLOCKED rows. The supply is one integer in `tests/mock/stub.c`
(`g_stub.adc_mv`, 3300 mV by default), counted in `g_stub.n_adc` so a case can
assert that a refused acquisition costs exactly one sample and no I2C traffic.
Covered: the startup call of `src/app_main.c` below the trip point, at a healthy
supply, refused and then recovered; one mV below/at/above the trip point; a drop
after a valid acquisition; persistent undervoltage with and without a responding
device; oscillation between the trip and recovery levels; the recovery boundary;
failed and successful acquisitions after recovery; offset writes while gated; the
On/Off hold; and the unchanged I2C failure recovery.

## Mock limitations

- Reporting: no sleep or poll jitter, no retransmission, no APS fragmentation,
  no NV persistence; one endpoint, at most two attributes per cluster, int16
  attributes only, a binding is a boolean. The command status is captured but
  the production code discards it -- that is what the failed-transmission case
  records.
- I2C: a register responder with NAK budgets for reads and writes. No bus
  timing, clock stretching, arbitration, address NAK or electrical faults.
- ZCL attribute layer: `zcl_setAttrVal()` records the value; there is no
  attribute table, discovery, reporting engine or coordinator.
- On/Off control: the APS group table is empty and the binding table is a
  two-slot stub the test fills; commands are captured at
  `zcl_onOff_on/off/toggle()`, so no frame, address resolution or timer
  expiry is modelled. `TL_ZB_TIMER_SCHEDULE()` only counts.
- No ADC model: `drv_get_adc_data()` returns one integer (`g_stub.adc_mv`).
  The reference, the pre-scaling, the calibration trim, the noise and the drop
  under load of the real converter are not simulated, so no case in this suite
  says anything about the accuracy of the gate.
- Delays are counted, not taken; time in the reporting suite is simulated
  milliseconds, not wall clock.

## Blocked

| Case | Reason |
|---|---|
| how Zigbee2MQTT renders 0x8000/0xFFFF | needs a running coordinator; ZCL defines both as invalid, the converter behaviour is not verifiable here |
| CHT8305 `VCC` versus the node `drv_get_adc_data()` measures | the supply topology is not documented; `VOLTAGE_DETECT_PIN` only names a GPIO, and the 8258 VBAT path cannot be verified without hardware |
| ADC accuracy on the supply node | the reference is factory-trimmed and the error of the VBAT path is unspecified; needs a calibrated supply sweep |
| cost of the extra ADC sample | about 0.7 ms and one SAR conversion per acquisition; needs a current measurement |
| behaviour at a real 2.2 .. 2.5 V supply | needs bench validation of the sensor output and of the MCU protection at `BATTERY_SAFETY_THRESHOLD` |
| operation across the NiMH discharge cycle | the normal power source is two NiMH cells, nominal 2400 mV, mostly below the recovery level; needs the sweep in `docs/VALIDATION.md` |
| `minInterval` `0xFFFF` with `maxInterval` 0 | normalised by the ZCL parser before the reporting table |

No physical behaviour is claimed anywhere in these tests.
