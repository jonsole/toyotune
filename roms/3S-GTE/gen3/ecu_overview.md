# The 3S-GTE Gen 3 ECU — an overview

**Toyota part 89861-17460 · Denso `D151803-9651` + `D151803-9661` · JDM SW20 MR2, 1993–94**

> **New here?** [how_the_ecu_works.md](how_the_ecu_works.md) explains sensing, fuel
> and ignition from start to finish in plain language, with worked numbers. This
> page is about how the ECU is built and the tricks in its code.

This is the front door to the Gen 3 documentation in this directory. It
describes what the ECU is, how it is put together, and which parts are worth
a second look. The per-subsystem write-ups go deeper; this one is meant to be
read start to finish, and every section ends with a pointer into them.

Code shown here is quoted from the annotated working copies —
`../D151803-9651/Claude/D151803-9651.asm` (CPU1) and
`../D151803-9661/Claude/D151803-9661.asm` (CPU2). Symbol names are stable;
line numbers are not, so search by label.

---

## The short version

It is a **three-processor** engine controller. The two main CPUs are 8-bit
Toshiba/Denso 8X parts; the third, a dedicated knock processor, is a
different architecture. Together they run speed-density fuelling with
dual-rate adaptive fuel trim, adaptive knock retard learned by engine speed, and
crank-angle-domain ignition scheduling done in hardware compare registers.

Strip away the resolution and that is the same functional architecture a
modern ECU uses. What separates them is bits, cells and clock — not concept.

| | |
|---|---|
| Processors | 3 — CPU1, CPU2 (both D8X), and a knock MCU of another architecture |
| ROM | 16 KB per CPU |
| Core | Toshiba/Denso 8X, "enhanced" variant (8 compare registers, serial DMA) |
| Timer | 19-bit, 4 µs per count (TIMERC/8) |
| Crank resolution | 24 NE pulses per 720° cycle, 30° of crank apart |
| Inter-CPU link | 1 MHz synchronous serial, DMA, 38 bytes CPU1→CPU2 and 34 back, every 4 ms |
| Fuelling | Speed-density (VE × MAP × RPM) — no air flow meter, unlike Gen 1/2 |
| Instruction set | M68HC11-derived, Denso-specific extensions |

---

## Three processors, not two

A second D8X was a standard option in Denso's range of the period rather than
a special measure: naturally-aspirated manual-transmission ECUs use one CPU,
while automatic-transmission and turbocharged ECUs use two. This one is
turbocharged, so it gets the pair — and a third processor besides.

```
        ┌──────────────┐   knock level (3-bit, PORTB)   ┌───────────┐
        │  Knock MCU   │ ─────────────────────────────► │           │
        │ (other arch) │ ◄───────────────────────────── │           │
        └──────────────┘   clock + TDC ref, DOUT.2 rst  │   CPU1    │
                                                        │  -9651    │
   piezo knock sensors ──►                              │           │
                                                        │ real-time │
                                                        └─────┬─────┘
                                                              │
                                     ASR2 / ASR3 serial DMA   │  38 bytes out
                                     1 MHz, 4 ms frame        │  34 back
                                                              │
                                                        ┌─────┴─────┐
                                                        │   CPU2    │
                                                        │  -9661    │
                                                        │           │
                                                        │   maps    │
                                                        └───────────┘
```

**CPU1 (`-9651`) owns everything with a deadline.** Ignition scheduling
(`iv6_ne_process`, `int_vector_9_ignition`), injector firing
(`injector_update`, `injector_drive`), the ADC scan
(`int_vector_1_serial_rx` and 14 per-channel handlers), idle valve control
(`calc_iscv`), knock integration (`knock_mcu_update`, `knock_processing`),
and the whole closed-loop lambda trim (`check_open_or_closed_loop` onwards).

**CPU2 (`-9661`) owns the arithmetic.** The base VE maps, the speed-density
load term (`calc_params`), ignition timing candidates
(`calc_ignition_timing`), boost control via the TVSV duty cycle, and the OBD
datastream (`update_odb_flags`). It runs no lambda control of its own — it
only receives CPU1's O2 reading to pack a rich/lean bit into a diagnostic
byte.

**The knock MCU** is a dedicated knock-processing device of a different
architecture from the two D8X CPUs, wired to the piezo sensors. It hands CPU1
a 3-bit knock level over `PORTB` — bits 3 and 4 active low, bit 5 active
high — clocked against the crank. `PORTB.1` carries the TDC cylinder-1
reference out to it, and CPU1 can hard-reset it by pulsing `DOUT.2` low for
about 12 µs.

The disassembly characterises CPU1's *side* of that interface in full. The
device on the other end is known only by its protocol.

What the split is *not* is a consequence of speed density by itself: the
naturally-aspirated Gen 3 ECU runs the same class of calculation in a single
CPU. It is the turbo application's additional load — larger maps, boost
control, and the corrections that come with them — that exhausts one 8-bit
part trying to hold hard real-time deadlines at the same time.

What makes the answer interesting is that it was **modular**: a second MCU, a
second ROM and an inter-CPU protocol, deployed across the range wherever an
application needed the headroom, rather than engineered specially for this
ECU.

> → `knock_sensor_system.md` § *Hardware Interface* for the PORTB pinout and
> reset timing; `session_journal.md` § *Architecture notes* for the CPU split.

---

## The inter-CPU link

The two CPUs share one physical DMA buffer, exchanged every 4 ms (38 bytes
CPU1→CPU2, 34 bytes back) over a 1 MHz synchronous serial link — `ASR2` receive (`0x81DE`),
`ASR3` transmit (`0x9200`). Each CPU sees the same buffer at a **different
base address**, and the offset depends on direction:

| Direction | Formula | Confirmed by |
|---|---|---|
| CPU2 → CPU1 (CPU2 `dmatx_*` = CPU1 `dmarx_*`) | `CPU1 = CPU2 + 0xD9` | derived from the DMA buffer registers (CPU2 `ASR3` = `0x14D`, CPU1 unpacks to `0x226`). The earlier `0xDA` was wrong by one; the names have since been corrected |
| CPU1 → CPU2 (CPU1 `dmatx_*` = CPU2 `dmarx_*`) | `CPU1 = CPU2 + 0x13B` | verified from hardware and from `dmatx_ect`/`dmarx_ect` (16-bit); **covers only the first 30 bytes** — the tail is copied to scattered flag addresses. Full trace in [dma_link_system.md](dma_link_system.md) |

The two offsets are not interchangeable: applied to a `dmatx` address,
`0xD9` lands inside CPU2's `var_serbus_rx` buffer rather than its DMA block,
resolving to an unrelated variable.

One further wrinkle: not every field in the frame is live: `dmarx_nv_baro` — CPU1's learned barometric trim —
is written into CPU2's buffer every single frame by the bulk receive copy and
read by absolutely nothing.

> → `fuel_calculation_system.md` § *The pulse-width chain, end to end* for the
> DMA load terms; `session_journal.md` § *CPU1<->CPU2 DMA cross-reference*.

---

## Time and angle

Everything real-time hangs off a 19-bit hardware timer running at **4 µs per
count** (TIMERC divided by 8), and NE gives 24 pulses per 720° engine
cycle, one every 30° of crank.

Ignition is computed in the NE interrupt as a *time offset* from the current
crank timestamp, then written into compare register `CPR0`. When the timer
matches, the hardware fires `int_vector_9_ignition`, which toggles the coil —
the CPU is not in the loop at the moment of the spark. `DOUT.0` high is
charging, and its falling edge is the spark; dwell is simply the interval between two
`CPR0` events, and the pending event is tracked by latching `DOM.0`.

Because 30° of crank is coarse for spark timing, advance is interpolated
*between* teeth. `ignition_timing_to_cpr` measures `var_ne_sum3` — the time for
the last 180° — and converts:

```
1 crank degree = ne_sum3 / 180   timer units (4 µs each)
```

carrying a fractional remainder term (`var_ign_ne_frac`) so the result is not
quantised to whole teeth. Resolution is 30°/256 = **0.117° per count**.
Spark confirmation comes back from the igniter as IGF on `ASR0`, monitored
via `IRQLL.4`; missed events are counted by `check_IGF_error` and can trigger
fuel cut.

A hardware detail that matters when reading the ASM: **`ASR0` reads and
writes are different registers.** Writing configures DMA; reading returns the
timer value latched at an I/O transition. It cannot be read-modify-written,
which is why both CPUs keep software shadows (`var_asr0n_shadow_1DD` on CPU1,
`var_asr0n_shadow_126` on CPU2).

The ADC is external, reached over the serial port (`SIN0`/`SOUT0`) as a
multiplexer: CPU1 sends a channel select and receives the result of the
*previously* requested channel, so every reading is one cycle stale by
construction. Channels run on a priority schedule: manifold pressure every 4 ms, throttle and
O2 every 8 ms, coolant and battery every 32 ms, air temperatures every 64–128 ms.

> → `ignition_system.md` § *Timing Units* and § *`iv6_ne_process`*;
> `adc_system.md` § *ADC Channel Map* and § *Scan Phases*;
> `../../docs/toshiba-8x-technical-reference.md` for the ASR0 asymmetry.

---

## Fuelling

Speed density arrived with this generation: the Gen 1 and Gen 2 SW20 ECUs
measure airflow directly with an air flow meter, while this one infers it.

CPU2 computes the load term — the base VE map (`map_c006_ve`) indexed by RPM
and MAP, multiplied by RPM and by MAP again, i.e. the classic
**VE × MAP × RPM** speed-density airflow estimate — and ships it to CPU1 as
`dmatx_ve_x_pim_x_rpm`. Two further correction terms travel with it: a
MAP-only VE correction (`table_ve_corr_map`) and a MAP × TPS bilinear
correction (`map_ve_corr_map_tps`), the latter forced to zero during idle
debounce.

The base pulse width does **not** come from that product, though. It comes from
`dmatx_scaled_ve`, a rescaled copy of the VE map value, which CPU1 multiplies by
pressure itself:

| # | Stage | Where |
|---|---|---|
| 1 | VE value × (1 + temperature and after-start enrichments) × air-temperature correction | `loc_E4B9` → `var_scaled_ve_tham` |
| 2 | × high-load enrichment × fuel trims (LTFT + STFT) | `apply_enrich_and_trims` |
| 3 | × predicted manifold pressure (`dmatx_pim`) with barometric correction | `calc_dmatx_pim` |
| 4 | + transient fuel term | `var_fuel_transient_out` |
| 5 | Per-cylinder trim tables; fixed width if PIM or CPU2 has failed | `loc_E6F6`, `loc_E729` |
| 6 | Optional halving of a full-cycle value | `var_ignition_flags.7` |
| 7 | Battery dead-time compensation (additive, per firing) | `var_inj_battery_adjust` |

The VE × MAP × RPM product feeds `calc_inj_pw_learned_corr`, a slow learned correction that
behaves like canister-purge compensation (inferred).

Stage 6's flag means *this value is a full-cycle width and must be halved
before use*:

```asm
        tbbc    bit7, var_ignition_flags, loc_F2BE
        shr     d                     ; halve the pulse width
```

Two details worth carrying from stage 7: anything below `0x0D` (52 µs) is
rejected by `injector_drive` as too short to be worth firing, and if the
injector is already open the code *extends* the current pulse rather than
restarting it.

The asymmetry that trips people up is that the trims are multiplicative and
applied once centrally at stage 2, the per-cylinder correction at stage 5 is
a separate multiplicative stage with its own tables, and the battery
compensation at stage 7 is additive and per-event. "Adding fuel" means three
different operations depending on where you do it.

> → `fuel_calculation_system.md` § *The pulse-width chain, end to end* for the
> full trace, and § *The ramp-limiter cluster* for the slow learned correction.

---

## Three fuel trims

This is where the ECU is better than its era suggests.

### Short-term — a jump-and-ramp controller

`var_lambda_integrator` is plain RAM, never persisted, forced back to its
`0x8000` neutral on reset events. The controller is at `closed_loop_CF56`–`loc_D04D`:

- **Jump** when the filtered O2 signal crosses between rich and lean.
- **Ramp** a small step every 16 ms while it stays on one side.
- Limits `0x1A00`–`0xE600`, which is ±20 %.

Step sizes come from tables by engine speed, load and direction. `update_fuel_trim_slow`,
does something else: it moves a *sustained* offset out of this
trim into `var_fuel_trim_slow`, which belongs to the slow correction above.

### Long-term — learned per load site

`nv_afr_trim_base` holds **seven** cells in battery-backed NV RAM (one for idle, six by
load), each stored with its complement, indexed by `var_pim2`
(manifold pressure, i.e. load) with interpolation between cells.
`read_nv_afr_trim` returns the first/idle cell directly when the throttle is
closed, and a neutral `0x80` when the trims are marked invalid.

The two are summed into one multiplier and applied once:

```asm
loc_E47B:
        push    x                       ; save the incoming pulse width
        jsr     read_nv_afr_trim        ; B = LTFT for this load cell (0x80 = neutral)
        clr     a
        add     b, var_lambda_integrator ; + STFT, the fast O2 integrator
        addc    a, #00h
        add     d, #0100h               ; + unity, so D = 1.0 + LTFT + STFT
        st      d, var_temp_w
        mov     s, x                    ; X = SP  (mov is src,dest)
        ld      x, x + 00h              ; X = the saved pulse width
        jsr     mult_rDrX_saturate      ; PW * (unity + LTFT + STFT)
```

### And a third, which isn't in that multiplier at all

`closed_loop_control` learns a slow global correction under tight conditions:
coolant 82.9–103.8 °C, off idle, RPM below 3200, battery at
least 11.4 V, CPU2 not requesting trim or
enrichment, and `var_trim_state == 4`. Voting is **started by an acceleration
transient** (`var_pim_trans_fast` ≥ 0x0C/0x0F), not by steady cruise, and the result
scales the transient fuel terms as well, so it looks like compensation for deposits
in the ports (inferred).

Inside that window it takes 17 O2 samples counted by `var_o2_vote_cnt`, votes
±1 per sample into `var_o2_vote_accum` from a `0x80` neutral, **discards the
first seven as settling**, then applies a majority verdict with a `0x7D`–`0x83`
deadband to move the stored value by exactly one step. It is kept as a
value-and-complement pair using the same integrity scheme as
`write_rB_nv_ram`.

CPU1 learns it but mostly *spends* it through CPU2: it travels as
`dmatx_nv_trim_o2`, and CPU2's `check_startup` uses it as a multiplier on an
ECT-indexed table to build the warm-up enrichment that
`decay_enrichment_unk_100` then bleeds away. That is exactly why it never
appears in CPU1's own multiplier.

Throwing away the settling window, requiring a majority, and moving one step
at a time is real statistical care: the loop is built not to learn garbage.

> → `fuel_calculation_system.md` § *Short-term vs long-term fuel trim*.

---

## Knock control

Retard is learned **per engine-speed band** (three of them, not per cylinder) and
persisted in battery-backed PRAM across ignition cycles.

`knock_mcu_update` runs on every NE pulse and
accumulates the knock MCU's 3-bit level into `var_knock_info` across two
crank positions, decoding at the third. `knock_processing` then integrates
the retard and compares it with the learned value for the current speed band
(`var_knock_rpm_band`) and CPU2's maximum for this load. CPU1 applies the result
itself, as `dmatx_knock_retard_applied`.

Recovery is deliberately slow: `var_knock_retard` falls by 2 counts (0.23°) each time
`var_cnt_knock_decay` reaches `0x40`. That counter ticks every 8 ms, so this is about
every **half second** (this page used to say 256 ms).

One knock path is disabled rather than removed: `var_knock_gate_168` is only
ever cleared and has no setter, so the branch guarding it can never be taken.

> → `knock_sensor_system.md` § *`knock_mcu_update`* and
> § *Retard Integration*; also § *`var_diag_errors_5.0` is not a
> knock flag*, which matters for reading the rest of the ROM.

---

## Idle control

`calc_iscv` computes the ISC valve duty target by summing five
flare/enrichment terms plus a load-switch-selected offset, producing
`var_iscv_target_rpm`; the RPM error against it becomes
`var_iscv_rpm_cmp_197`, consumed throughout the idle path. The valve is
driven from `CPR1`/`DOUT.1` — a zero target skips the pulse entirely.

Two things make this subsystem harder to read than it looks. First,
`calc_iscv` can be bypassed altogether by a fixed-opening override selected by
`var_flags_46.6`. Second, it is not called every 4 ms despite living in that
dispatch — the gate is a single `tbs`:

```asm
loc_D380:
        tbs     bit1, var_flags_44
        bne     loc_D3A5
        jsr     calc_iscv
```

There is no separate setter for that bit; the test sets it (see below).
`bg_ne_process_F3BE` clears it every 8th NE tooth, so `calc_iscv` recomputes
once per fixed crank-angle window.

There is also a learned idle trim in NV RAM, gated on idle being stable for
about **9.8 seconds** — a threshold of `0x99` on a 64 ms counter, not the
612 ms it would be on a 4 ms one.

> → `idle_control_system.md` § *`calc_iscv` — Structure*, § *Fixed-Opening
> Override* and § *The idle-trim gate*.

---

## Doing a lot with 16 KB

The ROM is full of tricks that only make sense when every byte counts.

### Self-re-arming one-shot gates

`tbs` on this core is a **destructive** test-and-set: it reports the bit's
previous state and then sets it, unconditionally. That makes a single
instruction into a complete "has this window elapsed" primitive — an ISR
clears the bit at a fixed crank angle, the first `tbs` after that both detects
it and re-locks it, and every later test in the same window correctly skips.
No flag variable, no compare, no branch to clear it again. The `loc_D380`
snippet above is the whole mechanism.

### Function fall-through

`negate_rD_mark`, `negate_rD_if_marked` and `negate_rD` are
three separately-named functions with no `ret` between them. Each falls
straight into the next:

```asm
negate_rD_mark:
        setb    bit0, var_diag_errors_5
;       (no ret — falls through)
negate_rD_if_marked:
        tbbc    bit0, var_diag_errors_5, locret_C4F0
;       (falls through)
negate_rD:
        neg     a
        neg     b
        subc    a, #00h
locret_C4F0:
        ret
```

So "set the flag" also unconditionally negates D, and "check the flag"
negates D only if an earlier call in the same computation set it. The result
is a disguised abs()-and-restore-sign idiom, reused all over the ROM — which
means **`var_diag_errors_5.0` is usually a "did we negate" remember-bit**, not
anything to do with the knock sensor. A call to either function is no evidence
of knock involvement: `calc_dmatx_pim` calls both, and is manifold-pressure
transient compensation.

### Variable aliasing

In one long span of the main loop (roughly `0xD931`–`0xE380`) the code
snapshots `var_flags_4E`, overwrites it with `var_trim_state`'s value, runs a
block of `tbbc`/`tbbs`/`setb`/`clrb` against it, then commits it back —
reusing one variable's instruction encodings for another's data. Bit tests
inside that span do not mean what their names say. A zero-byte `.equ` alias
(`var_trim_state_alias`) was added to make the reads honest.

### Deliberate saturation override

`mult_rDrX` clamps its own `D` output to `0xFFFF` whenever the high word is
nonzero. Several callers defeat that on purpose with `mov x, d`, taking the
high word instead — trading a coarser scale for keeping *some* magnitude
information rather than a flat pinned maximum. It is a hand-rolled substitute
for floating point, and it is used carefully.

Note the operand order in that last one: **`mov` is `src, dest`**, the
opposite of `ld`/`st`. `mov x, d` means `D = X`, and the scale factors in
`update_fuel_transient` and the VE-map candidate calculation depend on it.

> → `fuel_calculation_system.md` § *Critical: `mov` operand direction* and
> § *Critical: the `var_flags_4E` / `var_trim_state` alias`*;
> `../../docs/toshiba-8x-technical-reference.md` § *`tbs` instruction*.

---

## Where the era shows

Not in the architecture — in the arithmetic and the resolution.

Everything is hand-managed fixed point with manual scale tracking, and the
scale factors are load-bearing — a single multiply's operand order is worth a
factor of two in the result.
Tables are small; the long-term trim gets seven cells to describe the whole
load range. There is no MAF. And disabled features were switched off by
zeroing a constant rather than removing the code — `unk_14A` is permanently
zero, making its subtraction in the rev-limiter hysteresis check a no-op;
`var_knock_gate_168` is only ever cleared. Calibration by neutering.

---

## The verdict

The impressive thing is not any single feature — it is the **discipline**.
The control theory is current: PI control with a deadband, dual-rate adaptive
trim, knock learning, angle-domain scheduling handed to
hardware. The statistical hygiene in the third trim would not embarrass a
modern calibration. And the ROM-space idioms are the work of people who knew
the instruction set intimately and were counting cycles.

It reads like it was written by engineers who understood both control theory
and exactly what each cycle cost them, and who had to fit that into 16 KB
twice.

---

## A caveat on all of the above

The architecture and the interfaces are understood, and the fuel, ignition, knock
and sensor paths have been followed end to end. Many branch labels are still
unnamed (about 1100 `loc_` in CPU1 and 280 in CPU2), and the purpose of a few
variables is still inferred. So "not documented" in
this repo does not mean "not important" — it frequently means "not looked at
yet."

Read `session_journal.md` for current status and the pending list before
starting new work.

---

## Where to go next

In this directory:

| Document | Covers |
|---|---|
| [how_the_ecu_works.md](how_the_ecu_works.md) | Sensors, calculations, injection and ignition, start to finish, in plain language |
| [fuel_calculation_system.md](fuel_calculation_system.md) | Pulse-width chain, the trims, DMA load terms, the `mov` and aliasing traps |
| [dma_link_system.md](dma_link_system.md) | The inter-CPU serial DMA link, CPU1 → CPU2: registers, arming and completion on both ends, the unpack, every field's writer and reader, and the slots that don't add up |
| [ignition_system.md](ignition_system.md) | CPR scheduling, dwell, advance blending, misfire detection |
| [knock_sensor_system.md](knock_sensor_system.md) | Knock MCU protocol, retard and learning, the abs() idiom |
| [idle_control_system.md](idle_control_system.md) | ISCV target calculation, fixed-opening override, idle trim |
| [adc_system.md](adc_system.md) | Channel map, scan phases, sensor scaling, counter tick rates |
| [knock_mcu_update.ASM](knock_mcu_update.ASM) | A fully-annotated routine kept as the annotation-style reference |
| [session_journal.md](session_journal.md) | Chronological log and pending work |

The MCU itself is documented repo-wide, since every engine family here uses
the same core:

| Document | Covers |
|---|---|
| [toshiba-8x-technical-reference.md](../../docs/toshiba-8x-technical-reference.md) | Instruction set, opcode matrix, registers, ASR0 asymmetry |
| [toshiba-8x-reference-part1.md](../../docs/toshiba-8x-reference-part1.md) | Extended reference material |
| [toshiba-8x-reference-part2-appendix.md](../../docs/toshiba-8x-reference-part2-appendix.md) | Appendix |

---

*Derived from IDA disassembly of D151803-9651 and D151803-9661.*
