# Ignition Control System — 3S-GTE ECU CPU1 (D151803-9651)

## Overview

The ignition system uses the D8X timer's CPR0 compare register to schedule coil events precisely in real time. Ignition advance is computed on every NE pulse inside `iv6_ne_process`, expressed as a time offset from the current ASR2 crank timestamp, and then programmed into CPR0. The `int_vector_9_ignition` interrupt fires when CPR0 matches TIMER, toggling the coil.

For a plain-language account see [how_the_ecu_works.md](how_the_ecu_works.md), sections 6 and 7.

**Coil driver (DOUT.0):**
- `DOUT.0 = 1` → coil charging (current building)
- `DOUT.0` going 1 → 0 → **spark**

The coil charges from one CPR0 event and fires at the next. Dwell is the time between them.

> **⚠ This document had the polarity reversed until 2026-12.** So did the
> `.asm` comments and names, now corrected: `ignition_schedule_charge` (was
> `ignition_schedule_off`) schedules the start of **charging** and
> `ignition_schedule_spark` (was `ignition_schedule_on`) schedules the **spark**. Four things in the code settle it: a stopped engine parks `DOUT.0`
> at 0 (charging would overheat the coil); while cranking it is set at position 5
> and cleared at position 0, which is 30° of dwell and a spark near 5° BTDC; the
> time passed to `ignition_schedule_charge` is the spark time *minus dwell*; and the
> bench stimulator (`igt.c`) times the falling edge as the spark.

**IGF (Ignition Feedback):** The spark confirmation signal from the igniter arrives on ASR0 and is monitored via IRQLL.4. Missing IGF events are counted and can trigger fuel cut.

---

## Timing Units

| Quantity | Resolution |
|---|---|
| TIMER, CPR0 | 4 µs per count |
| 16-bit timing value (`var_ign_advance_raw`, `var_ign_advance_max`) | 30°/256 = **0.1172° per count** |
| Byte timing value (`var_ign_timing_div_2`) | twice that, 0.234° per count |
| `dmatx_ign_obd` | four times that, 0.469° per count |

**Geometry.** NE gives 24 pulses per 720° engine cycle, so 30° of crank each: 6
positions × 4 cylinders. `var_ne_sum3` is the time for **180°**, and
`RPM = 7,500,000 / var_ne_sum3`. (Earlier versions of this document said 24 pulses
per revolution and 45°. That cannot be right: the RPM formula only works for 180°.)

**Angle to time.** One 256-count unit is one NE pulse, and 180° holds six of them,
which is where the `/6` in the code comes from:

```
offset (timer counts) = (value / 256) × (ne_sum3 / 6)
```

**Reference points** (`°BTDC = 0.1172 × value − 5.0`):

| 16-bit | Byte | OBD byte | Angle |
|---|---|---|---|
| 86 (0x56) | 43 (0x2B) | 75 (0x4B) | 5° BTDC |
| 128 (0x80) | 64 (0x40) | 85 (0x55) | 10° BTDC |
| 461 (0x1CD) | — | 168 | 49° BTDC, the maximum |

The two pairs of points in `convert.xlsx` that look contradictory, (75, 85) and
(86, 128), are the OBD and 16-bit columns of this table. A **larger value is more
advance** throughout.

---

## Hardware Signals

| Signal | Pin | Direction | Description |
|---|---|---|---|
| IGT | DOUT.0 | Output | Ignition trigger to igniter (coil on/off) |
| IGF | ASR0 | Input | Ignition feedback confirmation from igniter |
| CPR0 | — | Internal | Timer compare register for coil event scheduling |

---

## `iv6_ne_process` — Ignition Scheduling (called every NE pulse)

`iv6_ne_process` runs as a software interrupt (IV6) triggered by `int_vector_e_ne`. It performs NE period measurement, RPM calculation, knock processing, and ignition scheduling on every NE pulse, 24 per engine cycle.

The ignition scheduling section calculates timing at NE positions 1 and 3, and adjusts dwell at position 4:

### Position 4 — Dwell Adjustment

At NE position 4, below 1500 rpm and with `var_ignition_flags.2` clear, the start of charging is recalculated using the newest crank period. It can only be moved **earlier**, and only if charging has not already started. At 1500 rpm and above this step is skipped.

### Positions 1 and 3 — Compute Ignition Timing and Schedule the Coil

This is the main timing computation. It selects the appropriate advance value and computes the CPR0 offset for the spark event.

#### Step 1: Select base timing source

| Position | Timing source |
|---|---|
| 1 | `var_ign_base_advance_ramped` — the normal base angle, limited to rising 4 counts per pass |
| 3 | `var_ign_timing_div_2` — the value left by the position 1 pass |

If `var_ignition_flags.2` is set (cranking or very low RPM) none of this runs. The coil is switched directly by NE edges: charge at position 5, spark at position 0.

#### Step 2: Apply override conditions

| Condition | Override |
|---|---|
| `var_flags_46.7` set (CPU2 heartbeat or link failure) | 5° BTDC (86) |
| `var_flags_40.0` set (factory self-test) | normal computation |
| `var_flags_4D.3` set (default PIM) | 5° BTDC (86) |
| `var_flags_46.2` set (throttle closed) and TE1 grounded | 10° BTDC (128) |

#### Step 3: Apply the anti-jerk limit

```
timing = min(timing, var_ign_transient_limit)
```

This is an **upper** limit.

#### Step 4: Apply the retards

```
retarded = max(0, 2 × var_ign_base_advance − dmatx_total_retard)
timing   = min(2 × timing, retarded)
```

`dmatx_total_retard` is the **sum** of overrun retard, knock retard (`dmatx_knock_retard_applied`) and the limiter ramp, not knock alone. `calc_4ms_corrections` can also add 0x1A if the low nibble of `dmarx_diag_mode_243` is nonzero, but CPU2 only ever writes 0 there.

#### Step 5: Apply the maximum, then the idle trim

```
timing = min(timing, var_ign_advance_max)
timing = timing + var_ign_advance_trim − 0x55      ; per-cylinder idle smoothing, neutral 0x55
```

#### Step 6: Add the CPU2 pair byte, selected by crank position

The byte is **added**, and a larger value is more advance, so its effect is to
advance, despite the `retard` in the name. The pair is `0x00`/`0x1A` when
ECT > 61 °C, RPM ≥ 4000 and pressure ≥ about 57 kPa, and zero otherwise. The
result is 3.05° more advance on cylinder indices 0–2 than on index 3. The
selector is **crank position**, not an RPM band. `bg_ne_process_F108`:
```
if va_ne_count_2 >= 0x30:
    timing += dmarx_ign_cyl_advance_hi    ; CPU1 0x246
else:
    timing += dmarx_ign_cyl_advance_lo    ; CPU1 0x247
```

Both bytes arrive as one 16-bit slot: CPU2 stores them with a single
`st d, dmatx_ign_cyl_advance_pair` (`0x16D`-`0x16E`), picking a two-byte entry from
`table_rpm_ign_cyl_advance` by `var_flags_45` bit 1, or zero when the gating
flags are clear. So the pair is chosen on CPU2 by RPM, and *which of the two*
is applied is chosen on CPU1 by where the crank is.

This used to read "RPM and load-based advance angles computed by CPU2 from the
fuel/ignition maps", under the names `dmarx_ign_advance_hi`/`_lo`. That
predates the `+0xD9` offset correction.

#### Step 7: Apply maximum clamp

```
if timing > 0x1CD: timing = 0x1CD    ; 49° BTDC maximum
```

#### Step 8: Convert OBD format and store

```
dmatx_ign_obd = (timing >> 2) + 0x35
```

The code shifts twice (`shr d`, then `shr b`). °BTDC = 0.469 × byte − 29.8, the usual Toyota OBD1 scaling.

#### Step 9: Subtract a fixed 7 counts (0.8°) and clamp

```
timing -= 0x07
if timing < 0: timing = 0
```

#### Step 10: Choose the NE edge and convert to time

`loc_F1A1` works out which upcoming NE edge to time from (`var_ign_nr_pulses`), so that at least about 0.71 ms is left after it. `ignition_timing_to_cpr` then multiplies the remaining fraction by `ne_sum3`, and the result is divided by 6.

#### Step 11: Schedule charge and spark

```
charge = asr2_time + offset [+ ne_sum3] − 0x35 − var_ign_dwell   → ignition_schedule_charge
spark  = asr2_time + offset − 0x35                                      → ignition_schedule_spark
```

`0x35` is 212 µs, allowing for hardware delay. The spark is calculated again at the chosen NE edge, so it uses the newest speed measurement.

---

## `int_vector_9_ignition` — CPR0 Match Interrupt

Fires when TIMER matches CPR0. `LDOUT.0` shows which event just happened.

### `LDOUT.0 = 1` — charging has just started

1. Clear `var_ignition_flags.0`.
2. If `var_ignition_flags.5` is set, the spark time is already known: arm it with `ignition_arm_spark`.
3. Otherwise arm a spark 65 ms from now (`CPR0 += 16250`). The normal scheduling code replaces this. If it never does, because the engine has stalled, the spark still happens and the coil is not left energised.

### `LDOUT.0 = 0` — the spark has just fired

1. Save CPR0 in `var_ign_spark_time` (which is therefore the time of the **last spark**).
2. Unless the starter is running, call `ignition_calc_charge_start` to schedule the next charge, 180° on minus dwell.

### IGF monitoring

Once per spark, when the next charge starts, the IGF signal (ASR0 input) is checked. `var_igf_miss_count` is two separate byte counters: the high byte drives the fuel cut and the low byte (`igf_error_count` below) drives the fault code.

```
if IRQLL.4 set (IGF received):
    clear the fuel-cut flag (var_limiter_flags.4) and error flag (var_error_flags1.2)
    var_igf_miss_count high byte = 1, igf_error_count = 1
else:
    increment var_igf_miss_count high byte (clamped at 0xFF)
    if it is >= 5:
        set var_limiter_flags.4 → FUEL CUT (missing IGF)

    if var_4ms_cnt_ne_C2 < 0x3F (under 252 ms since the starter engaged),
       or RPM ≥ 3000 AND (battery < 8.9V OR starter on):
        igf_error_count = 1         ; this miss does not count
    else:
        if igf_error_count <= 1: var_4ms_cnt_igf_timer = 0
        increment igf_error_count (clamped at 0xFF)
        if igf_error_count >= 9 AND var_4ms_cnt_igf_timer >= 0x3F (252 ms):
            set var_error_flags1.2 (IGF missing error)
            set var_flags_4D.4 (too many missing IGF)
```

**Both counters restart at 1, not 0.** After a good spark, the *fourth* miss in a row cuts the fuel. The fault needs eight in a row, and at least 252 ms since the first of them.

**The battery and starter only matter at 3000 rpm and above.** There, a miss with the battery under 8.9 V (0x73) or the starter on is ignored and resets `igf_error_count`. Below 3000 rpm every miss counts, whatever the battery or starter is doing. Neither condition affects the fuel cut.

---

## `ignition_schedule_charge` — Schedule the Start of Charging

```
var_ign_next_cpr = X        ; requested charge start
di
if a charge is already armed and CPR0 is due within 16 µs or has passed:
    leave it alone          ; too late to change
else:
    DOUT.0 = 1 at CPR0 match
    CPR0 = var_ign_next_cpr, or now + 16 µs if that has passed
ei
```

## `ignition_schedule_spark` — Schedule the Spark

```
var_ign_next_cpr = D        ; requested spark time
di
if var_ignition_flags.3 set:   ; coil is charging
    DOUT.0 = 0 at CPR0 match   ; spark
else:
    set var_ignition_flags.5   ; remember it; IV9 arms it when charging starts
ei
```

## `ignition_timing_to_cpr` — Angle to Timer Units

```
; Entry: A = whole part, B = fraction
result = A × ne_sum3 (high byte) + (B × var_ign_ne_frac, high byte)
```

The caller divides by 6, because `ne_sum3` covers six NE pulses.

---

## `ignition_calc_charge_start` — Charge Start, With a Minimum Off Time

```
D -= var_ign_dwell                 ; charge start = spark time − dwell
if ne_sum3 >= 0x1D00:                     ; below about 1010 rpm
    schedule at D
else:
    off_time = D − var_ign_spark_time   ; time since the last spark
    if off_time / 2 >= var_ign_off_time_min: schedule at D
    else: schedule at var_ign_spark_time + 2 × var_ign_off_time_min
```

`var_ign_off_time_min` is the minimum coil-**off** time, 8 µs per count: 2.0 ms at 2000 rpm, 1.0 ms at 4000, 0.75 ms at 8000. It leaves the spark time to burn.

---

## `check_IGF_error` — IGT/IGF Timer Check

Called from the 4ms main loop. Monitors how long the ignition trigger has been active. If `var_flags_4D.4` is clear, resets `var_igt_timer`. Otherwise checks if the timer has exceeded 0x2E (about 184ms) and sets an error flag.

---

## Data Flow Diagram

```
CPU2 (ignition map calculations)
  │  dmatx_ign_cyl_advance_pair  ->  dmarx_ign_cyl_advance_hi / dmarx_ign_cyl_advance_lo
  │  (a pair chosen by RPM on CPU2, received via 4ms DMA)
  ▼
iv6_ne_process  [runs every NE pulse, 24 per engine cycle]
  │
  ├─ Select base advance: var_ign_base_advance_ramped (pos 1) or var_ign_timing_div_2 (pos 3)
  ├─ Fixed 5° or 10° BTDC if a fault or TE1 applies
  ├─ Take the lowest of: var_ign_transient_limit, base − dmatx_total_retard, var_ign_advance_max
  ├─ Add the per-cylinder idle trim
  ├─ Add dmarx_ign_cyl_advance_hi or _lo, by crank position (va_ne_count_2)
  ├─ Clamp to 49° BTDC max
  ├─ Encode OBD format → dmatx_ign_obd
  ├─ Convert to timer units: ignition_timing_to_cpr
  ├─ Add ASR2 crank timestamp: + var_asr2_time + ne_sum3 - 0x35
  │
  ├─ ignition_schedule_charge → CPR0 = charge time, DOUT.0=1 on match
  └─ ignition_schedule_spark  → CPR0 = spark time,  DOUT.0=0 on match

int_vector_9_ignition  [fires at each CPR0 match]
  │
  ├─ Spark just fired → schedule next charge via ignition_calc_charge_start
  ├─ Charge just started, spark time known → arm the spark
  └─ Charge just started, spark time not known → spark in 65ms (CPR0 += 16250)

IGF monitoring
  IRQLL.4 (ASR0 edge) → if missing:
    var_igf_miss_count++ → ≥5 (4th miss in a row) → FUEL CUT (var_limiter_flags.4)
    igf_error_count++   → ≥9 (8th in a row, ≥252 ms) → var_error_flags1.2 (IGF error flag)
```

---

## Dwell calculation (`loc_EA2D`, head of `calc_4ms_corrections`)

```
var_ign_dwell = table_dwell_battery(var_adc_battery)
                       * table_dwell_rpm(RPM) / 32      ; 4 µs units
var_ign_off_time_min    = table_ign_off_time_min_rpm(RPM)
```

Dwell is compensated for **both battery voltage and engine speed**, which is
the expected shape: a weaker battery charges the coil more slowly and needs
longer dwell, while the available window shrinks as RPM rises.

`var_adc_battery` **rises** with voltage (about 0.0774 V per count), and the table
output falls as it rises. (This section used to say the reading ran inversely to
voltage. It had taken the table's *output* values for ADC readings.) Results
range from about 8 ms at 10 V and 600 rpm to 3.4 ms at 14 V and 6000 rpm.

---

## Choosing the NE edge to time from (`loc_F1A1`)

`var_rpm_x_5p12 * 0xE9` is the angle the crank turns in about 0.71 ms. The code steps back one NE pulse at a time until at least that much angle is left between the edge and the spark, so there is always time to act. It does **not** limit the advance, as an earlier version of this section said.

---

## Misfire detection (`loc_ED91`)

Not strictly ignition, but it lives in `calc_4ms_corrections` alongside the
ignition corrections and feeds them.

The loop sums the four-entry `var_cyl_rough_cnt` array and divides by 4, so
it holds the **mean** roughness across the cylinders. It then selects one
cylinder with `((var_ne_count >> 4) + 2) & 3` — the cylinder field of the NE
counter, offset by two firing events, which is the cylinder whose combustion
corresponds to the crank interval just measured — and compares that
cylinder's count against the mean.

Comparing against the mean rather than a fixed threshold makes the test
**self-calibrating**: it detects one bad cylinder, not a generally rough
engine. `update_cyl_rpm_dev` produces the per-cylinder deviation the array
accumulates, and the counters decay by 9 per pass so old events fade.

---

## `update_fuel_transient` — not ignition

> **⚠ This function does not affect ignition timing.** Its output,
> `var_fuel_transient_out`, is only ever added to the injector pulse width (`E6BA`) and
> used to gate a trim learner (`D219`). It behaves like transient fuel
> compensation for fuel film on the port walls (inferred). Its inputs
> `dmarx_fuel_transient_unk_23F` and `dmarx_fuel_transient_rpm1`/`2` are RPM and
> coolant coefficients. It was called `update_ign_timing_blend` until 2026-12.

**When it runs.** Gated on `var_schedule_flag_41.3` through the `tbs`
self-re-arming one-shot. The bit is cleared by the injection scheduler
(`F31A`/`F365`), three NE pulses before every second injection, so in sequential
running this executes **once per crank revolution**. It is not on a 32 ms timer, as
this section used to say.

**Two paths, selected by `var_flags_44.5`:**

| bit5 | path |
|---|---|
| CLEAR | init/seed — seeds the delay line and zeroes the accumulators |
| SET | normal per-tick blend |

(The polarity is easy to get backwards: `tbbs` branches *if set*, and all
three gates in the function agree on the table above.)

### The delay line

`var_fuel_transient_hist0/1/2` are not three values but a **3-stage delay line**,
shifted once per qualifying tick at `loc_E907`:

```
hist2 <- hist1 <- hist0 <- new
```

The init path seeds all three to the *same* PIM-table baseline
(`table_pim_fuel_transient_seed(dmatx_pim)/2`), which is how you start a delay line so
it emits no false derivative on the first tick. Differences taken across
those stages are what make this a rate-of-change structure — the same idiom
as `calc_dmatx_pim`'s filter pair and `calc_iscv`'s smoothed-RPM pair.

### The blend arithmetic

```
term = (256 - coefficient) * |clamp excursion| / 512
```

- The **excursion** is how far a clamp moved `var_fuel_transient_hist0`; a
  `cmp d,#0100h` deadband discards small ones.
- The **coefficient** is `dmarx_fuel_transient_unk_23F`, or
  `dmarx_fuel_transient_rpm2` when the clamp pulled the value down.
- `neg a` **inverts** the coefficient, so a *smaller* one gives *more* weight.
- The `/512` is the subtle part: `mult_rDrX` leaves `D = D*X/256` and
  `X = MSW`, and the code takes **X**, discarding `D`. That is a `>>16`,
  which with the preceding `mul a,#80h` nets `/512` rather than `/256`.
  Note `mov x, d` means `D = X` — misreading it changes the scale by 2x.

`var_fuel_transient_accum` accumulates the term with **signed** saturation: on
overflow it loads `0x7FFF`, then if the sign flag is set an `inc a`/`inc b`
carries that to `0x8000`, i.e. −32768. Its *sign* later selects
`table_fuel_transient_rpm_pos` vs `table_fuel_transient_rpm_neg`.

### The crossfade and the output

`table_fuel_transient_weight` is a two-entry linear ramp (`0x1A`→`0x80`). The
first product is interpolated through it to give a weight, which
multiplies the *second* coefficient — `var_fuel_transient_pos` or
`var_fuel_transient_neg`, selected by `var_diag_errors_5.0`.

The result lands in **`var_fuel_transient_out`**, which is signed and has **two
consumers**:

1. the injector pulse-width chain, where it is added at stage 3 (see
   `fuel_calculation_system.md`);
2. an ISC/limiter gate near `loc_D228`, compared against `0xFFE7` (−25).

Neither is in the ignition path.

### `decay_fuel_transient_ect_term` — warm-up fuel term that fades

`var_fuel_transient_ect_term` is seeded **once**, on the init path, from
`table_ect_C185` (scaled through `scale_by_nv_trim_o2`, which folds in the
O2-learned NV trim) plus `table_ect_C17C`. Thereafter
`decay_fuel_transient_ect_term` subtracts 12 per qualifying tick down to 0, and the
value is added into the sum. A warm-up correction that bleeds out, and
the reason the seed and the decay sit on opposite sides of
`var_flags_44.5`.

**Not traced:** `table_fuel_transient_weight`'s and `table_ect_C185`/`C17C`'s
real-world units.

---

## Variable Reference

| Variable | Description |
|---|---|
| `var_ign_timing_div_2` | Current ignition advance (0.234°/count, 0x2B = 5° BTDC) |
| `var_ign_advance_raw` | Final advance, 0.1172°/count, after the 7-count offset |
| `var_ign_advance_trim` | Per-cylinder idle smoothing, neutral 0x55 |
| `var_ign_advance_max` | Maximum allowed advance (upper clamp) |
| `var_ign_transient_limit` | Anti-jerk **upper** limit |
| `var_ign_base_advance_ramped` | Normal base advance, slew-limited to +4 per pass and capped at 0x2B while the starter runs |
| `var_ign_base_advance` | Base advance from which the retards are subtracted |
| `var_ign_dwell` | Dwell time, 4 µs units |
| `var_ign_off_time_min` | Minimum coil-**off** time, 8 µs units |
| `var_ign_nr_pulses` | NE edges to wait before timing the spark |
| `var_ign_temp` | Temporary scratch variable used during timing computation |
| `var_ign_spark_time` | CPR0 value at the last **spark** |
| `var_ign_next_cpr` | Requested next CPR0 event time |
| `var_ign_ne_frac` | Fractional NE period for sub-degree timing resolution |
| `var_igf_miss_count` | Count of consecutive missing IGF signals (max 0xFF) |
| `var_igt_timer` | IGT active timer (detects stuck-on ignition) |
| `var_ignition_flags` | Ignition state flags (see below) |
| `dmarx_ign_cyl_advance_hi` (`0x246`) / `dmarx_ign_cyl_advance_lo` (`0x247`) | The two halves of CPU2's `dmatx_ign_cyl_advance_pair`. Added to the timing, so they advance it; `bg_ne_process_F108` applies the high byte when `va_ne_count_2 >= 0x30` and the low byte below that, adding it to the timing. Previously listed as `dmarx_ign_advance_hi`/`_lo`, "RPM advance, high/low RPM band" — wrong on the selector |
| `dmarx_ign_advance_hi_245` (`0x245`) | **Not ignition advance, despite the name.** It receives CPU2's `dmatx_ign_advance_hi_16C`, which has exactly one writer — `factory_selfcheck` stores the constant `0xC0` into it and nothing updates it afterwards. CPU1's only read is inside the ECT-threshold ladder in its own factory-test region, one of several unrelated candidates loaded into `A`. Both ends are self-test code; the name is a leftover from the pre-`+0xD9` era and should not be trusted |
| `dmatx_total_retard` | Sum of overrun, knock and limiter retards; also sent to CPU2 |
| `dmatx_ign_obd` | Ignition timing in OBD1 format (sent to CPU2 for diagnostics) |

### `var_ignition_flags` Bit Assignments

| Bit | Meaning |
|---|---|
| 0 | Charge start has been scheduled |
| 1 | Fallback 65 ms spark is armed |
| 2 | Cranking / very low RPM: coil switched directly by NE edges |
| 3 | Coil is charging |
| 4 | Fixed dwell timer active |
| 5 | Spark time known, to be armed when charging starts |
| 6 | Set/cleared by a debounce chain in `divide_d_by_x` (chunk C9DA) gated on `var_io_input1` bits 2/3 (undocumented signals) and startup timing; feeds into `var_flags_46.6` (ISCV fixed-opening override, see `idle_control_system.md`). Not otherwise consumed within ignition scheduling itself - found while tracing the C9DA chunk, not confirmed to affect ignition timing directly. |

### Error Flags

| Flag | Condition | Meaning |
|---|---|---|
| `var_limiter_flags.4` | IGF miss count ≥ 5 | Fuel cut due to missing IGF |
| `var_error_flags1.2` | IGF miss count ≥ 9 AND timer expired | IGF missing diagnostic error |
| `var_flags_4D.4` | IGF error latched | Too many IGF signals missing |

---

## Fault Modes and Override Conditions

| Fault | Timing override | Note |
|---|---|---|
| `var_flags_46.7` (CPU2 heartbeat or link failure) | 5° BTDC fixed | Fuel also goes to a fixed pulse width |
| `var_flags_4D.3` (default PIM value) | 5° BTDC fixed | MAP sensor fault |
| `var_flags_46.2` AND TE1 grounded | 10° BTDC fixed | For setting base timing |
| `var_ignition_flags.2` (cranking) | about 5° BTDC, from the NE edge | |
| IGF missing for 4 sparks in a row | Fuel cut | Misfire protection |

---

*Derived from IDA disassembly of D151803-9651 (CPU1), Toyota 3S-GTE ECU.*
