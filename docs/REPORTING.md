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
more often - so in the baseline most reporting decisions ride on wakes that
happen anyway. This section originally inferred from that arrangement that a
correction would not change the number of wakes. **The F04.1 measurement
contradicts the inference**: a slot now arms its timer at the earliest pending
event, which adds one timer expiry per reporting cycle, and converging on the
correct intervals changes how many cycles there are. The measured effect is in
section 9 - a 5.6 % increase in the constant case and a large increase under
noise. The inference was plausible and wrong; the measurement is what counts.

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
defects, costs no persistent-configuration change and no NV migration, and
preserves the acquisition architecture that F05 owns. Option B's only advantage -
clarity - is bought with the 268.4 s wrap and a migration. Option C corrects the
same defects but changes behaviours that F04 was not asked to change.

Estimated at audit time: four functions, roughly 40-70 changed lines in
`zcl_reporting.c`, no header change, no new RAM. The estimate was too optimistic
on two counts: the delivered change is larger (section 8) and it costs 8 bytes of
`.bss`, not zero. The build measurement supersedes the estimate.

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
| transient, 28.5 s, every 600 s | 434 | 289 | 28.5-300.0 s | 145 windows start in 24 h; transmitted for 145 of them (temperature) and 144 (humidity, whose 30 s minimum refuses one) |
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

- **No energy claim.** The transmission count under changing or noisy input
  *increases* when R1 is fixed, because the device stops wasting the minimum
  interval, and the wake count rises too (section 9). Fixing the reporting logic
  trades airtime for latency; it does not save energy. Any "improved battery
  life" statement about F04 would be unfounded, and the earlier inference in
  section 2.8 that the wake count would not move was wrong.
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

## 7. Regression plan for F04.1 (as executed)

The plan below was written before the code moved and is kept as written, with
the outcome of each row recorded in section 9.

| Case | Was | Outcome |
|---|---|---|
| 1 change after minInterval | XFAIL | PASS (report at 199.6 s) |
| 2 change after minInterval, long | XFAIL | PASS (3890.1 s) |
| 3 change before max deadline | XFAIL | PASS (323.1 s, next deadline kept) |
| 4 continuous changes | XFAIL | PASS (spacing 30.1 s) |
| 5 continuous changes, min 10 s | XFAIL | PASS (spacing 10.1 s) |
| 6 transient change transmitted | XFAIL | reworded to "eligible" and PASS; a non-eligible transient is pinned as *not required* |
| 7 no repeated value | XFAIL | reworded to "no change-driven repeat" and PASS |
| 8 `prevData` on transmission | XFAIL | PASS |
| 9 maxInterval 0 enforces minInterval | XFAIL | PASS (60.1 s spacing) |
| 10 failed transmission | XFAIL | PASS (backoff 1, 2, 4 ... 60 s, state preserved) |
| blocked default-reset pair | BLOCKED | unchanged |

Cases the correction added, all implemented:

- concurrent countdowns, asserted through a change that rides the minimum
  boundary (`change before minInterval`) rather than through timing alone;
- partial elapsed-time accounting, asserted by unbinding 1000 s and rebinding:
  the report lands 196 s later, not 300 s (`re-binding`);
- maximum-deadline preservation after a detected change (`change before max`);
- a 3600 s maximum, far beyond the 268.4 s tick wrap (`beyond the tick wrap`);
- cancellation, reconfiguration, removal and slot reuse;
- persistent and intermittent submission failures, and a failed multi-attribute
  batch retried as one command;
- ZCL invalid-value transitions (`0x8000`) and recovery;
- the 24 h profile as a separate reproducible suite (`./tests/run.sh profile`).

---

## 8. F04.1 implementation

The whole change is in `src/zigbee/zcl/zcl_reporting.c`. `reportCfgInfo_t`, the
NV item, the Zigbee configuration, `app_sensor_get_period()`, the acquisition
architecture and the Telink SDK are untouched.

| Requirement | How it is met |
|---|---|
| intervals measured from the last successful submission | countdowns are reloaded only in the commit branch, after `status == ZCL_STA_SUCCESS` |
| both countdowns concurrent | one timer per slot is armed at the *earliest* pending event, and its expiry is applied to **both** countdowns |
| elapsed time accounted before cancel/rearm | `reportTimerAccount()` runs immediately before every `reportAttrTimerStop()` / `reportAttrTimerArm()` pair |
| maximum deadline preserved on change | a detected change never stops a pending maximum countdown; it only makes the slot eligible once `minIntCnt` is already zero |
| value re-evaluated at submission time | `reportEntryDue()` runs again inside the dispatcher, against `prevData` |
| `prevData` and intervals only after success | commit branch only; the failure branch leaves both untouched |
| periodic reports with unchanged values | `maxIntCnt == 0` makes the slot due regardless of the value |
| minimum enforced when `maxInterval` is 0 | the old early-report bypass is gone; `maxIntCnt` is `0xFFFF` ("never") and `minIntCnt` still gates |
| disabled reporting and default reset | `maxInterval == 0xFFFF` is excluded from servicing; `zcl_reportCfgInfoEntryRst()` reloads the defaults and cancels the slot |
| reconciliation after reconfigure/remove/reuse | `zcl_reportCfgInfoEntryUpdate()` and `...Rst()` stop the slot and clear its retry state, but do **not** credit the discarded wait (F04.2, section 12.1); `...Clear()` stops it too, and the next `report_handler()` pass re-arms from the configuration |

**The elapsed-time source.** Not `clock_time()`. After deep sleep that counter
resumes where it stopped, so a difference across a sleep is not elapsed time.
The SDK timer layer already does this accounting correctly, including the sleep
duration fed back by `drv_pm_wakeupTimeUpdate()`, so elapsed time is taken from

```
elapsed_ms = timer.period - timer.timeout
```

which is exact at expiry and whole seconds mid-flight. No deadline ever compares
two absolute ticks, so the 268.4 s wrap of a 16 MHz `clock_time()` is irrelevant.

**Countdown encoding** (runtime only; the persisted fields keep their meaning):

- `minIntCnt` = seconds until a change becomes eligible; `0` means eligible now;
  `minInterval == 0` reloads it to `0`.
- `maxIntCnt` = seconds until the periodic deadline; `0` means due now;
  `maxInterval == 0` reloads it to `0xFFFF`, i.e. "never".

**Bounded dispatch.** `reportAttrs()` keeps each slot in a local `attempted[]`
and loops at most `ZCL_REPORTING_TABLE_NUM` (8) times, so:

- every slot is considered once per invocation, whatever the submission result;
- a failure cannot make the loop run again;
- at most 8 Report Attributes commands leave per invocation, one per group;
- the loop terminates even if the gather loop stops marking slots, because the
  `numAttr == 0` path also sets `attempted[first]`.

**Failure handling.** A rejected submission keeps `prevData`, `minIntCnt`,
`maxIntCnt` and the eligibility, and arms the slot for a retry after 1 s,
doubling per consecutive failure to a 60 s cap, cleared on success. A persistent
failure therefore becomes one command per minute instead of one per wake, and it
never spins: the retry is a timer, not a loop.

**Runtime state added:** `u8 retryLevel` per slot (the backoff level; `retrySec`
reuses the byte that held the obsolete `minOrMax` flag). The target build packs
structs, so this costs **8 bytes of `.bss`** (one per slot), measured rather than
assumed - the F04.0 estimate that no RAM would be needed was wrong on exactly
this point.

**Submission versus delivery** is unchanged and deliberate: only the submission
status of `zcl_sendReportAttrsCmd()` is consulted, reports still set the Disable
Default Response bit, and no ZCL-level or APS-level delivery confirmation is
inferred.

### 8.1 Reconfiguration restarts the reporting intervals (F04.2)

A Configure Reporting command, and a default reset, adopt the policy that the
intervals restart: the new `minInterval` and `maxInterval` count in full from the
moment the new configuration is applied, and the wait that was pending is
discarded without crediting the time it had already run.

The alternative - crediting the elapsed wait to the new intervals - was what the
F04.1 code did, and it is wrong for a longer minimum. Section 2.5.7.2 makes the
configuration effective on receipt and says nothing about a partially elapsed
interval transferring to the new configuration. Crediting turns a new 120 s
minimum into a report 71 s later, i.e. **inside the minimum the coordinator just
asked for**. Restarting cannot violate the new minimum, so it is the only
reading that is safe in both directions. Measured, not assumed: the same
scenario reports at **141.1 s** with crediting and at **190.1 s** with the
restarted interval.

Two things deliberately survive a reconfiguration:

- `prevData`. The last reported value describes the attribute, not the schedule.
  Resetting it would make the next dispatch send a value the coordinator already
  holds.
- Nothing else. `retrySec` and `retryLevel` belong to the discarded schedule and
  are cleared, so a backoff accumulated under the old configuration cannot delay
  a report under the new one.

`zcl_reportCfgInfoEntryRst()` follows the same policy, for the same reason.

Regression: `reporting/reconfigure at 70 s, min 120 s: next report at 190.1 s`
(`tests/reporting/reporting_test.c`). Configuration is 10 s / 300 s; the first
submission lands at 10.1 s; `minInterval` is raised to 120 s at 70 s; the value
changes at 80 s, inside the new minimum; the next submission is at 190.1 s. The
existing `reporting/reconfigure while pending: new minInterval governs` (60.1 s)
still passes.

### 8.2 The cancellation window (documented, not changed)

Two facts, both inherited from the pre-F04.1 design and neither corrected here:

1. **Deadline servicing is deferred by the batching delay.**
   `reportingTimerStart()` arms a one-shot 100 ms timer, so attributes that fall
   due together share one command. A deadline at `T` is therefore submitted at
   `T + 0.1 s`. The measured spacing is 300.1 s per cycle, which accumulates to
   about 28.8 s per attribute over a day. ZCL sets no tolerance on the maximum
   interval either way, and removing the batching would send one command per
   attribute instead of one per cluster.
2. **An excursion that reverts inside that window is not delivered.** The
   dispatcher re-reads the attribute at submission time (section 8), so a value
   that is already back at the last reported value when the command is built
   cannot be justified and is dropped. That window is ~100 ms wide.

This is **not** a statement that such a transient is unreachable. Expiry of the
minimum interval schedules the dispatcher by timer, independently of the
acquisition grid, so a value still present at the deadline is transmitted even if
no acquisition happens at that instant - which is why 144 of the 145 excursions
in the profile survive. Only an excursion that reverts within the batching delay
of the deadline is lost, and ZCL permits that: a transient need not be preserved
(section 1.7).

No code change is made for either point. The cancellation window is deferred
until hardware evidence establishes a practical problem; the cost of closing it
is a second attribute read plus a dispatch that may still race the revert.

### 8.3 Restoration of a persisted table (F04.2)

v1.0.10 persists `reportingTab` - `reportNum` and each entry, `minIntCnt`,
`maxIntCnt` and `prevData` included. `reportTimer[]` is runtime only, so
restoration is the single point where a persisted table meets runtime state that
may once have referred to another one.

- The persisted counters **resume**. Measured: an entry restored with
  `maxIntCnt = 200` reports at 200.1 s, not at 300.1 s, which is what reloading
  the configured intervals would have produced.
- `prevData` is preserved, so a value unchanged across the restart is not
  re-reported as a change.
- The runtime slots are reconciled in `zcl_reportingTabInit()`: any timer is
  stopped and `retrySec` / `retryLevel` are cleared, so no pending wait and no
  retry backoff from the previous life outlives the table it belonged to. This
  is defence in depth (at boot the slots are `.bss` and already zero) and costs
  14 bytes of flash, no RAM.

Regression: `reporting/restored v1.0.10 table: counters resume, retry state
cleared`, which also exercises the humidity path of section 9.5.


## 9. Measurements and expectation changes

Sections 9.1 to 9.4 are the F04.1 state; section 9.5 records what F04.2 changed

### 9.1 Host suite

| Suite | F04.0 | F04.1 |
|---|---|---|
| reporting | 10 pass, 10 xfail, 1 blocked | **29 pass, 0 xfail, 1 blocked** |
| acquisition | 17 pass | 17 pass |
| battery | 33 pass | 33 pass |
| sensor | 156 pass, 6 blocked | 156 pass, 6 blocked |
| total | 216 pass, 10 xfail, 7 blocked (233) | **235 pass, 0 xfail, 7 blocked (242)** |

No assertion was weakened. Two expectations were reworded, with reasons:

1. **"transient change: the change itself is transmitted"** became **"eligible:
   the change is transmitted"**, and a new case pins the ineligible variant as
   *not required*. ZCL compares the current value with the last reported one; an
   excursion that starts and ends inside the minimum interval may legitimately
   never reach the coordinator (section 1.7). The old name asserted a requirement
   that does not exist. The eligible case is still asserted, and now passes at
   199.6 s.
2. **"no report repeats the last value"** became **"no change-driven repeat of
   the last value"**, bounded by `maxInterval`. A repeat at the periodic boundary
   is exactly what section 1.6 requires, and the suite's own constant case
   asserts it. The scenario still catches the real artefact: with the defect, the
   repeat at 229.6 s arrived 199.5 s early, carried a value the coordinator
   already had, and the transient it was meant to deliver was lost.

### 9.2 Target build

TC32 1.3, board `0x15`, release date `2026-07-11`, compared against a
like-for-like build of the same tree with only `zcl_reporting.c` reverted:

| Metric | F04.0 | F04.1 | Delta |
|---|---|---|---|
| ELF text | 154,600 | 155,016 | **+416** |
| ELF data | 812 | 812 | 0 |
| ELF bss | 13,228 | 13,236 | **+8** |
| `_last_version.bin` | 155,428 | 155,844 | **+416** |
| `reportTimer[]` | 280 B (35 B/slot) | 288 B (36 B/slot) | +8 |

`./scripts/build.sh --verify` passes: the published artifacts in `bin/` are
byte-identical to the recorded hashes.

### 9.3 24 hour profile, before and after

Produced by `./tests/run.sh profile`, which builds the same driver against
`tests/profile/baseline/zcl_reporting_pre_f041.c` and against production code.
Deployed configuration; acquisition every 9.5 s; window `[0, 86400] s`,
inclusive. `wake` is sample wakes plus timer expiries.

| Input | cmds before | cmds after | temp recs before | temp recs after | wake before | wake after |
|---|---|---|---|---|---|---|
| constant | 576 | **576** | 288 | **288** | 10,247 | 10,823 |
| ramp slow (+5 LSB/h) | 576 | **576** | 288 | **288** | 10,247 | 10,501 |
| ramp fast (+5 LSB/100 s) | 1,728 | **1,728** | 864 | **864** | 12,551 | 11,690 |
| transient 9.5 s | 578 | 866 | 289 | 433 | 10,251 | 10,973 |
| transient 28.5 s | 723 | 867 | 434 | 434 | 10,541 | 10,975 |
| noise +-3 / +-50 | 840 | 2,236 | 548 | 1,946 | 10,775 | 13,859 |
| noise +-8 / +-150 | 4,814 | 7,021 | 3,127 | 4,870 | 18,723 | 22,880 |
| noise +-8, 1 submission in 50 fails | 4,814 | 7,164 | 3,062 | **4,870** | 18,723 | 23,162 |

What the numbers establish, and what they do not:

- **The constant-input periodic rate is preserved exactly.** 288 reports per
  attribute per day in both builds, i.e. one per 300 s. The boundary rule is the
  same for both: a submission counts when it happens at or before 86,400 s. After
  the correction the reports fall at `30.1 + k * 300.1 s`; `k = 287` gives
  86,158.8 s (inside) and `k = 288` gives 86,458.9 s (outside), so 288 reports.
  The baseline falls at `30.1 + k * 300.0 s`, also 288. Over a month the extra
  0.1 s per cycle accumulates to about three reports per attribute, and the gap
  is 300.1 s against a 300 s maximum: that 100 ms is the dispatcher delay
  (section 9.4), not a scheduling error, and ZCL sets no tolerance either way.
- **Transient delivery changed from never to (almost) always.** 144 of the 145
  9.5 s windows are now transmitted, against 0 before. The one refused is the
  window that starts at t = 0 and ends at 9.5 s, before the 10 s minimum has ever
  elapsed - which is correct, and is the "not eligible" case in the suite.
- **The 145-of-144 inconsistency is resolved, and it was a bookkeeping error in
  the F04.0 document, not in the firmware.** 145 excursion windows start inside
  24 h (the one at t = 0 included); the earlier text compared against a
  hard-coded 144. The harness now counts windows and prints them next to what was
  transmitted: 9.5 s windows 145, transmitted 144 (temperature); 28.5 s windows
  145, transmitted 145 (temperature) and 144 (humidity, whose 30 s minimum
  refuses one).
- **Noise costs a lot more airtime.** Sub-threshold noise (+-3 LSB against a
  reportable change of 5) goes from 840 to 2,236 commands a day, and
  above-threshold noise from 4,814 to 7,021. This is the correct consequence of
  comparing against the last *reported* value, which the baseline did not do: it
  advanced `prevData` on detection and thereby suppressed reports the protocol
  asks for. The honest reading is that the deployed reportable change
  (0.05 degC, 1 % RH) sits at or below the sensor noise floor, so the
  *configuration* is what makes the volume high. Changing it is a configuration
  decision, and F04 is not allowed to take it.
- **Submission failures stop losing data.** With one submission in fifty
  rejected, the baseline delivered 4,718 of 4,814 records and counted the rest as
  sent; the corrected build delivered all 7,021 records of its own clean run,
  using 143 retries. That is the measurable value of using the submission status.
- **The wake count rises, it does not stay flat.** +5.6 % in the constant case
  (10,247 to 10,823) because each slot now arms its timer at the earliest pending
  event, and much more under noise where there are more reports. The F04.0
  inference that wakes would not move was wrong (section 2.8).
- **No Equinox or energy claim.** Nothing here measures radio on-time, current,
  battery life, coordinator latency or dashboard freshness. Report volume is a
  proxy for airtime, not a measurement of it.

### 9.4 Remaining `XFAIL` and `BLOCKED`

- **`XFAIL`: none.** The reporting suite has no expected failures left.
- **`BLOCKED`: 1 in reporting, 6 in sensor, 7 in total** - unchanged in count and
  in kind. The reporting one is `minInterval 0xFFFF` with `maxInterval 0`: the
  pair is resolved in `tl_zigbee_sdk/zigbee/zcl/zcl.c:1806-1822` before the table
  is touched, so a table-level harness cannot observe it. It is not a defect -
  the SDK implements the required revert-to-default, which was checked by
  inspection - and closing it needs a parser-level harness, which is a test
  infrastructure task, not a reporting change.
- Known characteristic, not a defect: every submission happens 100 ms after its
  deadline, because `reportingTimerStart()` batches attributes that fall due
  together into one command. Keeping the batching costs that offset; dropping it
  would send one command per attribute.

### 9.5 After F04.2

| Check | F04.1 | F04.2 |
|---|---|---|
| reporting suite | 29 pass, 1 blocked (30) | **32 pass, 1 blocked (33)** |
| all suites | 235 pass, 7 blocked (242) | **238 pass, 7 blocked (245)** |
| ELF text | 155,016 | **155,048** (+32) |
| ELF data / bss | 812 / 13,236 | 812 / **13,236** (0) |
| `_last_version.bin` | 155,844 | **155,876** (+32) |

Three cases were added, none weakened: the reconfiguration restart (8.1), the
restored v1.0.10 table with its retry state (8.3), and a humidity invalidation
and recovery on the deployed uint16 attribute (`0xFFFF` then back to 4500,
reported at 30.1 s and 60.2 s and 209.1 s). The 24 h profile is unchanged by
F04.2 - no configuration is changed while it runs - so the table in section 9.3
still stands.

The profile driver now classifies its timer callbacks, which is what settles the
constant-input wake count. Columns: `slot` reporting-slot timer callbacks,
`disp` dispatcher callbacks (the batching delay), `minE` slot callbacks that were
armed for no longer than the entry's `minInterval`.

| constant input | `tWake` | `slot` | `disp` | `minE` |
|---|---|---|---|---|
| F04.0 baseline | 1,152 | 576 | 576 | 2 |
| F04.1 / F04.2 | **1,728** | **1,152** | 576 | **578** |

`tWake = slot + disp` in both builds. The increase is **+576 slot callbacks and
nothing else**: the dispatcher count is identical (one per command). `minE` goes
2 -> 578, and the 576 new ones are exactly the minimum-interval expiries, one per
periodic report per attribute (2 attributes x 288 reports). The two that were
already there are the initial arms at `t = 0`, which is why the floor is 2 and not
0. So the hypothesis holds on measurement, not on arithmetic.

Why they exist: after a submission the slot is re-armed at the **earliest**
pending event, which is the minimum interval, because that is the instant a
change becomes eligible. The baseline instead armed one timer at the maximum
deadline and re-evaluated only on an acquisition wake. The corrected build
therefore reaches the min boundary without waiting for the next 9.5 s sample,
which is what makes an excursion that straddles the boundary deliverable at all.
With constant input these expiries find nothing due, so they buy nothing in that
row - the cost is real and the benefit is elsewhere; scheduling is **not**
optimised in this phase.

The three counts are not interchangeable:

- **timer callbacks** - `slot` and `disp`, the software timers that actually run.
- **event-loop iterations** - `sWake + tWake`: each simulated event runs one
  `report_handler()` pass, exactly as one `app_task()` pass does.
- **physical MCU wake-ups** - **not modelled**. A real wake services every expired
  timer, and an expiry that coincides with an acquisition or a poll interval
  costs nothing extra. The harness models neither sleep, nor polling, nor that
  coalescing, so 1,728 is an upper bound on wake-ups and no energy, current or
  Equinox claim follows from it.

The deployed configuration is untouched: temperature 10 s / 300 s with a
reportable change of 5 (0.05 degC), humidity 30 s / 300 s with 100 (1 % RH),
read interval 10 s.

## 10. Hardware validation requirements

Nothing below has been run. Each row is a bench or network measurement that the
host suite cannot make, and none of them substitutes for another.

| # | Requirement | Why the host suite cannot settle it | Decision rule |
|---|---|---|---|
| 1 | Min/max spacing on a real coordinator over >= 24 h | the host models milliseconds exactly; real sleep, poll and MAC latency do not | >= 95 % of consecutive reports within [min, max + 1 s]; none below the minimum |
| 2 | Periodic reports with an unchanged value actually arrive | needs a real binding and a coordinator log | one report per maxInterval per attribute, value unchanged, no gaps |
| 3 | Airtime/energy cost of the corrected volume | the profile counts commands, not radio on-time or current | measure mean current in the constant and noise cases; compare against the v1.0.10 baseline build on the same hardware |
| 4 | Elapsed-time accounting across a sleep longer than one interval | the harness has no deep sleep and no tick wrap | a 3600 s maximum survives sleep; the report lands within 1 s of its deadline |
| 5 | Behaviour under real submission failure | `af_dataSend()` is stubbed | pull the coordinator during a reporting window; the change is delivered after rejoin, not lost |
| 6 | Transient handling on a real sensor | needs a controlled step, e.g. a warm finger | an excursion shorter than the minimum interval is *allowed* to be missed; one longer than it must be delivered |
| 7 | Invalid-value transitions (F02/F03 interaction) | needs a supply sweep | `0x8000` / `0xFFFF` appear on the attribute and recover, and the reporting schedule resumes without a burst |
| 8 | Reportable-change re-evaluation | needs the real noise floor and the real airtime cost | decide whether 0.05 degC / 1 % RH stays deployed; meaningful only after rows 3 and 6 |

Rows 3 and 8 together decide whether the deployed reportable change should be
raised. Neither can be answered by counting commands, and **row 8 is recorded as
an F08 hardware-validation task**, not as an F04 correction: F04 is not allowed to
change the configuration (section 9.5), and the volume seen in section 9.3 is a
consequence of a threshold that sits at or below the sensor noise floor, which is
a deployment decision.

---

## 11. Sources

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
9. `tests/README.md` "Provenance of the reporting harness", "Timer model, and
   what it does not model" and "Classification notes";
   `tests/reporting/reporting_test.c`.
10. `docs/BATTERY_ESTIMATION.md` §1.5, §1.6, §4.4, §6.2, §10.
11. `tests/profile/profile_test.c` (the 24 h driver) and
   `tests/profile/baseline/zcl_reporting_pre_f041.c` (the frozen pre-F04.1
   reference built against it). The measurements in section 9.3 come from
   `./tests/run.sh profile`.
