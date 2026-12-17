# Battery estimation - F06.0 investigation

**Status: investigation only.** No production code, test, ADC calibration or
protection threshold was changed, and nothing was built, flashed or committed.
This file records the audit of the existing algorithm, the reference material it
was compared against, the candidate implementations and the measurements that
are still missing. It does not start F06.

Scope note: the orchestrator moved F06 ahead of F04. F04, F05 and F07 and later
are unaffected and keep their original scope in `docs/ROADMAP.md`.

## 1. What the firmware does today

| Item | Location | Value |
|---|---|---|
| Level function | `src/app_battery.c:7-17` | `get_battery_level(uint16_t mv)` |
| Lower anchor | `src/include/app_battery.h:5` | `MIN_VBAT_MV` = `BATTERY_SAFETY_THRESHOLD` = 2200 mV |
| Upper anchor | `src/include/app_battery.h:4` | `MAX_VBAT_MV` = 3100 mV |
| Sampled quantity | `batteryCb()` | `drv_get_adc_data()`, VBAT mode, 14 bit |
| Publication | `batteryCb()` | `0x0020` = `mv / 100`, `0x0021` = level, both `ZCL_UINT8` |
| Cadence | `src/app_main.c:166-172` | once at init, then every `BATTERY_TIMER_INTERVAL` = 2 h |
| Reporting | `src/include/app_cfg.h:46-47` | min 3600 s, max 21600 s, reportable change 0 |

The arithmetic is:

```c
battery_level = (battery_mv - 2200) / ((3100 - 2200) / 0xC8);
```

`MAX_VBAT_MV - MIN_VBAT_MV` is 900 mV and the ZCL attribute has 0xC8 = 200
half-percent steps, so the intended step is 4.5 mV. The divisor is an integer
expression, so 900 / 200 evaluates to **4** at compile time.

### 1.1 The integer-division defect

Two things are wrong, and only together do they matter:

1. The divisor is truncated. 900 / 200 = 4.5, truncation gives 4. The runtime
   step is therefore 4 mV, not the 4.5 mV the two anchors describe: the map is
   **12.5 % steeper** than declared, and the level is `(mv - 2200) / 36` units
   too high everywhere above the lower anchor - 22 units from the slope, 23 at
   3000 mV once both maps truncate, that is **+11.1 to +11.5 percentage
   points**, just before the clamp starts hiding it.
2. The upper anchor is declared but never used. Because the level is clamped at
   0xC8, the scale reaches 100 % at `2200 + 200 * 4 = 3000 mV`, not at 3100 mV.
   The 3000-3100 mV band is not mapped at all: it is collapsed into an
   infinitely wide "full" plateau.

The truncation is at compile time, not at run time - the generated code divides
by a constant 4, so the defect is invisible in a debugger and in the source
review of the expression alone. `MAX_VBAT_MV` is a constant that documents an
endpoint the code does not implement.

### 1.2 Premature saturation, quantified

| ADC voltage | Level (0..200) | As sent (%) | Corrected map (0..200) | Corrected (%) | Error (points) |
|---|---|---|---|---|---|
| 2200 | 0 | 0.0 | 0 | 0.0 | 0.0 |
| 2300 | 25 | 12.5 | 22 | 11.0 | +1.5 |
| 2400 | 50 | 25.0 | 44 | 22.0 | +3.0 |
| 2500 | 75 | 37.5 | 66 | 33.0 | +4.5 |
| 2600 | 100 | 50.0 | 88 | 44.0 | +6.0 |
| 2700 | 125 | 62.5 | 111 | 55.5 | +7.0 |
| 2800 | 150 | 75.0 | 133 | 66.5 | +8.5 |
| 2899 | 174 | 87.0 | 155 | 77.5 | +9.5 |
| 3000 | 200 | 100.0 | 177 | 88.5 | +11.5 |
| 3050 | 200 | 100.0 | 188 | 94.0 | +6.0 |
| 3100 | 200 | 100.0 | 200 | 100.0 | 0.0 |

"Corrected map" is the same anchor pair computed exactly: `(mv - 2200) * 200 / 900`.

### 1.3 Bounds and overflow

| Property | Result |
|---|---|
| Underflow below the lower anchor | Safe: `if (battery_mv > MIN_VBAT_MV)` guards the subtraction. `battery_mv` is `uint16_t`, so the guard is load-bearing - see 3.2, where a sibling project without it reports 100 % at 1.5 V. |
| Overflow of the result | None: `battery_level` is `uint16_t`, the largest possible value is (65535 - 2200) / 4 = 15833, clamped to 200. |
| Division by zero | Cannot happen at run time (the divisor is a constant), but the expression is only correct when `(MAX - MIN) % 0xC8 == 0`. 900 % 200 = 100, so this pair violates an invariant nobody wrote down. A future edit of either anchor changes the step silently. |
| Sign | None: unsigned throughout, and the guard keeps the operand positive. |
| Clamp | Upper only. There is no lower clamp, which is fine given the guard. |

### 1.4 Monotonicity and resolution

`(mv - MIN) / 4` is integer division of a non-negative operand, so it is weakly
monotone; the existing host test already sweeps 2000..4200 mV and confirms it.
Because the slope is 1 unit per 4 mV, one 1 mV change can never skip a level, and
the map is flat inside each 4 mV bin. Two resolution facts bound any replacement:

- The ADC step is about **1.172 mV** (`(code * 8 * 1200) >> 13`,
  `tl_zigbee_sdk/platform/chip_8258/adc.c:505`, prescaler 1/8, VREF 1.2 V,
  trimmed at boot). One 4 mV level unit is therefore about 3.4 ADC counts, so
  the map is coarser than the measurement. That is a deliberate consequence of a
  0..200 attribute over a 900 mV span and is not a defect.
- The SDK's `adc_sample_and_get_result()` already sorts 8 samples and averages
  the middle 4, so `drv_get_adc_data()` is not a single raw conversion.

### 1.5 Zigbee half-percent encoding

The attribute is correct in form. ZCL `0x0021` is a `uint8` where `0x00`-`0xC8`
is 0-100 % in 0.5 % steps and `0xFF` is invalid; the function returns 0-200,
never 0xFF, and Zigbee2MQTT halves it for display. Two consequences:

- Every raw unit is 0.5 percentage points. The +11.1 to +11.5 point error above
  is 22-23 raw units, which no consumer can be expected to correct for.
- The value is a *percentage of the declared span*, not of the battery. It is
  meaningful only if the anchors are.

### 1.6 Two further defects in the same callback

Neither is arithmetic; both are recorded because they make the two published
attributes contradict each other and would confound any future calibration.

1. **Voltage is truncated, percentage is not.** `voltage = mv / 100` discards up
   to 99 mV while `get_battery_level()` uses the full millivolt value. At the
   recorded datum (2899 mV) the device publishes `voltage` = 28 -> Zigbee2MQTT
   shows 2800 mV, which under the same map is 75 %, next to `percentage` = 174 ->
   87 %. The same sample is published twice with a 12 point disagreement. The
   pinned pvvx reference rounds instead: `(average_mv + 50) / 100`
   (`ZigbeeTLc/src/app_main.c:279`), which would publish 2900 mV.
2. **Power-on percentage is 50 %, not 100 %.** `src/app_endpoint_cfg.c:194-195`
   initialises `batteryPercentage = 0x64` = 100 raw = 50.0 %, commented "in
   0,5% units". The sibling project `devbis/z03mmc` uses `0xC8` = 100 % in the
   same structure. `batteryVoltage = 30` (3000 mV) is the other power-on value;
   ZCL defines `0xFF` as "invalid" and neither attribute uses it.

Both belong to F04 (reporting/attribute conformance) or to a dedicated decision,
not to F06. Fixing the voltage rounding changes a published attribute, so it
needs its own review; it is listed here only as evidence and is **not**
recommended for F06.

## 2. The recorded field observation

Hardware: board `0x15`, TLSR8258, CHT8305. Firmware: the original Slacky
v1.0.10. Cells: two freshly charged IKEA LADDA AAA NiMH 700 mAh.

| Quantity | Value | Source |
|---|---|---|
| Cell 1 | 1448 mV | DMM |
| Cell 2 | 1451 mV | DMM |
| Pack | 2899 mV | DMM |
| `voltage` attribute | 2800 mV | Zigbee2MQTT |
| `percentage` attribute | 87 % | Zigbee2MQTT |

What this is worth, and what it is not:

- **It is consistent with an accurate ADC.** Zigbee2MQTT publishes the halved
  attribute unrounded (`percentage / 2`, then `precisionRound(percentage, 2)`,
  `fromZigbee.ts:441-443`), so 87.0 % means raw 174 and 86.5 % means raw 173;
  an integer display of "87 %" cannot separate the two. Under the current
  arithmetic that is 2892-2899 mV, or 2896-2899 mV if the raw value was 174. The
  DMM value 2899 mV maps to exactly `(2899 - 2200) / 4 = 174.75 -> 174`, so the
  observation needs no correction at all: any ADC error is below one 4 mV
  quantisation step at this voltage and temperature.
- **It is not calibration.** One sample, one voltage, one temperature, one
  board. It says nothing about 2200-2600 mV, about the ADC reference drift, or
  about the node actually measured (see `docs/VALIDATION.md`, question 1).
- **The 3100 mV first report is not evidence and is not used here.** The leading
  explanation is a retained value in the coordinator: if this node ran on
  alkaline cells before, its last alkaline voltage can still be stored and
  displayed. The alternative is a genuinely higher voltage immediately off the
  charger, which a NiMH cell does show while its surface charge relaxes; that
  path would require the ADC to have read 3100-3199 mV. The power-on default
  (3000 mV) explains neither. The record cannot separate the two, so nothing is
  inferred from the value in either direction.
- **ADC accuracy near the thresholds is unverified.** 2899 mV is 700 mV above
  the protection threshold. Nothing here constrains the error where it matters.

## 3. Reference implementations

### 3.1 pvvx ZigbeeTLc, pinned

Pinned to release `v0.1.4.1`, commit `893547711db9e1405f069792637c253f64a3c33d`
(the latest release at the time of writing). The repository contains no pin of
its own for this project, so this is the pin this document uses; every claim
below names a file and a line so it can be re-checked against a different tag.

| Aspect | pvvx ZigbeeTLc v0.1.4.1 | Slacky v1.0.10 |
|---|---|---|
| Level expression | `(average_mv - 2200) / 4`, clamped to 200 (`src/battery.c:65-68`) | `(mv - 2200) / ((3100 - 2200) / 0xC8)` |
| Anchors | lower 2200 mV implicit, upper **implicitly 3000 mV** - no `MAX` constant exists | lower 2200, upper 3100 declared |
| Step | 4 mV per half-percent, intended | 4 mV per half-percent, arrived at by truncation |
| Full scale | 3000 mV, and that is what the code says it is | 3000 mV, while the header says 3100 |
| Below the lower anchor | `else battery_level = 0` | guard on the subtraction |
| Smoothing | leaky 512-sample accumulator of `average_mv`, a first-order lag with a 512-call time constant (`BAT_AVERAGE_COUNT_SHL 9`), plus middle-4-of-8 per read | middle-4-of-8 per read only (from the SDK) |
| `voltage` attribute | rounded, `(average_mv + 50) / 100` | truncated, `mv / 100` |
| ADC conversion | own `adc_drv.c`: `(sum4 * 1175) >> 12`, about 1.147 mV/LSB, fixed 1175 mV reference | SDK `adc_sample_and_get_result()`, about 1.172 mV/LSB, flash-trimmed reference |
| Shutdown | 2200 mV at startup, 2000 mV afterwards | `voltage_detect()` at 2200 mV |

Three conclusions follow.

1. **The defect is Slacky's alone, and it is a consistency defect.** Below
   3000 mV the two implementations produce *identical* numbers. pvvx is not more
   accurate; it is *self-consistent*, because it never claims an endpoint its
   arithmetic cannot reach. Slacky's author computed the divisor from a `MAX`
   constant that pvvx does not have, and the integer division silently changed
   the scale while the constant stayed.
2. **The missing piece is smoothing, not shape.** pvvx justifies its numbers
   with a 512-call average and notes that the battery is measured under a 4-5 mA
   load (`ZigbeeTLc` issue #37). At Slacky's two-hour cadence a 512-call average
   would take 43 days to settle, so that mechanism cannot be copied; only a
   per-call average makes sense here, and the SDK already does one.
3. **The divisor 4 is a family idiom, not a calculation.** It encodes "2.2 V is
   empty, 3.0 V is full, in 4 mV steps" for a single 3 V-class cell. Both pvvx
   and `devbis/z03mmc` hard-code it. For a two-cell NiMH pack the same 4 mV
   step spans a different physical range, which is the substance of section 4.

### 3.2 devbis/z03mmc

`src/device.c:210-213` at commit `b1b0bc0`:

```c
converted_voltage = (u8)(voltage / 100);
percentage = ((voltage - BATTERY_SAFETY_THRESHOLD) / 4);
if (percentage > 0xc8) percentage = 0xc8;
```

Same `/4` idiom, and one instructive difference: there is **no lower guard**.
`voltage` is `u16`, so `1500 - 2200` wraps to 65036, the division yields 16259,
and the clamp turns it into 200 - the device reports **100 % at 1.5 V**. Slacky's
`if (battery_mv > MIN_VBAT_MV)` guard prevents exactly this. Any F06 rewrite must
keep the guard; it is the one part of the existing function that is unambiguously
correct and load-bearing.

### 3.3 Zigbee2MQTT converters

`Koenkk/zigbee-herdsman-converters`, `src/lib/utils.ts:298-327` at commit
`b4e2767`. `batteryVoltageToPercentage()` offers a generic linear mode
(`{min, max}`), one rational fit (`3V_1500_2800`: `235 - 370000 / (v + 1)`) and
one piecewise-linear curve, `3V_2100`:

| Voltage | Percentage | Slope in the segment |
|---|---|---|
| < 2100 mV | 0 | - |
| 2100-2440 | 0 -> 6 | 6 / 340 mV |
| 2440-2740 | 6 -> 18 | 12 / 300 mV |
| 2740-2900 | 18 -> 42 | 24 / 160 mV |
| 2900-3000 | 42 -> 100 | 58 / 100 mV |
| >= 3000 mV | 100 | - |

This is the most sophisticated curve found in the ecosystem, and it shows why
converter-side curves are not a substitute for a correct device-side one: the
breakpoints are spaced 100-340 mV apart and the input is the *truncated*
`voltage` attribute, so the curve's resolution is 100 mV while the firmware
holds 1.17 mV samples. It is also a single-3 V-cell curve; applied to a 2.4-2.9 V
NiMH pack it does not saturate at all - it reports 5-42 % for a fully charged
pack. It cannot be reused here, and depending on it would be an external
dependency, which the constraints forbid.

### 3.4 What the survey did not find

No firmware in this family - pvvx, devbis, or this tree - carries a chemistry
model on the device. Every one derives a percentage from a single voltage sample
with either a constant step or a short table, and the only smoothing found is
pvvx's rolling average. There is no on-device Coulomb counter, no
temperature-compensated curve and no chemistry detection to copy or cite.

## 4. NiMH discharge characteristics

### 4.1 What the datasheets say

| Source | Statement |
|---|---|
| Panasonic HR-4UTGA (eneloop AAA, 750/800 mAh) | Curves given only at 160, 800 and 1600 mA, 25 C, end voltage 1.0 V. Internal impedance about 40 mOhm at 1 kHz. **No sub-0.1C curve is published.** |
| Energizer, *NiMH Handbook and Application Manual* v2.2 | "The initial drop from an open-circuit voltage of approximately 1.4 volts to the 1.2 volt plateau occurs rapidly." "There is no significant effect on the shape of the discharge curves for rates under 1C." "The IR of fresh, fully charged NiMH batteries is typically less than 50 milliohms ... stays relatively constant until near end of life where it will rise sharply." Rated capacity is defined at the 5-hour rate (0.2C). |
| Energizer, same document | "Small variations from room temperature (+/- 10 C) do not appreciably affect the nickel-metal hydride battery voltage profile. However major excursions, especially lower temperatures, will reduce the mid-point voltage while maintaining the general shape." Capacity derating is significant below 0 C. |
| Battery University BU-203 | "20 percent self-discharge in the first 24 hours after charge and 10 percent per month thereafter." Low-self-discharge cells reduce this by roughly a factor of six; an eneloop retains about 85 % after one year. |
| Battery University BU-903 | "While voltage-based SoC works reasonably well for a lead acid battery that has rested, the flat discharge curve of nickel- and lithium-based batteries renders the voltage method impracticable." Also: an accurate reading needs "at least four hours" at open circuit. |

### 4.2 The load this device actually applies

The load is *not* measured in this repository, and no repository document states
it. The nearest published figure for a comparable TLSR825x Zigbee node is
14-25 uA average for ZigbeeTLc, quoted by pvvx in issue #37. Against a 700 mAh
cell that is of order 0.00003C - three to four orders of magnitude below the
lowest datasheet curve (0.2C = 140 mA for a 700 mAh cell).

This has three consequences that decide the whole question:

1. **The pack is effectively at open circuit.** At 20 uA there is no meaningful
   IR drop: even a deliberately pessimistic 100 mOhm per cell and a 20 mA
   transmit pulse give about 4 mV of sag across the pack, which is one level
   unit. The measured voltage is therefore close to the rested open-circuit
   voltage, and the residual error is dominated by the *time since the last
   transmit*, not by the load.
2. **Recovery is a solved problem only by accident.** BU-903 wants four hours of
   rest for an accurate OCV reading. At a two-hour sampling period the pack has
   usually had two hours of rest but not four, and the sample is taken while the
   MCU is awake. The recovery that matters is the relaxation of the previous
   transmit pulse, which is milliseconds to seconds, so in practice the sample is
   an OCV sample to within a few millivolts - but this is an argument, not a
   measurement.
3. **A real discharge takes years.** At 20 uA the load removes about 14.6 mAh
   per month; a low-self-discharge cell loses about 2 % of 700 mAh, that is
   about 14 mAh, in the same period (BU-203: 10 %/month for ordinary NiMH,
   reduced by roughly six for low-self-discharge cells). The two terms are
   comparable, so a pack lasts of order two years and neither can be ignored. A
   characterisation run at the real load would therefore take longer than the
   period it is meant to predict. Any measured curve has to be produced at an
   accelerated rate - and an accelerated curve gives capacity and shape, but
   *not* the anchors, because the plateau sits lower at higher rates. The
   anchors need a separate rest-based OCV-versus-depth-of-discharge experiment
   (section 7).

### 4.3 Why the voltage carries so little information

The plateau is the problem. Energizer puts the plateau at about 1.2 V per cell
for most of the discharge and the knee at the end; Panasonic's lowest published
curve (0.2C) shows the same shape. Across the middle of the discharge the
terminal voltage moves by a few tens of millivolts per cell while the remaining
charge changes by tens of percent, and the voltage also depends on temperature,
on the previous load, on cell age and on cell-to-cell imbalance inside a
two-cell pack. The manufacturer that publishes the curves states the conclusion
outright: "the flatness of the voltage plateau under normal discharge rates ...
voltage sensing cannot be used to accurately determine state-of-charge", and
"the only form of state-of-charge sensing found to consistently give reasonable
results is coulometry".

Coulometry is excluded by the constraints, and it would need a sense resistor or
a stable current model, which this hardware does not have. The honest conclusion
is therefore: **a voltage-based estimator on this hardware can indicate "full",
"middle" and "empty"; it cannot report state of charge.** That is a property of
the chemistry and the hardware, not of the algorithm, and no amount of curve
fitting changes it. It is also the reason the "simplest justified
implementation" question has a short answer (section 6).

### 4.4 Remaining capacity versus remaining usable runtime

Four thresholds exist on this device and they do not coincide:

| Threshold | Value | Consequence | Evidence |
|---|---|---|---|
| CHT8305 datasheet minimum | 2500 mV | measurement below it is unspecified and must not be published | `src/include/app_sensor.h:51` |
| Sensor gate trip | 2600 mV | temperature and humidity are invalidated; the radio keeps working | `src/include/app_sensor.h:52`, experimental |
| Sensor gate release | 2700 mV | sensor validity can return, with hysteresis | `src/include/app_sensor.h:56`, experimental |
| MCU protection | 2200 mV | `voltage_detect()` resets or deep-sleeps the node | SDK `drv_hw.c:160`, 5 samples within 1 s |

So there are two different "zeroes":

- **0 % of capacity** is at or below 2200 mV, which is also where the node dies.
  The current map's zero and the brown-out point are the same number, so the
  last few percent are reported from a node that is about to reset.
- **0 % of usable runtime for this product** is at 2600 mV, where the sensor
  stops producing valid measurements and the device is reduced to a battery
  voltage transmitter. The pack can sit between 2600 and 2200 mV for hours; how
  long is precisely what measurement 9 in section 7 would establish.

The gap is visible in the numbers. A freshly charged pack reports 87 % today and
77.5 % with the corrected map; at the moment the sensor gate latches, the pack
still reports 50 % today and 44 % corrected, next to an invalid temperature. A
user reading "44 %" beside `0x8000` is looking at the single most misleading
output of the whole scheme. Whether the percentage should be anchored to
*capacity* or to *usable runtime* is a product decision that cannot be taken
without the section 7 data - and it cannot be taken by a linear map at all,
because the two ranges have different lengths.

## 5. Candidates

Accuracy below is split deliberately: "anchor accuracy" is agreement with the
declared endpoints and is testable on the host; "SoC meaning" is what the number
tells a user about the cells, and it is bounded by section 4.3 for every
candidate.

| # | Candidate | Anchor accuracy | SoC meaning | CPU | Flash | Config / data needed | NiMH | Alkaline |
|---|---|---|---|---|---|---|---|---|
| A | Current: `(mv-2200)/4`, clamp 200 | Fails by up to +11.5 points, saturates 100 mV early | Same as B, plus a systematic bias | 1 sub, 1 shift, 1 cmp | ~20 B | none | reads 87 % fresh | 3.0 V+ reads 100 % |
| B | Corrected linear, anchors 2200/3100, exact integer scale | Exact by construction | "percent of a 2200-3100 mV window"; ~78 % for a fresh NiMH pack | 1 mul, 1 div-by-constant (or mul+shift) | +10-40 B, measure | none | never reaches 100 % | 100 % over most of its life |
| C | Linear with NiMH-specific anchors, e.g. 2200/2800 | Exact, but the anchors would be invented | Marginally better for NiMH, worse for alkaline | as B | as B | measured OCV curve - **not available** | 100 % fresh | saturates early |
| D | Piecewise linear over a published curve | Exact against the table | Better shape than B, but the same plateau ambiguity | 2-4 compares per segment | 100-250 B for 3-5 segments | a curve for *these* cells at *this* load - **not available** | depends entirely on the table | depends entirely on the table |
| E | pvvx behaviour: 2200/3000, `/4`, plus rolling average | Exact | Same as B over its own shorter window | as A | as A | none | 100 % at 3.0 V | 100 % above 3.0 V |
| F | Firmware publishes voltage only; the converter applies the curve | n/a | Best possible in principle | 0 | minus the function | a converter change and an external dependency | - | - |
| G | Coulomb counting, Kalman filter, chemistry detection | n/a | The only method that would work per Energizer | far higher | far higher | current sense hardware; persistent state | - | - |

Notes on the rejections:

- **C, D are rejected for now, not forever.** Both need a curve that does not
  exist for a 700 mAh LADDA AAA at 20 uA. Producing one means inventing
  coefficients, which the constraints forbid and which section 4.3 shows would
  buy very little.
- **E is not different from B where it matters.** It is B over a shorter window;
  choosing it means declaring 3000 mV as full scale, which contradicts the
  existing header and would silently change the alkaline behaviour.
- **F is architecturally the cleanest and is excluded.** It moves the decision to
  a converter, i.e. an external dependency, and it removes an attribute the
  device already reports. It is recorded because a future phase might revisit it.
- **G is excluded by the constraints** and by the hardware: there is no current
  sense path, and `drv_get_adc_data()` measures a voltage, not a charge flow.
- **One thing no candidate can fix:** the two-hour sampling and the 1-6 h
  reporting window mean the published number is always stale relative to the
  cells. That is F04/F05 territory.

Cost figures are estimates from the shape of the expression, not measurements.
The F03 gate cost 80 bytes of flash (155,300 -> 155,380), which is the right
order of magnitude for scale: a few instructions, not a library routine. **The
implementation must confirm with the map file that no division helper gets
linked in**; if one does, the fixed-point form in 6.1 avoids it.

## 6. Recommendation

**Fix the arithmetic now. Defer chemistry-specific estimation until measured
discharge data exists.** Implementation of either is *not* part of F06.0 and has
not been started.

### 6.1 What to change (proposed, not implemented)

```c
/* 2200 mV -> 0 %, 3100 mV -> 100 %, exact: no truncation of the scale. */
static uint8_t get_battery_level(uint16_t battery_mv) {
    uint32_t span, level;

    if (battery_mv <= MIN_VBAT_MV)
        return 0;                       /* keep the guard: see devbis/z03mmc */

    span  = (uint32_t)(battery_mv - MIN_VBAT_MV) * 0xC8;
    level = span / (MAX_VBAT_MV - MIN_VBAT_MV);
    return (uint8_t)(level > 0xC8 ? 0xC8 : level);
}
```

`(mv - 2200) * 200 / 900` reduces to `2 * (mv - 2200) / 9`, so the operand stays
below 1800 and the whole computation fits in 16 bits if desired. If the map file
shows a division helper, the equivalent shift form is
`level = ((mv - 2200) * 14564) >> 16`, which is **bit-exact** over the whole
2200-3100 mV range (14564 = round(200 * 65536 / 900); largest product 900 *
14564 = 13,107,600, well inside 2^31). Both were checked exhaustively over
0-5000 mV in preparing this document; the shift form matches the exact rational
form for every input in 0-900 mV of span.

Why this and not a curve:

- It removes the defect by construction rather than by calibration: the anchors
  in the header become the anchors in the code, and the invariant "no truncation
  of the scale" becomes testable.
- It is the same map pvvx and devbis implement, extended to the endpoint this
  header already declares. No new concept, no new data, no new configuration.
- It makes the *documented* limitation honest: a fresh 2-cell NiMH pack reports
  about 78 %, not 100 %. That number is a consequence of keeping alkaline
  compatibility (a 2-cell alkaline pack must still reach 100 %), and it should be
  stated in the header rather than papered over with a guessed NiMH anchor.
- Anything more sophisticated would encode assumptions that section 4.3 says are
  worth only a few points, against an underlying uncertainty of tens of points.

### 6.2 Chemistry-specific estimation: defer

Defer it, on four independent grounds:

1. **No data.** No discharge curve exists for a 700 mAh LADDA AAA at 20 uA, and
   the manufacturer publishes none. Every candidate curve would be an invented
   coefficient.
2. **No discriminator.** Chemistry detection is excluded, and no attribute, pin
   or configuration bit distinguishes NiMH from alkaline. A single curve must
   therefore serve both, which caps what a curve can buy.
3. **The measured window is dominated by other effects.** The plateau, the rest
   time, the temperature and the cell imbalance each move the voltage by more
   than the difference between candidates B and D.
4. **The F03 gate truncates the tail anyway.** The interesting part of a NiMH
   curve is exactly the 2200-2600 mV region, where the sensor is already latched
   off and the MCU is about to reset.

What F06 still delivers if this recommendation is taken: a model that is
documented (section 1 and 6.1), justified (section 4), tested (section 8) and
consistent with its own declared anchors - which is the substance of the F06
acceptance criterion "model-based battery percentage instead of linear mapping;
document the curve and its assumptions". The open question for the orchestrator
is only whether "model-based" requires more than one segment; this document
argues it does not, until the section 7 data exists.

### 6.3 Explicitly not recommended

- Changing `MIN_VBAT_MV` to gain NiMH resolution. It is `BATTERY_SAFETY_THRESHOLD`;
  moving it would misstate where the node dies.
- Lowering the F03 gate to make the percentage look better. Out of scope and
  forbidden by `AGENTS.md`.
- Changing the `voltage` attribute rounding to match pvvx (section 1.6). It is a
  real inconsistency but it changes a published attribute and belongs to F04.
- Averaging across calls, as pvvx does. At a two-hour cadence it settles in weeks
  and adds state for no benefit.
- Any persistent state, chemistry flag or new attribute.

## 7. Remaining uncertainties and the measurements that would close them

Nothing below has been measured. Each row names the experiment and which firmware
image is needed - the rule from `docs/VALIDATION.md` applies unchanged: sensor
characterisation on an ungated build, protection validation on the F03 build.

| # | Unknown | Measurement | Build | Why it matters |
|---|---|---|---|---|
| 1 | Which node `drv_get_adc_data()` measures | DMM at the cells and at CHT8305 `VCC` simultaneously | any | if not the pack, every anchor is meaningless (VAL_ID Q1) |
| 2 | ADC error at 2200-2600 mV | DMM against `voltage_raw` in a `DEBUG_BATTERY_EN` build, at 2600/2500/2400/2300/2200 mV | ungated + F03 | the 100 mV margin absorbs error only while it stays below 100 mV |
| 3 | ADC repeatability | 30 consecutive samples at a fixed supply, record min/max/spread | measurement build | sets how many units the level can dither by |
| 4 | Real average load | current measurement over a full reporting cycle, radio on | any | decides whether the pack is at OCV or under load |
| 5 | OCV versus depth of discharge for *these* cells | discharge at 0.1C to a known depth, rest 4 h, measure OCV; repeat at 100/80/60/40/20/10/0 % | bench, no node | the only data that could justify anchors (C) or a curve (D) |
| 6 | Shape and capacity at an accelerated rate | full discharge at 0.05C and 0.2C, 20 C | bench, no node | separates knee sharpness from plateau level |
| 7 | Temperature dependence of the anchors | repeat 5 and 2 at 5 C, 20 C, 35 C | bench | Energizer allows +/-10 C to be ignored, not 0 C |
| 8 | Cell-to-cell imbalance | per-cell DMM logging through one discharge in the holder | any | one cell reaching the knee first shifts the pack 100 mV |
| 9 | Where the gate actually trips on a discharge | run a real pack down, log `voltage` and validity transitions | F03 | converts 2600/2700 mV from placeholder to measured |
| 10 | Self-discharge of the actual cells | charged pack, open circuit, weekly DMM for 8 weeks | bench | decides whether 2899 mV means "fresh" or "a month old" |
| 11 | Whether 0 % should mean capacity or usable runtime | product decision informed by 5 and 9 | - | section 4.4; cannot be settled by arithmetic |

Until rows 1, 2, 4 and 5 exist, no anchor pair other than the declared
2200/3100 window can be defended, and no chemistry claim may be made.

## 8. Proposed regression tests

Host-side, in `tests/battery/battery_test.c`, following the existing
`PASS`/`XFAIL`/`XPASS`/`FAIL` vocabulary in `tests/README.md`. **Order matters:**
the two current `T_EXPECT_XFAIL` cases must be flipped to `T_EXPECT_PASS` in the
same change that fixes the arithmetic, otherwise `tests/run.sh` reports `XPASS`
and exits 1.

Values below are for the recommended map (`(mv - 2200) * 200 / 900`, guard at
`> 2200`, clamp at 0xC8). They were computed, not guessed.

| Test | Input | Expected |
|---|---|---|
| Lower anchor | 2200 | 0 |
| Guard, one mV below | 2199 | 0 |
| Guard, still truncated | 2201, 2204 | 0 |
| First unit | 2205 | 1 |
| Documented mid-point | 2650 | 100 (exactly 50.0 %) |
| Upper anchor | 3100 | 200 |
| One mV below the anchor | 3099 | 199 |
| Was 100 %, now 88.5 % | 3000 | 177 |
| Clamp | 3101, 4000, 65535 | 200 |
| Recorded datum | 2899 | 155 (77.5 %) - a golden vector, **not** a calibration |
| Zero input | 0 | 0 |

Property tests, which are worth more than the vectors:

1. **Exactness against the declared anchors** - for every mV in 0..65535,
   `level == min(200, (mv - 2200) * 200 / 900)` for `mv > 2200`, else 0. This is
   the test that would have caught the original defect.
2. **No premature saturation** - the first input returning 0xC8 is exactly
   `MAX_VBAT_MV`, and `MAX_VBAT_MV - 1` returns 199. (Replaces the two XFAILs.)
3. **Monotonicity over the whole `uint16_t` domain**, not only 2000..4200, so a
   rewrite cannot introduce a wrap-around.
4. **No cliff** - `level(mv + 1) - level(mv) <= 1` for all mV, which pins the
   slope at or below one unit per millivolt and would catch a wrong divisor in
   either direction.
5. **Range** - the return value is always <= 0xC8 and never 0xFF, so the ZCL
   half-percent contract and the "invalid" encoding are both preserved.
6. **Anchor sanity** - `MIN_VBAT_MV == BATTERY_SAFETY_THRESHOLD`,
   `MAX_VBAT_MV > MIN_VBAT_MV`, and `MIN_VBAT_MV < SENSOR_UNDERVOLTAGE_MV`, so a
   later edit cannot make the map report 0 % above the sensor gate.
7. **Purity** - two identical calls return the same value; the function keeps no
   state and needs no initialisation.
8. **Callback contract, unchanged** - `batteryCb()` still performs exactly two
   `zcl_setAttrVal()` calls, in that order, to `0x0020` and `0x0021` on
   `APP_ENDPOINT1`, publishes below the minimum without skipping either write,
   and keeps `voltage = mv / 100` truncated. Pinning the truncation is
   deliberate: it records the known inconsistency of section 1.6 as a known
   defect rather than letting a rewrite change it by accident.
9. **Negative test for the sibling bug** - at 1500 mV the result is 0, not 200.
   This is the regression that `devbis/z03mmc` would fail.

`tests/run.sh battery` must then report no unexpected result and exit 0.

## 9. Sources

Firmware and reference implementations:

1. pvvx, *ZigbeeTLc*, release v0.1.4.1, commit `8935477` -
   `src/battery.c`, `src/battery.h`, `src/app_main.c`,
   `src/patch_zb_sdk/adc_drv.c`.
   <https://github.com/pvvx/ZigbeeTLc/tree/v0.1.4.1>
2. pvvx, *ZigbeeTLc* issue #37 "Battery life" - 0 % at 2.2 V, measurement under
   a 4-5 mA load, 512-sample rounding, 14-25 uA average consumption.
   <https://github.com/pvvx/ZigbeeTLc/issues/37>
3. devbis, *z03mmc*, commit `b1b0bc0`, `src/device.c:205-218`.
   <https://github.com/devbis/z03mmc/blob/b1b0bc0e2a8326904d31be3cab9812edefebf25c/src/device.c>
4. Koenkk, *zigbee-herdsman-converters*, commit `b4e2767`,
   `src/lib/utils.ts:298-327` (`batteryVoltageToPercentage`, option `3V_2100`),
   `src/lib/types.ts` (`BatteryNonLinearVoltage`) and
   `src/converters/fromZigbee.ts:434-443` (half-percent division, no rounding).
   <https://github.com/Koenkk/zigbee-herdsman-converters/blob/b4e2767fa047773d9bbc071c21c955e92777c8c5/src/lib/utils.ts>
5. In-tree SDK: `tl_zigbee_sdk/platform/chip_8258/adc.c` (middle-4-of-8 average,
   `(code * pre_scale * vref) >> 13`), `tl_zigbee_sdk/proj/drivers/drv_adc.c`,
   `tl_zigbee_sdk/proj/drivers/drv_hw.c:152-182` (`voltage_detect`,
   `BATTERY_SAFETY_THRESHOLD`), `tl_zigbee_sdk/proj/drivers/drv_hw.h:27`.

Cell data:

6. Panasonic, *Nickel Metal Hydride Battery HR-4UTGA* datasheet (eneloop AAA,
   750/800 mAh): capacity at 160 mA to 1.0 V, discharge curves at 160/800/1600 mA
   at 25 C, internal impedance about 40 mOhm.
   <https://eneloop101.com/wp-content/uploads/2017/02/HR-4UTGA.pdf>
7. Energizer, *Nickel Metal Hydride Handbook and Application Manual*, version
   NiMH02.01/2.2: discharge profile and plateau, rate and temperature effects,
   internal resistance, self-discharge, and the statement that voltage sensing
   cannot determine state of charge and that only coulometry gives reasonable
   results.
   <https://data.energizer.com/wp-content/uploads/2020/11/nimhhandbook_ver2-2.pdf>
8. Battery University, *BU-203: Nickel-based Batteries*: self-discharge figures,
   low-self-discharge comparison, coulombic efficiency.
   <https://www.batteryuniversity.com/article/bu-203-nickel-based-batteries/>
9. Battery University, *BU-903: How to Measure State-of-Charge*: flat discharge
   curves of nickel-based cells make the voltage method impracticable; four hours
   of rest are needed for an OCV reading.
   <https://www.batteryuniversity.com/article/bu-903-how-to-measure-state-of-charge/>
10. HKJ / Lygte-Info, *Test of Ladda AAA 750 mAh (Green-Silver)* - the nearest
    published test of an IKEA AAA NiMH cell, and it is the 750 mAh variant, not
    the 700 mAh cells in use here.
    <https://lygte-info.dk/review/batteries2012/Ladda%20AAA%20750mAh%20(Green-Silver)%20UK.html>

Project documents: `docs/VALIDATION.md` (supply sweep, ADC error bound as a bound
and never as calibration), `docs/ROADMAP.md` (F03/F03.1/F03.2 and the phase
gates), `AGENTS.md` (NiMH as a project requirement, NiMH compatibility unproven),
`tests/README.md` (result vocabulary).
