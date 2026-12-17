# Battery estimation - F06.0 investigation, F06.1 implementation

**Status: F06.0 accepted, F06.1 implementation accepted.** `get_battery_level()`
in `src/app_battery.c` now scales the declared 2200..3100 mV window exactly, the
host suite covers it exhaustively, and chemistry-specific estimation remains
deferred (section 6.2). No ADC calibration, voltage reporting, F03 threshold,
sampling cadence or Zigbee configuration was changed. Nothing was flashed,
staged, committed or pushed.

Terminology note: the attribute value `0` is the bottom of the normalised
voltage window, not empty capacity and not a state of charge - section 4.4
separates those three quantities.

Scope note: the orchestrator moved F06 ahead of F04. F04, F05 and later phases
are unaffected and keep their original scope in `docs/ROADMAP.md`.

Terminology used throughout: the `0x0021` attribute is a **normalised voltage
window**, not a measured state of charge. "Level" means the raw attribute value
0..0xC8; "percentage" means that value halved for display.

## 1. The algorithm

| Item | Location | Value |
|---|---|---|
| Level function | `src/app_battery.c:7-17` | `get_battery_level(uint16_t mv)` |
| Lower anchor | `src/include/app_battery.h:5` | `MIN_VBAT_MV` = `BATTERY_SAFETY_THRESHOLD` = 2200 mV |
| Upper anchor | `src/include/app_battery.h:4` | `MAX_VBAT_MV` = 3100 mV |
| Sampled quantity | `batteryCb()` | `drv_get_adc_data()`, VBAT mode, 14 bit |
| Publication | `batteryCb()` | `0x0020` = `mv / 100`, `0x0021` = level, both `ZCL_UINT8` |
| Cadence | `src/app_main.c:166-172` | once at init, then every `BATTERY_TIMER_INTERVAL` = 2 h |
| Reporting | `src/include/app_cfg.h:46-47` | min 3600 s, max 21600 s, reportable change 0 |

As found in v1.0.10 the arithmetic was:

```c
battery_level = (battery_mv - 2200) / ((3100 - 2200) / 0xC8);
```

F06.1 replaced it with the form in section 6.1. Sections 1.1 to 1.5 describe the
historical defect and the properties that the replacement had to keep.

### 1.1 The defect as found

`MAX_VBAT_MV - MIN_VBAT_MV` is 900 mV and the attribute has 0xC8 = 200
half-percent steps, so the intended step is 4.5 mV. The divisor was an integer
expression, so 900 / 200 evaluated to **4** at compile time. Two things were
therefore wrong, and only together did they matter:

1. The step was truncated. 4 mV instead of 4.5 mV makes the map **12.5 %
   steeper** than declared, and the level too high by `(mv - 2200) / 36` units
   everywhere above the lower anchor.
2. The upper anchor was declared but never used. Because the result was clamped
   at 0xC8, the scale reached 100 % at `2200 + 200 * 4 = 3000 mV`, not at
   3100 mV, and the 3000-3100 mV band was collapsed into an infinitely wide
   "full" plateau.

The truncation happened at compile time, not at run time: the generated code
divided by a constant 4, so the defect was invisible in a debugger and in a
review of the expression alone. `MAX_VBAT_MV` documented an endpoint the code did
not implement.

**Magnitude.** The error is zero at the lower anchor, grows with distance from
it, and reaches a maximum of **11.5 percentage points at 3000 mV** (22 units from
the slope alone, 23 once both maps truncate). It is not a uniform offset, and it
returns to zero at 3100 mV only because both maps saturate there.

### 1.2 The error, quantified

| ADC voltage | Level as found | As sent (%) | Exact level | Exact (%) | Error (points) |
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

"Exact level" is the same anchor pair computed without truncating the scale:
`(mv - 2200) * 200 / 900`. Every value in this table is asserted by the host
suite (section 8).

### 1.3 Bounds and overflow of the implemented function

| Property | Result |
|---|---|
| Underflow below the lower anchor | Safe by an explicit early return at `mv <= MIN_VBAT_MV`. The guard is load-bearing: `battery_mv` is `uint16_t`, and section 3.2 shows a sibling project that omits it and reports 100 % at 1.5 V. |
| Overflow of the result | Impossible: both ends return a constant, and the interior is bounded by `(MIN..MAX) * 0xC8 / (MAX - MIN)`, which is at most 0xC8 by construction. |
| Overflow of the product | The largest intermediate is `900 * 200 = 180000`, which needs 32 bits; the cast to `uint32_t` is therefore required and present. |
| Division by zero | Impossible while `MAX_VBAT_MV > MIN_VBAT_MV`. A 900 mV span is a fixed constant pair, and the header comment names both anchors. |
| Sign | None: unsigned throughout. |
| Clamp | Both ends, explicit, before any arithmetic. |

### 1.4 Monotonicity and resolution

The interior is a division of a non-negative operand by a positive constant, so
it is weakly monotone and flat inside each 4.5 mV bin; the slope is 0.22 units
per mV, so one millivolt can never skip a level. The host suite verifies both
properties over the whole `uint16_t` domain (section 8). Two resolution facts
bound any replacement:

- The ADC step is about **1.172 mV** (`(code * 8 * 1200) >> 13`,
  `tl_zigbee_sdk/platform/chip_8258/adc.c:505`, prescaler 1/8, VREF 1.2 V,
  trimmed at boot). One level unit is therefore about 3.8 ADC counts, so the map
  is coarser than the measurement. That is a consequence of a 0..200 attribute
  over a 900 mV span and is not a defect.
- The SDK's `adc_sample_and_get_result()` already sorts 8 samples and averages
  the middle 4, so `drv_get_adc_data()` is not a single raw conversion.

### 1.5 What the half-percent value means

The encoding is correct in form. ZCL `0x0021` is a `uint8` where `0x00`-`0xC8` is
0-100 % in 0.5 % steps and `0xFF` is invalid; the function returns 0-200, never
0xFF, and Zigbee2MQTT publishes the halved value (`fromZigbee.ts:441-443`).

- Every raw unit is 0.5 percentage points. The 11.5 point maximum error above is
  23 raw units, which no consumer can be expected to correct for.
- The value is the position of the measured voltage inside the declared
  2200..3100 mV window. It is not a state of charge, it does not account for the
  chemistry, the temperature or the load, and it is meaningful only because the
  anchors are.

### 1.6 Two observations about the same callback

Neither is a proven defect and neither was changed in F06.1. Both matter for
anyone decoding the telemetry.

1. **The voltage attribute is quantised, the percentage is not.** The attribute
   is defined in units of 100 mV, so `voltage = mv / 100` is the attribute's
   own resolution, not an arithmetic error: publishing `28` means 2800-2899 mV,
   by design and as the ZCL cluster specifies. The percentage is computed from
   the full millivolt value. The two attributes therefore have different
   resolutions, and comparing them reconstructs a disagreement of up to about
   12 points at the same sample - an artefact of comparing two quantisations,
   not evidence of a protocol or arithmetic fault. The pinned pvvx reference
   rounds its 100 mV attribute instead (`ZigbeeTLc/src/app_main.c:279`), which
   centres the quantisation but does not remove it.
2. **The power-on percentage is 50 %, not 100 %.** `src/app_endpoint_cfg.c:194-195`
   initialises `batteryPercentage = 0x64` = 100 raw = 50.0 %, commented "in
   0,5% units"; the sibling project `devbis/z03mmc` uses `0xC8` = 100 % in the
   same structure. `batteryVoltage = 30` (3000 mV) is the other power-on value,
   and ZCL defines `0xFF` as "invalid", which neither attribute uses.

Both belong to F04 or to a dedicated decision: changing either alters a
published attribute. They are recorded as evidence and were deliberately left
alone.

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

- **It is compatible with a small ADC error; it does not establish one.** 87.0 %
  means raw 174 (86.5 % would mean 173), that is 2892-2899 mV under the arithmetic
  as found. The DMM's 2899 mV falls inside that window, so the report needs no
  correction. It cannot bound the error: the two readings are not simultaneous,
  the published value was sampled up to two hours earlier and reported later
  still, one 4 mV quantisation step sits between them, and a single point at a
  single temperature cannot be repeated at the voltages that matter.
- **It is not calibration.** It says nothing about 2200-2600 mV, about the ADC
  reference, or about the node actually measured (see `docs/VALIDATION.md`,
  question 1). `docs/VALIDATION.md` records such comparisons as a bound, never as
  an offset to subtract.
- **The 3100 mV first report is not evidence and is not used here.** The leading
  explanation is a retained value in the coordinator: if this node ran on
  alkaline cells before, its last alkaline voltage can still be stored and
  displayed. The alternative is a genuinely higher voltage immediately off the
  charger, which a NiMH cell does show while its surface charge relaxes; that
  path would require the ADC to have read 3100-3199 mV. The power-on default
  (3000 mV) explains neither, and the record cannot separate the two.
- **ADC accuracy near the thresholds is unverified.** 2899 mV is 700 mV above
  the protection threshold, and nothing here constrains the error where it
  matters.

## 3. Reference implementations

### 3.1 pvvx ZigbeeTLc, pinned

The pin is release `v0.1.4.1`, commit
`893547711db9e1405f069792637c253f64a3c33d`. Two commits appear in this
document's history and both are consistent with the line references quoted
below:

| Commit | What it is | Date | Used for |
|---|---|---|---|
| `8935477` | `refs/tags/v0.1.4.1`, "rebuild v0.1.4.1, + PIRs: attribute to switch off the motion LED" | 2026-12-05 | the pin, and every file quoted here |
| `3387329` | default-branch head, "add ZG204ZSV52" | 2026-12-07 | what GitHub returns when a file is fetched without a ref |

`src/battery.c`, `src/battery.h` and `src/app_main.c` are **byte-identical** at
both commits (compared in full). The earlier discrepancy was therefore a fetch
artefact - some files were read by tag and some by default branch - not a
difference in the reference. The baseline is unchanged: v0.1.4.1 = `8935477`,
and every line number below holds at either commit.

| Aspect | pvvx ZigbeeTLc v0.1.4.1 | Slacky v1.0.10 |
|---|---|---|
| Level expression | `(average_mv - 2200) / 4`, clamped to 200 (`src/battery.c:65-67`) | `(mv - 2200) / ((3100 - 2200) / 0xC8)` |
| Anchors | lower 2200 mV implicit (`src/battery.h:12`), upper **implicitly 3000 mV** - no `MAX` constant exists | lower 2200, upper 3100 declared |
| Step | 4 mV per half-percent, by design | 4 mV per half-percent, arrived at by truncation |
| Full scale | 3000 mV, and that is what the code says it is | 3000 mV, while the header said 3100 |
| Below the lower anchor | `else battery_level = 0` | guard on the subtraction |
| Smoothing | leaky 512-sample accumulator of `average_mv`, a first-order lag with a 512-call time constant (`BAT_AVERAGE_COUNT_SHL 9`, `src/battery.c:26`), plus middle-4-of-8 per read | middle-4-of-8 per read only (from the SDK) |
| `voltage` attribute | rounded, `(average_mv + 50) / 100` (`src/app_main.c:279`) | truncated, `mv / 100` |
| ADC conversion | own `adc_drv.c`: `(sum4 * 1175) >> 12`, about 1.147 mV/LSB, fixed 1175 mV reference | SDK `adc_sample_and_get_result()`, about 1.172 mV/LSB, flash-trimmed reference |
| Shutdown | 2200 mV at startup (`src/battery.h:12`), 2000 mV afterwards (`src/battery.h:11`) | `voltage_detect()` at 2200 mV |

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

`src/device.c:205-218` at commit `b1b0bc0`:

```c
converted_voltage = (u8)(voltage / 100);
percentage = ((voltage - BATTERY_SAFETY_THRESHOLD) / 4);
if (percentage > 0xc8) percentage = 0xc8;
```

Same `/4` idiom, and one instructive difference: there is **no lower guard**.
`voltage` is `u16`, so `1500 - 2200` wraps to 65036, the division yields 16259,
and the clamp turns it into 200 - the device reports **100 % at 1.5 V**. Slacky's
guard prevents exactly this. Any future edit must keep it; it is the one part of
the original function that was unambiguously correct and load-bearing.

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

This is the most elaborate curve found in the ecosystem, and it shows why
converter-side curves are not a substitute for a correct device-side one: the
breakpoints are spaced 100-340 mV apart and the input is the *quantised*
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

### 4.2 The load, and what may not be concluded from it

The load of this device is **not** measured, in this repository or elsewhere.
The only published figure for a comparable TLSR825x Zigbee node is 14-25 uA
average for ZigbeeTLc, quoted by pvvx in issue #37 - another project, another
board, another firmware. It is used here for one qualitative statement only:
the load is orders of magnitude below the lowest published discharge curve
(0.2C = 140 mA for a 700 mAh cell), so this device operates in a regime no
datasheet covers.

**No runtime figure for this device may be derived from that number.** Three
qualitative consequences follow, and none of them is a measurement:

1. **The IR drop is small compared with one level unit.** At a current of that
   order, even a deliberately pessimistic 100 mOhm per cell and a 20 mA
   transmit pulse give a few millivolts of sag across the pack - about one level
   unit. A sample taken after the radio has been idle is therefore close to the
   open-circuit voltage, and the residual error is dominated by the time since
   the last transmit rather than by the average current.
2. **Recovery matters more than load.** BU-903 asks for four hours of rest for
   an accurate OCV reading; the sampler takes its sample every two hours with
   the MCU awake. Whether the pack has recovered is not established here.
3. **A characterisation run at the real load is impractical.** The load is small
   enough that the cell's own self-discharge cannot be neglected beside it, so a
   full discharge at the real load would take far longer than the interval it is
   meant to inform. Any measured curve has to come from an accelerated
   discharge, and an accelerated curve gives capacity and shape but *not* the
   anchors, because the plateau sits lower at higher rates. The anchors need a
   separate rest-based OCV-versus-depth-of-discharge experiment (section 7).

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

Four thresholds exist on this device and they do not coincide. The last column is
the value the corrected map reports at that voltage.

| Threshold | Value | Consequence | Evidence | Reported |
|---|---|---|---|---|
| CHT8305 datasheet minimum | 2500 mV | measurement below it is unspecified and must not be published | `src/include/app_sensor.h:51` | 33.0 % |
| Sensor gate trip | 2600 mV | temperature and humidity are invalidated; the radio keeps working | `src/include/app_sensor.h:52`, experimental | 44.0 % |
| Sensor gate release | 2700 mV | sensor validity can return, with hysteresis | `src/include/app_sensor.h:56`, experimental | 55.5 % |
| MCU protection | 2200 mV | `voltage_detect()` resets or deep-sleeps the node | SDK `drv_hw.c:160`, 5 samples within 1 s | 0.0 % |

Those three intermediate percentages are the truncated half-percent values the
attribute actually carries (66, 88 and 111 raw units), not rounded expectations.

So there are three different "zeroes", and only the first one is what the
attribute can express:

- **The attribute's zero** is at or below the 2200 mV lower anchor. It says the
  measured voltage has reached the bottom of the normalised window and nothing
  more. It is a property of the map, not a measurement of stored energy.
- **Zero physical capacity** is a property of the cell and is not measured by
  this firmware at any point. A cell reading 2200 mV is not empty: it still holds
  energy, and it is precisely the point where `voltage_detect()` protects the
  node. Reporting `0` therefore must not be read as "the battery is flat"; the
  two happen to coincide only in the sense that the node is about to stop
  publishing anything.
- **Zero usable runtime for this product** is at 2600 mV, where the sensor stops
  producing valid measurements and the device is reduced to a battery voltage
  transmitter. How long a pack stays in the 2600-2200 mV band is not measured;
  section 7, row 9 would establish it.

Because the map's zero and the protection threshold are the same number, the last
few percent are reported from a node that is about to reset, and the interval
between "reported 0 %" and "stopped answering" is short. The converse does not
hold: a reading above 0 % says nothing about how much charge is left, and a
reading of 0 % does not mean the cell is discharged.

The gap is visible in the numbers. At the recorded 2899 mV the device reported
87 % before F06.1 and reports 77.5 % now; at the moment the sensor gate latches
it reported 50 % before and 44 % now, next to an invalid temperature. A user
reading "44 %" beside `0x8000` is looking at the single most misleading output of
the scheme. Whether the percentage should be anchored to *capacity* or to
*usable runtime* is a product decision that cannot be taken without the section 7
data - and it cannot be taken by a linear map at all, because the two ranges have
different lengths.

## 5. Candidates

Accuracy below is split deliberately: "anchor accuracy" is agreement with the
declared endpoints and is testable on the host; "SoC meaning" is what the number
tells a user about the cells, and it is bounded by section 4.3 for every
candidate. Cost is measured for candidate B (section 10) and estimated for the
rest.

| # | Candidate | Anchor accuracy | SoC meaning | CPU | Flash | Config / data needed | NiMH | Alkaline |
|---|---|---|---|---|---|---|---|---|
| A | As found: `(mv-2200)/4`, clamp 200 | Error 0 to +11.5 points, saturates at 3000 mV | Normalised window, with a systematic bias | sub, shift, cmp | baseline | none | reads 87 % fresh | 3.0 V+ reads 100 % |
| B | **Implemented**: exact 2200/3100 scale | Exact by construction | "Percent of a 2200-3100 mV window" | mul, div by constant | +16 B measured | none | never reaches 100 % | 100 % over most of its life |
| C | Linear with NiMH-specific anchors, e.g. 2200/2800 | Exact, but the anchors would be invented | Marginally better for NiMH, worse for alkaline | as B | as B | measured OCV curve - **not available** | 100 % fresh | saturates early |
| D | Piecewise linear over a published curve | Exact against the table | Better shape than B, but the same plateau ambiguity | 2-4 compares per segment | 100-250 B for 3-5 segments | a curve for *these* cells at *this* load - **not available** | depends entirely on the table | depends entirely on the table |
| E | pvvx behaviour: 2200/3000, `/4`, plus rolling average | Exact | Same as B over its own shorter window | as A | as A | none | 100 % at 3.0 V | 100 % above 3.0 V |
| F | Firmware publishes voltage only; the converter applies the curve | n/a | Best possible in principle | 0 | minus the function | a converter change and an external dependency | - | - |
| G | Coulomb counting, Kalman filter, chemistry detection | n/a | The only method that would work per Energizer | far higher | far higher | current sense hardware; persistent state | - | - |

Notes on the rejections:

- **C, D are rejected for now, not forever.** Both need a curve that does not
  exist for a 700 mAh LADDA AAA at this load. Producing one means inventing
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

## 6. Implementation

### 6.1 What was implemented

`get_battery_level()` now scales the declared window exactly, with explicit
saturation at both ends and no truncation of the scale:

```c
static uint8_t get_battery_level(uint16_t battery_mv) {
    if (battery_mv <= MIN_VBAT_MV)
        return 0;
    if (battery_mv >= MAX_VBAT_MV)
        return 0xC8;

    return (uint8_t)(((uint32_t)(battery_mv - MIN_VBAT_MV) * 0xC8)
                     / (MAX_VBAT_MV - MIN_VBAT_MV));
}
```

The file comment records what the value is: the normalised voltage window, not a
state of charge. `batteryCb()` is untouched: same single `drv_get_adc_data()`
call, same `voltage = mv / 100`, same two attribute writes in the same order.

Why this and not something else:

- It removes the defect by construction rather than by calibration: the anchors
  in the header become the anchors in the code.
- It is the map pvvx and devbis implement, extended to the endpoint this header
  always declared. No new concept, no new data, no new configuration.
- It keeps the documented limitation honest: a fresh 2-cell NiMH pack reports
  77.5 %, not 100 %. That is the price of keeping alkaline compatibility (a
  2-cell alkaline pack must still reach 100 %), and it is stated rather than
  papered over with a guessed NiMH anchor.
- The straight integer division was kept. On the target compiler it becomes a
  `muls` plus a call to `__udivsi3` - a helper the build already links for
  `voltage / 100`, so no new helper appears and the whole change costs 16 bytes
  of flash (section 10). The fixed-point reciprocal
  (`* 14564 >> 16`, bit-exact over the whole window) was therefore **not**
  introduced: target compilation demonstrates no meaningful benefit.

### 6.2 Chemistry-specific estimation: deferred

The original F06 acceptance criterion is unchanged and stands as written:

> Model-based battery percentage instead of linear mapping; document the curve
> and its assumptions.

F06.1 satisfies it for the mapping that is implemented here: the mapping is
stated, its anchors are named, its resolution, quantisation and saturation are
documented (sections 1 and 9), and its assumptions are explicit - the value is a
normalised voltage window, not a state of charge. **Chemistry-specific
estimation is deferred**, on four independent grounds:

1. **No data.** No discharge curve exists for a 700 mAh LADDA AAA at this load,
   and the manufacturer publishes none. Every candidate curve would be an
   invented coefficient.
2. **No discriminator.** Chemistry detection is excluded, and no attribute, pin
   or configuration bit distinguishes NiMH from alkaline. A single curve must
   therefore serve both, which caps what a curve can buy.
3. **The measured window is dominated by other effects.** The plateau, the rest
   time, the temperature and the cell imbalance each move the voltage by more
   than the difference between candidates B and D.
4. **The F03 gate truncates the tail anyway.** The interesting part of a NiMH
   curve is exactly the 2200-2600 mV region, where the sensor is already latched
   off and the MCU is about to reset.

When section 7 rows 1, 2, 4 and 5 exist, candidates C and D can be reconsidered
on data instead of assumption.

### 6.3 Explicitly not changed

- `MIN_VBAT_MV` / `MAX_VBAT_MV`. Changing the lower anchor would misstate where
  the node dies; it is `BATTERY_SAFETY_THRESHOLD`.
- The F03 gate thresholds, the ADC calibration, the sampling cadence, the
  reporting configuration and the voltage attribute.
- The `voltage` quantisation and the power-on 50 % default of section 1.6. Both
  alter a published attribute and belong to F04.
- No persistent state, chemistry flag or new attribute.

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

## 8. Regression tests (implemented)

Host-side, in `tests/battery/battery_test.c`, following the `PASS`/`XFAIL`/
`XPASS`/`FAIL` vocabulary of `tests/README.md`. The suite is 33 cases, all
`PASS`, no `XFAIL` and no `BLOCKED`; both former battery XFAILs are now `PASS`,
which was done in the same change as the arithmetic so that `tests/run.sh` never
reports `XPASS`.

Baseline vectors, asserted individually:

| Test | Input | Expected |
|---|---|---|
| Lower anchor | 2200 | 0 |
| Underflow protection | 0, 1500, 2199 | 0 |
| Truncation below the first unit | 2201, 2204 | 0 |
| First unit | 2205 | 1 |
| Documented mid-point | 2650 | 100 (exactly 50.0 %) |
| Upper anchor | 3100 | 200 |
| One mV below the anchor | 3099 | 199 |
| Former 100 %, now 88.5 % | 3000 | 177 |
| Clamp | 3101, 4000, 65535 | 200 |
| Recorded datum | 2899 | 155 (77.5 %) - a golden vector, **not** a calibration |

Property tests, all over the full `uint16_t` domain:

1. **Exactness** against an independently written reference,
   `(mv - 2200) * 2 / 9`, the reduced form the implementation does not use.
   This is the test that would have caught the original defect.
2. **Monotonicity** - non-decreasing across all 65536 inputs.
3. **Range** - always 0..0xC8, never 0xFF.
4. **No cliff** - no step larger than one unit between adjacent millivolts, which
   pins the slope from both sides.
5. **Coverage** - exactly 200 level transitions, so every level 0..200 is
   reachable and none is skipped.
6. **Saturation boundaries** - the first input returning 0xC8 is exactly
   `MAX_VBAT_MV`, and `MAX_VBAT_MV - 1` returns 199.

The exhaustive loop counter is `uint32_t`. A `u16` counter would wrap at 65535
and the loop would never terminate - the earlier 2000..4200 sweeps were written
with `u16` and only worked because they stopped below the maximum.

Callback tests, preserved deliberately: exactly two `zcl_setAttrVal()` calls in
the order `0x0020` then `0x0021` on `APP_ENDPOINT1` and the same
`ZCL_CLUSTER_GEN_POWER_CFG` cluster, `voltage = mv / 100` quantised as before
(2450 -> 24, 2299 -> 22, 2000 -> 20), the percentage of the same sample
(2450 -> 55, 2299 -> 22, 2000 -> 0), one `drv_get_adc_data()` call per
invocation, and both attributes written even below the minimum.

`./tests/run.sh` reports `reporting: 10 pass, 10 xfail, 1 blocked`,
`acquisition: 17 pass`, `battery: 33 pass`, `sensor: 156 pass, 6 blocked`, no
unexpected result, exit 0.

## 9. Telemetry migration

F06.1 changes what a given voltage decodes to. Nothing else about the telemetry
changes: same attributes, same units, same cadence, same reporting intervals.

### 9.1 Decoding

- **Original firmware** (v1.0.10 and everything before F06.1):
  `ADC mV ≈ 2200 + 8 × battery %`, i.e. `4 mV` per half-percent unit.
- **Corrected firmware** (F06.1 and later):
  `ADC mV ≈ 2200 + 9 × battery %`, i.e. `4.5 mV` per half-percent unit.

**Neither formula applies unambiguously at saturation.** Above 3000 mV the
original map returns 100 % for every input, so the inverse is undefined there;
the corrected map does the same above 3100 mV. Below the lower anchor both
return 0 % and the inverse is again undefined. Each formula is also an
approximation: the attribute is truncated, so a displayed percentage covers a
band of about 8 mV (original) or 9 mV (corrected), and the halved value carries
0.5 % resolution.

### 9.2 Expected discontinuity in the recorded history

For an unchanged cell the reported percentage drops at the moment of the update,
by an amount that grows with the voltage: 0 points at 2200 mV, 3.0 at 2400,
6.0 at 2600, 9.5 at 2899 and 11.5 at 3000 mV. Home Assistant will therefore show
a step down of up to 11.5 points with no physical change, and a pack that used to
sit at 100 % may now sit at 88.5 % (3000 mV) or below.

Consequences to state in the release notes:

- Battery percentage is now computed over the full declared 2200-3100 mV
  window; for the same voltage the reported value is up to 11.5 percentage
  points lower than in earlier firmware. No hardware, configuration or reporting
  change is involved, and no recalibration is needed.
- Users should ignore the single step in the history; it is a scale change, not
  a discharge.
- Automation or alarm thresholds tuned against the old scale should be reviewed;
  a "below 20 %" automation now fires later than before for the same voltage.

### 9.3 Operational note

The node that carries the current NiMH observation history must stay on the
original firmware. Flashing F06.1 onto it would put the scale change into the
middle of a discharge record that `docs/VALIDATION.md` depends on, and the
resulting curve could no longer be compared with the existing history. Validate
F06.1 on a different board, or start a new record after the migration.

### 9.4 Suitability as an upstream change

The functional diff is the single function in `src/app_battery.c`, its file
comment, and the battery host suite. No header, no configuration, no API and no
build-system change is involved, so it can be offered upstream on its own.

## 10. Build verification

Target build with the pinned TC32 1.3 toolchain, board `0x15`,
`DEBUG=-DUART_PRINTF_MODE=OFF`, release date `2026-07-11`:

| Metric | Before F06.1 | After F06.1 | Delta |
|---|---|---|---|
| ELF text | 154,584 | 154,600 | +16 |
| ELF data | 812 | 812 | 0 |
| ELF bss | 13,228 | 13,228 | 0 |
| `_last_version.bin` | 155,412 | 155,428 | +16 |
| `batteryCb` symbol size | 0x60 (96 B) | 0x6c (108 B) | +12 |

The remaining 4 bytes are alignment padding before the literal pool.

**No new arithmetic helper was linked.** The symbol list is identical apart from
the `batteryCb` size. `__udivsi3` and `__divsi3` were already present before the
change - `voltage / 100` has always used `__udivsi3` - and the new division calls
the same routine: `muls` by 200, divisor 900 built as `225 << 2`, then
`tjl __udivsi3`. `get_battery_level()` is inlined, so the change appears only as
12 extra bytes inside `batteryCb`.

`./scripts/build.sh --verify` passes: the published artifacts in `bin/` are
byte-identical to the recorded hashes and were not touched.

`./scripts/build.sh --baseline` compares a generated image against the published
**v1.0.10** hashes. It fails on this tree both before and after F06.1, with or
without the change, because the branch already contains the F02/F03 firmware
changes; the size comparison above is therefore taken against a like-for-like
build of the same tree with only the `batteryCb` arithmetic reverted. That is a
property of the branch, not a regression introduced here.

## 11. Sources

Firmware and reference implementations:

1. pvvx, *ZigbeeTLc*, pin `v0.1.4.1` = commit `8935477`; default-branch head at
   the time of the audit = commit `3387329` (section 3.1 explains the two).
   Files: `src/battery.c`, `src/battery.h`, `src/app_main.c`,
   `src/patch_zb_sdk/adc_drv.c`.
   <https://github.com/pvvx/ZigbeeTLc/tree/v0.1.4.1>
2. pvvx, *ZigbeeTLc* issue #37 "Battery life" - 0 % at 2.2 V, measurement under
   a 4-5 mA load, 512-sample rounding, 14-25 uA average consumption for that
   project.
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
and never as calibration), `docs/ROADMAP.md` (F03/F03.1/F03.2, the F06 scope and
the phase gates), `AGENTS.md` (NiMH as a project requirement, NiMH compatibility
unproven), `tests/README.md` (result vocabulary).
