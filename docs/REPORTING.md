# Reporting correctness - F04.0 audit

**Status: audit only. No production code, test, SDK, reporting configuration,
acquisition architecture or persistent configuration was changed. Nothing was
flashed, staged, committed or pushed. F04.1 has not been started.**

Scope: determine what ZCL requires of attribute reporting, measure what this
firmware does, classify the ten reporting `XFAIL` cases and the one `BLOCKED`
case, and recommend the smallest justified correction. The Telink SDK stays,
sensor acquisition stays.

Terminology: *interval* means one of the two configured reporting intervals in
seconds; *countdown* means the runtime `minIntCnt` / `maxIntCnt` fields;
*transmission* means one Report Attributes command leaving the device;
*submission* means `zcl_sendReportAttrsCmd()` returning success.

---

## 1. Protocol semantics

### 1.1 Sources

| Ref | Source | Used for |
|---|---|---|
| ZCL | *Zigbee Cluster Library*, document 07-5123, revision 8 (December 2019), chapter 2 "Foundation", §2.5.7 Configure Reporting and §2.5.11 Report Attributes | the normative text |
| ZCL7 | 07-5123 revision 7 - §2.5.7.1.5/.6/.7 numbering is identical to revision 8 | clause numbering check |
| SDK | `tl_zigbee_sdk/zigbee/zcl/zcl.h:394-416`, `zcl.c:1674-1716`, `zcl.c:1793-1837` | the implementation's own statement of the same rules |
| PVVX | pvvx *ZigbeeTLc*, tag `v0.1.4.1` = commit `8935477`, `src/reporting.c` `app_chk_report()`, `src/app_main.c` `app_task()` | comparative reference |
| DIGI | Digi Smart Energy Gateway User Guide, Reporting §Overview | an independent restatement of the three-parameter model |

Revision 6 numbered the same clauses §2.4.7.1.4-§2.4.7.1.6; a document that
quotes "2.4.7" is quoting the older revision of the same rule.

### 1.2 The three parameters, verbatim

§2.5.7.1.5 Minimum Reporting Interval Field:

> The minimum reporting interval field is 16 bits in length and SHALL contain
> the minimum interval, in seconds, between issuing reports of the specified
> attribute. If this value is set to 0x0000, then there is no minimum limit,
> unless one is imposed by the specification of the cluster using this reporting
> mechanism or by the application.

§2.5.7.1.6 Maximum Reporting Interval Field:

> The maximum reporting interval field is 16 bits in length and SHALL contain
> the maximum interval, in seconds, between issuing reports of the specified
> attribute. If this value is set to 0xffff, then the device SHALL not issue
> reports for the specified attribute, and the configuration information for that
> attribute need not be maintained. [...] If this value is set to 0x0000 and the
> minimum reporting interval field equals 0xffff, then the device SHALL revert
> back to its default reporting configuration. The reportable change field, if
> present, SHALL be set to zero.

§2.5.7.1.7 Reportable Change Field:

> The reportable change field SHALL contain the minimum change to the attribute
> that will result in a report being issued. [...] For attributes with 'analog'
> data type [...] the field has the same data type as the attribute. The sign
> (if any) of the reportable change field is ignored.

### 1.3 Special values

| min | max | Required behaviour | Where implemented here |
|---|---|---|---|
| `0x0000` | any | no minimum limit; reports may follow the value as fast as it changes | `zcl_reporting.c:634-641` reports immediately on change |
| any | `0xFFFF` | no reports for that attribute; the configuration need not be kept | `zcl_reporting.c:605`, `:440-441` test `maxInterval != 0xFFFF` |
| `0xFFFF` | `0x0000` | revert to the default reporting configuration, reportable change zeroed | SDK `zcl.c:1806-1822`; the production table never sees this pair |
| `!= 0xFFFF` | `0x0000` | no periodic reporting; change-driven reporting stays operational | `zcl_reporting.c:621-626`, `:643` |
| any | `< min` | invalid, `ZCL_STA_INVALID_VALUE` | SDK `zcl.c:1825-1827` |

The revert-to-default rule is a *pair*. Neither "min = 0xFFFF alone" nor
"max = 0x0000 alone" triggers it in the quoted text. The SDK implements exactly
the pair, which is why the one `BLOCKED` case cannot be decided at table level.

### 1.4 What obliges a transmission

Two independent triggers, both bounded by the minimum interval and both
measured **from the last report**, not from the last measurement:

1. **Periodic.** maxInterval is defined as "the maximum interval, in seconds,
   between issuing reports". A report is therefore due at every maxInterval
   boundary whether or not the value moved. This is a requirement, not an
   optimisation - it is the only liveness guarantee a coordinator has.
2. **On change.** A change of at least the reportable change since the last
   report makes a report *eligible*; the minimum interval decides *when* it may
   be issued, the maximum interval is the deadline it must not pass.

DIGI states the same three-parameter model as "reports may not be generated more
often than [the minimum], regardless of value change", "reports must be
generated at least this often, regardless of value change", and "if between
minimum and maximum interval and the value has changed by at least this much
since the last report, generate a report".

### 1.5 The baseline is the last reported value

Both triggers compare against **what the coordinator was last told**. The
protocol has no notion of "the last value I sampled". Consequences that matter
for this audit:

- A device may not skip a reportable change by noting it internally.
- It may also not treat "minimum interval elapsed" as "a report is due": that
  reports a value the coordinator already has.
- The baseline only advances when a report is issued. A detected change that is
  not yet reported is therefore *not* consumed.

### 1.6 Periodic reports carrying unchanged values are legitimate

Yes, and required. A report at the maxInterval boundary repeats the previous
value whenever nothing moved; that is the entire purpose of the parameter. Any
rule that forbids "a report repeating the last value" contradicts §2.5.7.1.6.
The reporting suite is internally consistent only because `case_constant`
asserts exactly this behaviour as `PASS`.

### 1.7 Transient changes need not be preserved

A report carries the attribute's **current** value at transmission time. If a
value departs and returns before a report may be issued - before the minimum
interval has elapsed, or in the window between eligibility and transmission -
the protocol does not require the intermediate value to be delivered, and no
conformant coordinator may assume it was. The reportable-change rule is a test
against the last reported value: if the value is back where it was, nothing is
due beyond the periodic report.

So "a transient change must reach the coordinator" is **not** a ZCL
requirement. It is a quality property. It happens to be *achievable* here
because the minimum interval is usually long satisfied when the transient
occurs, and a correct implementation would report it - but the requirement
comes from latency, not from conformance.

### 1.8 Configuration changes and table restoration

- On receipt of a valid Configure Reporting record the countdowns restart from
  the new intervals; the spec does not define a phase relationship with the
  previous configuration, so restarting is conformant.
- Revert-to-default restores the compiled defaults and zeroes the reportable
  change, which makes the next change of any size reportable.
- The configuration is persistent, and the table survives a power cycle. What
  must survive is the *configuration*; the countdown phase is a runtime detail,
  and a device that restarts its countdowns after a reboot is conformant.
- The "last reported value" baseline does not survive a power cycle in any
  useful sense: the device must re-establish it. Reporting once after a reboot
  is therefore correct behaviour, not a duplicate.

### 1.9 Successful submission versus confirmed delivery

These are different, and the code has access only to the first:

| Layer | Signal | Available here |
|---|---|---|
| Frame buffer allocation | `ev_buf_allocate` failed | yes, `ZCL_STA_INSUFFICIENT_SPACE`, `zcl.c:1684-1687` |
| APS submission | `af_dataSend()` returned `RET_OK` | yes, `zcl.c:640-644` |
| MAC/NWK acknowledgement | APS ack / NWK status | no API surface used |
| ZCL confirmation | Default Response | **deliberately not requested** - `disableDefaultRsp` is `TRUE` at `zcl_reporting.c:496` |
| Application confirmation | Report Attributes is fire-and-forget | not defined |

`zcl_sendReportAttrsCmd()` returns a `status_t` that answers "did this command
leave the device". It never answers "did the coordinator receive it". A
correction may therefore act on the return value - a failed submission is a
fact - but must not invent a delivery model, and cannot implement retry-on-ack
without adding APS acknowledgement handling, which is out of scope.

### 1.10 Requirements versus implementation preferences

| Item | Status |
|---|---|
| report at least every maxInterval | **requirement** §2.5.7.1.6 |
| never report more often than minInterval (when non-zero) | **requirement** §2.5.7.1.5 |
| report a change of at least the reportable change, subject to minInterval | **requirement** §2.5.7.1.7 |
| compare the change against the last *reported* value | **requirement** (follows from §2.5.7.1.7 and §2.5.11) |
| max = 0xFFFF suppresses reports | **requirement** §2.5.7.1.6 |
| revert to defaults on (min 0xFFFF, max 0x0000) | **requirement** §2.5.7.1.6 |
| report a change *immediately* once minInterval has elapsed | preference - the spec sets bounds, not latency |
| never repeat a value | preference, and in direct conflict with the periodic rule |
| deliver a value that reverted before eligibility | not required |
| one attribute per command, or several | preference - batching is explicitly allowed |
| report to the coordinator when no binding exists | preference - the spec reports to bound devices |

---

## 2. Production code audit

### 2.1 What is actually compiled

`project.mk:15` compiles `src/zigbee/zcl/zcl_reporting.c`; the SDK's own copy is
commented out at `make/zcl.mk:17`. The two files are line-for-line the same
upstream file, so the fork vendors it deliberately. `ZCL_REPORTING_TABLE_NUM` is
`8` (`src/include/stack_cfg.h:59`), overriding the SDK default of 4; four slots
are used by the defaults in `app_main.c:292-301`.

`report_handler()` is called from `app_task()` (`src/app_main.c:207`) on every
main-loop pass, i.e. on every wake and continuously while awake. It is not a
timer callback.

### 2.2 Control flow

```
report_handler()                     app_main.c:207, every app_task pass
  └─ reportAttrTimerStart()          scan all 8 slots every pass
       ├─ change detected  → arm timer, seconds = minInterval, minOrMax = 0
       └─ no change        → arm timer, seconds = maxInterval, minOrMax = 1
  └─ reportAttrTimerCb()             timer expiry: decrement counts, start sender
       └─ reportingTimerStart()      ev_on_timer(..., 100) -- fixed 100 ms delay
            └─ reportAttrs()         build and send Report Attributes
```

Key properties, all verified in the source:

- **One timer per slot**, and it is either a min-mode or a max-mode countdown
  (`minOrMax`, `zcl_reporting.c:40`). The two never run concurrently.
- The timer is armed **only if no timer is already pending for that slot**
  (`:660`).
- The countdown is decremented **only when that timer fires** (`:536-553`).
- The min-mode timer is armed **only when a change is detected** (`:632-633`);
  after a report the slot immediately arms a *max*-mode timer instead (`:649-650`).
- `reportAttrs()` treats `maxIntCnt == 0` *or* `minIntCnt == 0` as "report now"
  (`:452-456`), without re-testing the change.
- The transmission happens 100 ms after eligibility, always (`:515`).

### 2.3 Defects

| ID | Defect | Location |
|---|---|---|
| **R1** | minInterval is applied as a delay *from change detection*, not measured from the last transmission. The countdown never reaches zero in the background, so the code cannot know the minimum has already elapsed. | `:632` with `:536-544` |
| **R2** | A detected change **stops the pending max-mode timer** and re-arms a min-mode timer. The periodic deadline is discarded and rescheduled from the change, so the report can land *after* maxInterval. | `:628-633` |
| **R3** | `prevData` is advanced **on detection**, before anything is transmitted, so the reportable-change baseline tracks the last *sampled* value instead of the last *reported* one. | `:618` |
| **R4** | `reportAttrs()` reports whenever `minIntCnt == 0` without re-testing the change against `prevData`, so an expired minimum interval is enough to transmit a value the coordinator already has. | `:452-456` |
| **R5** | The return value of `zcl_sendReportAttrsCmd()` is discarded, and the slot is committed (countdowns reloaded, `prevData` advanced) regardless of the submission result. | `:476-478`, `:496` |
| **R6** | With `maxInterval == 0` the code deliberately bypasses the minimum interval: it zeroes `minIntCnt` and reports on change at once. | `:621-626` |

R1 and R2 share a cause: a single timer per slot forces min/max to be mutually
exclusive, so only one of the two countdowns can ever be running. R3 and R4
share a cause: `prevData` is maintained in two places with two different
meanings - "last detected" at `:618` and "last reported" at `:476`.

### 2.4 Countdowns, timer scheduling and wraparound

The countdown mechanism is **wraparound-safe by construction**, and that is
worth preserving:

- `ev_on_timer()` stores a **relative** timeout (`ev_timer.c:121-155`).
- `ev_timer_update()` subtracts elapsed milliseconds from `timeout`
  (`ev_timer.c:223-260`); `ev_timer_process()` derives the delta from an
  unsigned tick difference (`:300-330`).
- `drv_pm_wakeupTimeUpdate()` feeds the sleep duration back in
  (`drv_pm.c:432-441`).
- The countdown decrement in `reportAttrTimerCb()` saturates at zero
  (`:539-551`), so no underflow.
- `seconds * 1000` is a `u16` promoted to 32-bit `int`; the worst case is
  `65_535_000 ms`, which fits both `int` and the `u32` timeout parameter.

`clock_time()` is a 16 MHz counter and wraps every 2^32/16e6 = **268.4 s**. The
countdown design never compares two absolute ticks, so this is irrelevant to it.
It is *not* irrelevant to an absolute-deadline design (section 4).

One real scheduling weakness: the max-mode timer is armed at the **next wake
after** the previous timer expired, not at the moment of transmission, so the
periodic deadline inherits up to one acquisition period of slack. Measured
next.

### 2.5 `prevData` lifecycle

| Event | `prevData` | Correct? |
|---|---|---|
| NV restore (`zcl_nv.c:88-90`) | set to `0xFF` for every used slot | acceptable - forces one report after boot |
| new entry (`:236`) | the copy from the attribute is **commented out**, so it stays zero | causes a spurious first "change" |
| change detected (`:618`) | set to the current value | **wrong** - nothing was transmitted |
| report sent (`:476`) | set again to the current value | right, but too late to define the baseline |

Consequence: a change that reverts before the report is transmitted is silently
consumed (R3), and the report that eventually fires carries the reverted value
(R4) - a duplicate.

### 2.6 Multiple attributes and table entries

`reportAttrs()` batches **at most two** attributes per command
(`struct report_t { u8 numAttr; zclReport_t attr[2]; }`, `:414-417`) and only
those sharing endpoint, profile and cluster (`:459-468`); it loops to emit
further commands. The 100 ms sender delay is shared by all slots, so a busy
table sends its commands back to back rather than spreading them.

The table has 8 slots and 4 are used by default, so capacity is not a
constraint. A fifth, coordinator-requested configuration fits.

`zcl_reportCfgInfoEntryUpdate()` on an existing entry resets both countdowns
(`:247-248`) but does **not** reconcile the already-armed timer, which keeps its
old duration. For a max-mode timer the next pass self-corrects
(`:644-647`); for a min-mode timer it does not, so a reconfiguration can leave a
stale minimum countdown running. This is a latent defect (call it **R7**), not
currently exercised by any test.

### 2.7 Missing bindings and failed submissions

`report_handler()` requires `zb_isDeviceJoinedNwk()`; each slot additionally
requires `zb_bindingTblSearched()` (`:605`, `:440-441`). With no binding the slot's
timer is stopped (`:671-673`) and nothing is retried - correct for "report to bound
devices", and it means a re-bind after a long absence restarts the schedule
without a burst.

The gap is the send itself: the destination is resolved from the binding table
by `APS_DSTADDR_EP_NOTPRESETNT` at transmission time, after the check. A binding
removed in between produces a failed submission that is ignored (R5).

### 2.8 Interaction with `app_sensor_get_period()` and low-power scheduling

`app_sensor_get_period()` (`src/app_sensor.c:685-731`) derives the acquisition
period **from the reporting configuration**: it takes the `minInterval` of the
temperature and humidity entries, uses `maxInterval` instead when
`minInterval == 0` or `maxInterval == 0xFFFF`, and selects the smaller of the
two. The acquisition timer is set to **95 %** of that (`:724`).

Consequences, none of which F04 may change (F05 owns them):

- Acquisition cadence and reporting configuration are not independent. The
  deployed profile makes the acquisition 95 % of 10 s = 9.5 s because
  temperature asks for 10 s; humidity's 30 s is ignored.
- A coordinator that sets `minInterval = 0` makes the acquisition period become
  the *maximum* interval, i.e. slower, which is the opposite of the intent.
- `app_check_reporting()` (`src/app_reporting.c:276-311`), which would overwrite
  `minInterval` from the local read-period setting, is **dead code**: its only
  call site is commented out (`zcl_appCb.c:188`). The coordinator's
  configuration is therefore authoritative, as it should be.

Low-power interaction: `drv_pm_lowPowerEnter()` sleeps until the **nearest**
timer (`drv_pm.c:385-412`). The reporting timers are rarely the nearest one -
the 3 s poll timer (`app_sensor.c:728`) and the 9.5 s acquisition check fire far
more often - so reporting decisions ride on wakes that happen anyway. A
correction that changes reporting cadence does **not** change the number of
wakes. It changes how many of those wakes transmit.

---

## 3. Regression expectation audit

Observed behaviour is the recorded output of `./tests/run.sh reporting` on this
tree (10 pass, 10 xfail, 1 blocked).

| # | Case | Observed (s) | Root cause | Classification |
|---|---|---|---|---|
| 1 | change after minInterval, no restart of min countdown | 30.1, **229.6**, 529.6 (expected ~199.6) | R1 | implementation reliability defect - conformant, but 30 s later than necessary |
| 2 | change after minInterval, long intervals | 300.1, **4190.1**, 7790.1 (expected ~3890) | R1 + R2 | **confirmed protocol defect** - 3890 s gap exceeds maxInterval 3600 s, and 300 s later than necessary |
| 3 | change before maxInterval deadline: deadline honoured | 30.1, **353.1**, 653.1 (expected <= 330.6) | R2 | **confirmed protocol defect** - 323 s gap exceeds maxInterval 300 s |
| 4 | continuous changes: spacing limited by minInterval | 38 s spacing for min 30 s | R1 | implementation reliability defect - ~2x the configured minimum |
| 5 | continuous changes, min 10 s | 19 s spacing for min 10 s | R1 | implementation reliability defect - same defect, clearer ratio |
| 6 | transient change: the change itself is transmitted | 2100 never transmitted | R1 + R3 | **incorrect/overly restrictive expectation** - not a protocol requirement (§1.7); the latency it exposes is R1 |
| 7 | transient change: no report repeats the last value | 2000 at 30.1 and again at 229.6 | R1 + R3 + R4 | **incorrect/overly restrictive expectation as worded** - periodic repeats are legitimate (§1.6); in *this* scenario the repeat is a genuine R4 artefact |
| 8 | `prevData` advanced only by an actual transmission | 2000 then **2100** before sending | R3 | **confirmed protocol defect** - the reportable-change baseline is not the last reported value (§1.5) |
| 9 | `maxInterval` 0: `minInterval` still enforced | 0.1, **19.1** for min 60 s | R6 | **confirmed protocol defect** - reports 19 s apart with a 60 s minimum |
| 10 | failed transmission: entry stays pending | `ZCL_STA_INSUFFICIENT_SPACE`, slot committed | R5 | implementation reliability defect - a lost change waits a full period |
| - | `minInterval` 0xFFFF, `maxInterval` 0 (default reset) | `BLOCKED` | none - handled by the SDK | **insufficient evidence at table level**; by inspection SDK `zcl.c:1806-1822` implements the required pair correctly, so no production defect |

Classification totals, eleven items: **4 confirmed protocol defects** (2, 3, 8, 9),
**4 implementation reliability defects** (1, 4, 5, 10), **2 incorrect or
overly restrictive expectations** (6, 7), **1 blocked but not defective**. Two of
the four protocol defects are `maxInterval` overruns with different intervals
(3600 s and 300 s), so the defect is in the mechanism (R2), not in one
configuration. No case is classified "optional performance improvement"
on its own, but the latency halves of 1, 2, 4, 5 and 6 are performance work and
may be deferred without affecting conformance.

Two findings that the suite's own wording gets wrong and that F04.1 must not
inherit:

- Case 6's name asserts a requirement that does not exist. Either the case is
  reworded as a latency expectation or it is retired.
- Case 7's rationale ("a report that repeats the previously transmitted value
  is stale by definition") is false for periodic reports. The assertion is
  still worth keeping *for this scenario*, because there the repeat is
  change-driven, but the justification must say so.

---

## 4. Implementation strategies

### 4.1 Option A - minimal correction to the existing countdown

Keep `minIntCnt` / `maxIntCnt` as the state and keep one timer per slot, but
make the timer mean "the next event for this slot" rather than "the interval
currently being counted":

1. Arm the timer at `min(minIntCnt, maxIntCnt)` remaining, not at the full
   configured interval; re-arm whenever that value changes.
2. On expiry decrement **both** countdowns by the elapsed amount
   (saturating), so both run concurrently and the minimum keeps reaching zero
   in the background (fixes R1).
3. Do not stop a pending max countdown when a change is detected; keep the
   earliest deadline (fixes R2).
4. In `reportAttrs()`, re-test the change against `prevData` before sending
   (fixes R4), reload both countdowns from the transmission instant, and leave
   the slot eligible when submission fails (fixes R5).
5. Advance `prevData` only after a successful submission (fixes R3).
6. Report the change at once when `minIntCnt == 0`; only wait when it is
   non-zero.
7. Remove the `maxInterval == 0` bypass and let the normal minimum-interval
   path govern (fixes R6).
8. Reconcile the timer in `zcl_reportCfgInfoEntryUpdate()` and
   `zcl_reportCfgInfoEntryRst()` (fixes R7).

Cost: confined to four functions in one file. **No change to
`reportCfgInfo_t`**, therefore no NV item change, no migration, no flash layout
change - which is what roadmap gate 3 requires. No new RAM: the existing
`reportTimer[8]` array is reused, and one `u32`/`u16` scratch for elapsed time
is a register or a single static. Wraparound remains a non-issue.

### 4.2 Option B - elapsed time / absolute deadline

Store the tick of the last report per attribute and compare elapsed time against
the interval.

- **Wraparound is a real hazard.** `clock_time()` wraps every 268.4 s, so an
  interval up to 65,535 s cannot be measured on it directly. pvvx dodges this by
  accumulating whole seconds into a `u16` counter - i.e. it implements a
  software seconds clock, not an absolute deadline. A naive implementation here
  would be wrong for every `maxInterval` above ~4 minutes, which is all of them.
- **State placement is a gate problem.** Either the deadline goes into
  `reportCfgInfo_t` (persisted verbatim, `zcl_nv.c:61-72`) and requires an NV
  migration, or it goes into a parallel static array (16 bytes for 8 slots) and
  is re-zeroed on boot.
- **Needs a tick source.** Either a 1 Hz timer (a new wake source, contrary to
  the low-power design) or evaluation on the existing 9.5 s acquisition wake,
  which degrades max-interval precision to ±9.5 s.

Benefit: far easier to reason about, and it is what the reference does.

### 4.3 Option C - adopt pvvx `app_chk_report()`

The pinned reference (`src/reporting.c`, commit `8935477`) is worth reading
carefully because it solves exactly the three worst defects:

- It decrements **both** countdowns by the measured elapsed seconds on every
  call (`if (pEntry->minIntCnt > uptime_sec) ... -= uptime_sec`), so the
  minimum genuinely runs in the background. This is R1's fix.
- It copies `prevData` **only in the success branch** of
  `zcl_sendReportCmd()`, and on `ZCL_STA_INSUFFICIENT_SPACE` sets
  `maxIntCnt = 0` so the slot is retried on the next pass. This is R3's and
  R5's fix.
- Its caller (`app_main.c` `app_task`) checks the returned status and sets
  `reportFlg = FLG_REPEAT_REPORT`, so a failed submission is retried without
  waiting for the next deadline.

It is nevertheless **not** a drop-in replacement: it sends one attribute per
command (losing this firmware's two-attribute batching), it reports to the
coordinator when no binding exists (a behaviour change this project has not
decided on), it is driven by a 1 Hz accounting loop fed from `app_task`, and it
replaces the Telink table plumbing rather than correcting it. That is a
redesign, and it also leaves `zcl_reportCfgInfoEntryRst()` and the NV restore
path untouched.

### 4.4 Comparison

| Criterion | A - minimal countdown correction | B - absolute deadline | C - pvvx transplant |
|---|---|---|---|
| Correctness vs §2.5.7 | full, if items 1-8 are all done | full | full for the attributes it handles |
| Diff size | small, 4 functions, one file | medium, new state + tick source | large, replaces table plumbing |
| `clock_time()` wraparound | immune (countdown) | must be engineered around 268.4 s | immune (software seconds counter) |
| Persistent configuration | **unchanged** | changed, or parallel RAM state | unchanged |
| NV migration | none | required if the struct grows | none |
| RAM | **0 new bytes** | +16 B (8 slots) if kept out of NV | comparable |
| Flash | small, no new data | small | larger |
| Low-power | unchanged wake set | new 1 Hz wake or reduced precision | 1 Hz accounting inside existing wakes |
| Failed submission | handled (item 4) | handled | handled, with caller-level retry |
| Multi-attribute batching | preserved | preserved | lost |
| Risk | timer re-arm bookkeeping | wraparound correctness | behaviour changes beyond F04 |

### 4.5 Recommendation

**Option A**, with two ideas borrowed explicitly from pvvx: both countdowns
decrement concurrently, and `prevData` advances only after a successful
submission. Add the send-time change re-test (R4), which pvvx gets for free by
testing eligibility and transmitting in the same function.

Rationale: it is the only option that repairs all four confirmed protocol
defects, costs no persistent-configuration change, no NV migration, no new wake
source and no new RAM, and preserves the acquisition architecture that F05 owns.
Option B's only advantage - clarity - is bought with the 268.4 s wrap and a
migration. Option C corrects the same defects but changes behaviours that F04
was not asked to change.

Estimated magnitude: four functions, roughly 40-70 changed lines in
`zcl_reporting.c`, no header change. This is an estimate from the code shape,
**not** a build measurement; F04.1 must produce the real figure.

---

## 5. Production profile

### 5.1 The configuration under audit

| Attribute | min | max | reportable change |
|---|---|---|---|
| temperature `0x0402/0x0000` | 10 s | 300 s | 5 = 0.05 °C |
| humidity `0x0405/0x0000` | 30 s | 300 s | 100 = 1.00 % RH |
| read interval | 10 s | - | - |

Three different configurations exist in the tree and must not be conflated:

- **Firmware defaults** (`app_cfg.h:44-47`, used at `app_main.c:292-301`): both
  clusters min 10 s, max **3600 s**, change **10**.
- **Shipped converter** (`zigbee2mqtt/ts0201-z-sld.js`): both clusters min 10,
  max 3600, change 10 - identical to the defaults.
- **Deployed profile** (this section): temp 10/300/5, humidity 30/300/100.

The deployed profile is therefore a coordinator-side override, not something
this repository ships. The analysis below is of the deployed profile because
that is the configuration in service; the 300 s maximum is what makes periodic
reports dominate.

### 5.2 Measurement method

The unmodified production translation unit was driven by a millisecond
scheduler equivalent to `tests/reporting/reporting_test.c` (same timer
semantics, `report_handler()` on every wake, acquisition every 9.5 s) over a
24 h window, with both attributes configured as above. The harness lives outside
this repository and is not part of the test suite; it links no modified code.
Counts are Report Attributes **records** per cluster.

### 5.3 Results

| Input | temp reports | hum reports | temp spacing | notes |
|---|---|---|---|---|
| constant | 288 | 288 | 300.0 s | one periodic report per maxInterval, as required |
| ramp +5 LSB/h | 288 | 288 | 291.0-300.5 s | periodic reporting absorbs the ramp entirely |
| ramp +5 LSB/100 s | 864 | 864 | 95-104.5 s | change-driven reports appear; rate set by the ramp |
| transient, 9.5 s, every 600 s | 289 | 289 | 298.5-300.0 s | **the excursion was transmitted 0 times in 144 events** |
| transient, 28.5 s, every 600 s | 434 | 289 | 28.5-300.0 s | transmitted in 145 of 144 events; excursions longer than minInterval survive |
| noise +-3 LSB / +-50 | 548 | 292 | 12.0-300.0 s | sub-threshold noise nearly doubles the temperature rate |
| noise +-8 LSB / +-150 | 3127 | 1687 | 19.0-114.0 s | minimum observed spacing 19 s for a 10 s minimum |

Per-attribute protocol bounds over 24 h: **floor** 288 (one per 300 s), **ceiling**
8640 for temperature and 2880 for humidity (one per minimum interval). Every
measurement sits inside the bounds, which is why six of the ten `XFAIL` cases
are not protocol violations.

### 5.4 What the numbers say

- **Constant and slow-ramp inputs are optimal already.** 576 commands/day for
  two attributes, exactly one periodic report per attribute per maximum
  interval. There is nothing to improve here, and any correction must not
  change it.
- **The reportable change contributes nothing at slow rates.** A ramp of
  5 LSB/h is invisible next to a 300 s periodic report; only changes faster
  than maxInterval/change produce extra transmissions.
- **A 9.5 s transient is never delivered.** The excursion is detected, `prevData`
  advances, a 10 s minimum timer is armed, and by the time it fires the value is
  back - so the coordinator receives the reverted value. This is R1+R3+R4 in
  production shape, not a test artefact.
- **Noise below the threshold still raises the rate by 90 %** (288 -> 548) for
  temperature. Roughly a third of those extra reports repeat the previous value,
  which is purely an artefact: `prevData` advanced on detection, so the
  comparison baseline wanders with the noise instead of staying on the last
  reported value.
- **The minimum interval is not the observed minimum spacing.** With min 10 s the
  closest reports are 19 s apart - the R1 doubling, visible in production
  conditions rather than only in the synthetic case.

### 5.5 What is *not* established

- **No energy claim.** The number of wakes does not change (section 2.8), and
  the transmission count under changing or noisy input *increases* when R1 is
  fixed, because the device stops wasting the minimum interval. Fixing the
  reporting logic trades airtime for latency; it does not save energy. Any
  "improved battery life" statement about F04 would be unfounded.
- **No Equinox latency claim.** Nothing in this audit measured a coordinator's
  end-to-end latency, dashboard update time or state ageing. The latency
  improvement is bounded by the configuration (at most one `minInterval` per
  report, section 3 cases 1 and 2) and that is all that can be said.
- The counts above are a deterministic simulation of the production translation
  unit, not a radio measurement. Packet retries, APS fragmentation, poll
  failures and MCU wake latency are not modelled.

---

## 6. F06 documentation closure

Recorded here because it was part of this step; the edits are in
`docs/ROADMAP.md` and `docs/BATTERY_ESTIMATION.md`.

1. **F06 implementation accepted.** F06.1 (`get_battery_level()`,
   `src/app_battery.c:7-17`) is accepted on the independent regression result:
   233 cases, 216 pass, 10 xfail, 7 blocked, no unexpected result, with the
   battery suite at 33/33 pass.
2. **Original F06 scope restored and kept.** "Model-based battery percentage
   instead of linear mapping; document the curve and its assumptions" stands as
   written. What F06.1 delivered is the *mapping* half; chemistry-specific
   estimation is deferred on the four grounds in
   `BATTERY_ESTIMATION.md` §6.2, and the deferral is recorded as a deferral,
   not as completion.
3. **Execution order deviation recorded.** F06 was moved ahead of F04 by the
   orchestrator. F04, F05 and F07 keep their original scope; F05 and F07 keep
   their original status.
4. **Two different zeroes separated.** The attribute value 0 is *not* "zero
   battery capacity". Value 0 means the measured voltage is at or below the
   2200 mV lower anchor of the normalised window - a property of the map. A
   cell at 2200 mV is not empty; it is at the point where `voltage_detect()`
   protects the node. Zero *usable runtime for this product* is a third
   quantity, at the 2600 mV sensor gate. `BATTERY_ESTIMATION.md` §4.4 now
   states all three, and no longer describes 2200 mV as "0 % of capacity".

Not absorbed by F04: `BATTERY_ESTIMATION.md` §1.6 records two things as
belonging to "F04 or a dedicated decision" - the `0x64` power-on default of the
percentage attribute and the 100 mV quantisation of the voltage attribute.
Neither is a reporting defect; both change a published attribute value and need
their own decision. They stay open and out of F04.1.

---

## 7. Regression plan for F04.1

Not started. Recorded so the expectations are settled before any code moves.

| Case | Now | After the correction |
|---|---|---|
| 1 change after minInterval | XFAIL | PASS (report at ~199.6 s) |
| 2 change after minInterval, long | XFAIL | PASS (~3890 s) |
| 3 change before max deadline | XFAIL | PASS (deadline honoured) |
| 4 continuous changes | XFAIL | PASS (spacing ~minInterval) |
| 5 continuous changes, min 10 s | XFAIL | PASS |
| 6 transient change transmitted | XFAIL | PASS *or* reworded to a latency expectation - decide in F04.1, do not silently require it |
| 7 no repeated value | XFAIL | PASS for this scenario; the rationale must be narrowed to change-driven reports so it cannot be read as forbidding periodic repeats |
| 8 `prevData` on transmission | XFAIL | PASS |
| 9 maxInterval 0 enforces minInterval | XFAIL | PASS |
| 10 failed transmission | XFAIL | PASS (`ZCL_STA_INSUFFICIENT_SPACE` leaves the slot eligible) |
| blocked default-reset pair | BLOCKED | unchanged - it is decided in the SDK, and closing it needs a parser-level harness, not a reporting change |

New cases the correction needs, beyond the ten:

- both countdowns decrement while the *other* is pending (the R1 mechanism
  directly, not only through timing);
- max countdown survives a detected change (R2);
- submission failure leaves `minIntCnt`/`maxIntCnt` and `prevData` untouched
  and retries on the next wake (R5);
- reconfiguration while a min-mode timer is pending (R7);
- 24 h equivalent of section 5.3 so the profile counts cannot regress silently;
- the constant case must be asserted *unchanged* at 288/288 - the regression
  most likely to be introduced by a correction is extra reports when nothing
  moved.

Constraints for F04.1: no `reportCfgInfo_t` change, no NV item change, no change
to `app_sensor_get_period()`, no change to the reporting configuration, no SDK
edit. Build verification with `./scripts/build.sh` and a size comparison against
the like-for-like tree, as F06.1 did.

---

## 8. Sources

Normative:

1. Zigbee Alliance, *Zigbee Cluster Library*, document 07-5123, revision 8,
   December 2019, chapter document 14-0125. §2.5.7 Configure Reporting
   (§2.5.7.1.5 minimum interval, §2.5.7.1.6 maximum interval, §2.5.7.1.7
   reportable change, §2.5.7.2 effect on receipt); §2.5.11 Report Attributes.
   Revision 7 uses the same numbering; revision 6 numbered them §2.4.7.1.4 ff.
   Clause text quoted in section 1.2 is reproduced verbatim from revision 7/8.
2. The rev-8 sentence on `maxInterval = 0x0000` with `minInterval != 0xFFFF`
   ("there SHALL be no periodic reporting, but ... change-based reporting")
   is the basis for classifying case 9 as a defect.

Implementation and reference:

3. `tl_zigbee_sdk/zigbee/zcl/zcl.h:391-428` (`reportCfgInfo_t`, the SDK's own
   summary of the special values at `:394-397`), `zcl.c:1674-1716`
   (`zcl_reportAttrs`), `zcl.c:622-645` (`zcl_sendCmd`), `zcl.c:1793-1837`
   (`zcl_configReportHandler` and the special-value branch), `zcl_nv.c:61-95`
   (`zcl_reportingTab_save` / `_restore`).
4. `tl_zigbee_sdk/proj/os/ev_timer.c:121-155` (`ev_on_timer`), `:223-260`
   (`ev_timer_update`), `:300-330` (`ev_timer_process`);
   `tl_zigbee_sdk/proj/drivers/drv_pm.c:385-441` (sleep to nearest timer,
   wakeup accounting).
5. `src/zigbee/zcl/zcl_reporting.c` line references throughout section 2.
6. `src/app_main.c:207` (report_handler call site), `:292-301` (defaults);
   `src/app_sensor.c:685-731` (`app_sensor_get_period`);
   `src/include/app_cfg.h:44-47`; `src/include/stack_cfg.h:59`.
7. pvvx, *ZigbeeTLc*, tag `v0.1.4.1` = commit
   `893547711db9e1405f069792637c253f64a3c33d`:
   `src/reporting.c` `app_chk_report()`, `src/app_main.c` `app_task()`.
   <https://github.com/pvvx/ZigbeeTLc/tree/v0.1.4.1>
8. Digi, *Smart Energy Gateway User Guide*, "Reporting - Overview"
   (restatement of the minimum / maximum / reportable-change model).
   <https://docs.digi.com/resources/documentation/digidocs/90001931/reporting_reference/reporting_reference.html>
9. `tests/README.md` "Provenance of the reporting harness" and
   "Classification notes"; `tests/reporting/reporting_test.c`.
10. `docs/BATTERY_ESTIMATION.md` §1.5, §1.6, §4.4, §6.2, §10.
