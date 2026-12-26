# Fuel Pulse-Width Calculation — 3S-GTE ECU CPU1 (D151803-9651)

## Overview

This covers the core base injector pulse-width calculation (`divide_d_by_x`
chunk @ `D931` and its continuation), upstream of the per-injector
dead-time/battery-voltage driver logic already documented in the journal's
"Injector system" section (`injector_drive`, `injectors_batch_update`, etc.).

For a plain-language account see [how_the_ecu_works.md](how_the_ecu_works.md), section 4.

> **⚠ Correction (2026-12).** This document was written on the assumption that
> `var_inj_pw_learned_corr` is the base pulse width. **It is not.** The base pulse width is
> `dmarx_scaled_ve` × enrichments × trims × `dmatx_pim`, computed at `loc_E4B9`,
> `apply_enrich_and_trims` and `calc_dmatx_pim`. `var_inj_pw_learned_corr` is a slow learned
> term, limited to 0–0x500 and divided by CPU2's airflow product, so its effect shrinks
> as airflow rises. That fits charcoal-canister purge compensation (inferred). The
> detailed traces of the `D931` code below are still valid as descriptions of what
> the code does; read "base pulse width" there as "slow learned correction".

---

## The pulse-width chain, end to end

The sections below dissect individual stages in depth. This one is the map:
how a pulse width gets from the sensors to the injector, and which stage owns
each correction. Read it first.

```
  CPU2: map_c006_ve ──► dmarx_scaled_ve = (VE + 51) × 8207 / 512
                              │
  (1) loc_E4B9                × (1 + sum of enrichments / 128)
                              × idle and lambda-state scaling
                              × manifold air temperature        ──► var_scaled_ve_tham
                              │
  (2) apply_enrich_and_trims  × (1 + dmarx_fuel_enrichment / 128)
                              × (0x100 + LTFT + STFT) / 512
                              │
      calc_dmatx_pim          × (dmatx_pim + (0x61 − baro) × 18)
                              │
  (3)                         + var_fuel_transient_out   (transient fuel, signed)
                              ▼  var_temp_w = "the" pulse width
  (4) loc_E6F6                × per-cylinder trim, then clamp to inj_pw_limits
                              ▼  var_inj_pw_array[0..3]
  (5) PIM or CPU2 failed? ──► fixed 0x0294 / 0x0AC8
                              ▼  var_inj_pw_inj1..4   (+ var_ignition_flags.7)
  (6) injector_update / injectors_batch_update
                              ▼
  (7) injector_drive          + var_inj_battery_adjust ──► CPRn compare closes the injector
```

### (1) Temperature and after-start enrichment — `loc_E4B9`

```
sum = 230 + 2×(231) + 4×(234) + 2×(233, idle only) + (236) − var_overrun_fuel_reduction
D   = dmarx_scaled_ve × (128 + sum) × 2 / 256
```

The numbers are the CPU1 addresses of CPU2's enrichment bytes; `230` is warm-up.
`var_overrun_fuel_reduction` is **subtracted**: it leans the mixture at small
throttle openings after an overrun. The slow learned term from `calc_inj_pw_learned_corr`
(chunk `D931`) enters separately, through the trim multiplier.

### (2) Fuel trims — `apply_enrich_and_trims` at `loc_E47B`

The one place both trims are applied, as a single multiplier:

```
multiplier = 0x0100 (unity) + read_nv_afr_trim(load) + var_lambda_integrator
                               └─ LTFT, NV, per-cell ┘  └─ STFT, volatile ─┘
```

then `mult_rDrX_saturate` / `divide_rD_32_saturate`, then
`ramp_limit_inj_pw`. See "Short-term vs long-term fuel trim" for which is
which and why it matters.

### (3) The transient fuel contribution

`var_fuel_transient_out`, produced by `update_fuel_transient`, is added just above
`loc_E6C7` with signed saturation - the sign of `var_fuel_transient_out` selects which of
the two add-and-clamp paths runs, clamping to 0 on underflow or 0xFFFF on
overflow. The result is stored to `var_temp_w` at `loc_E6CE` — **that is
"the" calculated pulse width**, the single value all four injectors are
derived from.

### (4) Per-injector trim — `loc_E6F6`

A four-iteration loop applying a per-cylinder correction:

```
PW_n = clamp( var_temp_w + (trim_table[n] * var_temp_w)/256 , inj_pw_limits )
```

Two trim tables exist and the choice is made just above, at `loc_E6DF`:

| Table | Selected when |
|---|---|
| `table_inj_pw_adj_C25B` | `var_flags_4E.1` clear — RPM below ~2240 |
| `table_inj_pw_adj_C25F` | `var_flags_4E.1` set — RPM at/above ~2450 |

(`var_flags_4E.1` is set/cleared with hysteresis by the RPM compares at
`loc_E6DD`/`loc_E6DF`; `var_flags_4E.0` is set from a PIM/ECT condition
just after.) The per-injector trim is **forced to zero** — `clr a` at
`loc_E70E` — while the factory self-test is running (`var_flags_40.0`) or
`var_flags_4E.0` is set, so all four injectors get the identical value.

Results land in `var_inj_pw_array`, a 4-word staging buffer, **not** directly
in the live registers.

### (5) Limp-home override, and the commit — `loc_E729`

Before committing, two conditions substitute a fixed pulse width for the
whole calculation:

- `var_flags_46.7` (CPU2 heartbeat or link failure), or
- `var_flags_4D.3` (running on the default PIM value)

in in which case every injector gets `0x0294` (2.6 ms) if `var_flags_46.2` says the
throttle is closed, or `0x0AC8` (11 ms) otherwise. Otherwise `update_injector_pw` copies
`var_inj_pw_array` into `var_inj_pw_inj1..4`.

Either way the copy runs with **interrupts disabled** (`di`/`ei`), so the NE
interrupt can never observe a half-updated set of pulse widths — worth
preserving if this code is ever modified.

### `var_ignition_flags.7` — "halve this pulse width"

Both commit paths above **set** `var_ignition_flags.7`; a third store path at
`loc_E423` (which clamps to 62500) **clears** it. The sole reader,
`bg_ne_process_F2BA`, does:

```
tbbc bit7, var_ignition_flags, loc_F2BE
shr  d                     ; halve the pulse width
```

So the bit means **"the value in `var_inj_pw_inj*` must be halved before
use"** — it distinguishes a full-cycle value from an already-per-event one.
It is *not* an "updated" flag, which is what its position among the other
status bits suggests.

### (6)-(7) Firing — `injector_update` / `injector_drive`

`injector_drive` rejects anything below `0x0D` (52 us) as too short to be
worth firing, adds `var_inj_battery_adjust` (injector dead-time compensation,
in 4 us units) and schedules the `CPRn` compare that closes the injector. If
the injector is already open it *extends* the existing pulse rather than
restarting it (`injector_on`). See the journal's "Injector system" section.

### What owns which correction

| Correction | Applied at | Stage |
|---|---|---|
| VE / fuel map | CPU2, arrives as `dmarx_scaled_ve` | before (1) |
| Warm-up, after-start, air temperature | `loc_E4B9` | (1) |
| High-load enrichment | `dmarx_fuel_enrichment` | (2) |
| Slow learned term | `calc_inj_pw_learned_corr` | (2) |
| Predicted MAP, barometric correction | `calc_dmatx_pim` | after (2) |
| LTFT (NV, per load cell) | `read_nv_afr_trim` | (2) |
| STFT (volatile O2 integrator) | `var_lambda_integrator` | (2) |
| Transient fuel term | `var_fuel_transient_out` | (3) |
| Per-cylinder trim | `table_inj_pw_adj_C25B/C25F` | (4) |
| Limp-home fixed PW | `loc_E729` | (5) |
| Full-cycle halving | `var_ignition_flags.7` | (6) |
| Battery/dead-time compensation | `var_inj_battery_adjust` | (7) |

Note the asymmetry that trips people up: **fuel trims are multiplicative and
applied once, centrally, at (2)** — while the per-cylinder trim at (4) is a
separate multiplicative stage with its own tables, and the battery
compensation at (7) is *additive* and applied per firing. Changing "fuelling"
means different things at each of those three points.

---

## Critical: `mov` operand direction

**The `mov` instruction is `mov src, dest` — the opposite of `ld`/`st`,
which are `dest, src`.** This is confirmed two independent ways: (1) the
technical reference's instruction table states `mov x, d` = "D ← X" and
`mov d, x` = "X ← D" explicitly; (2) the gold-standard `knock_mcu_update.ASM`
reference annotates `mov a, b` as "B = var_knock_info" where A held that
value, matching the table exactly; (3) `divide_d_by_x`'s own well-established
implementation only makes sense with this direction (e.g. its first `mov x, d`
must move the divisor from X into D for the normalization loop that follows,
not the reverse).

**Some comments in this ROM's disassembly still carry the reversed reading**
— e.g. `mov s, x` is commented "SP = X" in several places in the shared math
library (`table_rB_fixed_rA_interpolate` and others), when the correct
reading is "X = SP(+1)". These have not been swept and fixed. Re-derive `mov`
direction from the instruction table rather than trusting an existing comment
at face value.

---

## Critical: the `var_flags_4E` / `var_trim_state` alias

**Read this before touching any code in the range below, or misreading
`var_flags_4E` bit-tests is inevitable.**

For roughly the address range `0xD931`-`0xE380` (chunk `D931`, chunk `DC77`,
and several chunks after it, up to a restore point in chunk `E363`),
`var_flags_4E` is deliberately overwritten to hold `var_trim_state`'s value
and used purely as a scratch register, so the existing `tbbc`/`tbbs`/`setb`/
`clrb` instruction encodings (which hardcode `var_flags_4E` as their operand)
can be reused against `var_trim_state`'s bits instead of the assembler
emitting separate code for each. Confirmed by:

- Entry (`calc_inj_pw_learned_corr`): the *real* `var_flags_4E` is snapshotted to
  `var_flags_4E_copy2` and `var_flags_4F` to `var_flags_4F_copy2`, then
  `var_flags_4E` is overwritten with `var_trim_state`.
- Exit (`loc_DC77`): `var_flags_4E`'s current value is written back to
  `var_trim_state` - but `var_flags_4E` itself is *not* restored yet.
- The actual restore (`ld a, var_flags_4E_copy2; st a, var_flags_4E`)
  happens much later, around address `E37F` (inside chunk `E363`).
- A second, short-lived instance of the identical pattern appears right
  after that restore: `var_flags_4E` is re-aliased to `var_trim_state` just
  to call `update_fuel_trim_slow`, then immediately committed back and left alone.

**Practical effect:** every `var_flags_4E` bit reference between `D931` and
the `E37F`-ish restore point means `var_trim_state`, not flags_4E's usual
"operating mode flags" (closed loop / RPM low / ECT warm / etc). This
affects chunks `D931`, `DC77`, `DD38`, `DD59`, `E112`, and the start of
`E363`. `var_flags_46` (a different variable) is **not** aliased and keeps
its normal meaning throughout.

**A readability alias was added** for this: `var_trim_state_alias` (`.equ
var_flags_4E`, same address, zero bytes changed) declared next to
`var_flags_4E`'s own declaration. It's been applied to every reference this
session actually traced and confirmed: `calc_inj_pw_learned_corr`'s own body, `reset_pw_ramp_limiter`,
`ramp_limit_inj_pw`, `ramp_limit_inj_pw_simple`, and the full body of `update_fuel_trim_slow` (through
`locret_DB74`, including `clear_trim_state_bit2`/`clear_trim_state_bit0` - a short-lived instance of
the same trick called from a separate point later in the main loop, not
`D931`'s direct continuation). **Not yet applied:** `loc_DC77`'s body past
its entry commit, and chunks `DD38`/`DD59`/`E112`/start-of-`E363` - these
are provably still the same alias (no restore happens in between) but
haven't been read/traced, so the rename wasn't applied there to avoid
renaming code whose behavior isn't actually understood yet. Apply the same
rename once that code gets its own pass.

This pattern isn't unique to this one instance - watch for the same
save-current/load-other/operate/save-back/restore-original shape anywhere
`var_flags_4E` appears to be doing something inconsistent with its
documented bits. Confirmed: it recurs later in this same span with a
*different* variable, `unk_1CF` - see "Other aliasing instances found"
below.

---

## Structure (chunk `D931`)

### 1) Entry gating (`D931`-`D956`)

Using the trim_state alias: resets `var_cnt_6A` unless trim_state bits 6/5
and `var_lambda_avg` (0x76-0x8A window) indicate a specific stable-trim
condition. Consumer found (in `update_fuel_trim_slow`'s body, called from the second,
short-lived alias instance much later in the main loop): `loc_DB34` checks
`cmp #03h, var_cnt_6A` before deciding whether to set trim_state.5, i.e.
`var_cnt_6A` gates a "this stable-trim condition has held for at least 3
ticks" check.

### 2) Open-loop vs closed-loop path selection (`D956`-`D989`)

Gated on:
- `var_cnt_EA` (warm-up elapsed)
- `var_io_input1.5` (diagnostic check mode - skip if active)
- ECT, against a trim_state-dependent threshold (0xE1 or 0xE3)
- CPU2 enrichment request flags - **five** bytes, OR'd together, any nonzero
  forcing the fallback/open-loop path. The code is a straight run:
  `dmarx_enrichment_unk_231`, `_232`, `_233`, `dmarx_warmup_enrichment_230`,
  `dmarx_enrichment_unk_236`, then `bne open_loop_mode_D0A9`. This list
  previously named only three of the five, one of them as `dmarx_idle_enrich`,
  which is not a symbol in any ROM
- `var_flags_40.7`
- `var_flags_46.1` (the *real* closed-loop flag, not aliased)
- `dmarx_status1_242 == 0x40` (this was described as "nominal idle duty"; it is
  CPU2's status byte — see the corrected row below — if already at that value,
  skip the closed-loop-specific init)

Calls `init_pw_closed_loop` (closed-loop init: `var_pw_loop_mode = 0xC8`) or `init_pw_open_loop`
(open-loop init: `var_pw_loop_mode = 0`), both of which fall into shared code
resetting `unk_1C0` and `unk_1C6` (`= 0xCCCD`, see the ramp-limiter
constant below).

### 3) VE-map candidate calculation (`D998`-`DA10`)

Multiplies CPU2's DMA'd VE-map words - `dmarx_ve_corr_map`, `dmarx_ve_corr_map_tps`,
`dmarx_ve_x_pim_x_rpm` - by a fixed constant (`0x1EB8`) via `mult_rDrX` (16x16→32
unsigned multiply, `D = D*X/256`, `X` = the product's high word/overflow
indicator).

At several points the code deliberately substitutes a multiply's high word
(from `X`, via `mov x, d` meaning `D = X`) in place of the normal
`/256`-scaled result. Reading `mov` the wrong way round here makes it look
like a harmless copy of the scaled result instead. Specifically:
after the second `mult_rDrX` (by `dmarx_ve_x_pim_x_rpm`), the high word is
compared against `dmarx_ve_corr_map_tps`; if it exceeds it, the excess is scaled
by a `0xC8/256` (~78%) factor via `mult_rArX` and divided into
`dmarx_ve_corr_map`, with the quotient checked against `200`. Both the
"exceeds" and "doesn't exceed" paths converge on a second `mult_rDrX` (by
`dmarx_ve_x_pim_x_rpm` again) whose high word is divided by either
`dmarx_ve_corr_map+dmarx_ve_corr_map_tps` or `dmarx_ve_corr_map_tps` alone, producing the
final candidate stored in `unk_1C0`. The `0xC8`/`200` value doubles as a
tag carried in `var_pw_loop_mode` for the two paths.

**Why the high-word substitution:** `mult_rDrX` doesn't just
return an overflow indicator in `X` - it **auto-saturates its own `D`
output to `0xFFFF`** whenever the high word is nonzero (confirmed by
reading its body: it checks the MSW and clips `D` before returning). The
`mov x, d` substitutions here are the caller deliberately **overriding that
lossy clip**: instead of accepting a flat `0xFFFF` (all magnitude
information lost), the code recovers the true proportional value from the
high word - a coarser but still-meaningful scale - whenever the fine-scale
(`/256`) result would otherwise have pinned to max. This is a deliberate,
sensible fixed-point technique (falling back to a wider/coarser scale to
preserve dynamic range), not an oddity.

**Which DMA word is which:** cross-referenced against CPU2's ROM
(`D151803-9661`, working copy now at `3S-GTE/D151803-9661/Claude/`). CPU1
and CPU2 share the same physical DMA buffer at a fixed address offset
(CPU1_addr = CPU2_addr + `0xD9`). **This paragraph used to say `0xDA`,
"confirmed via three independent already-cross-named variable pairs", and
explained away "a 1-byte discrepancy specifically in this region" as a
likely padding/alignment byte. That discrepancy WAS the error.** Several
`dmarx_*` names sat on the wrong byte of a 16-bit variable, so the modal
name difference came out one too high; the offset is derived from the DMA
hardware registers in `dma_link_system.md`, and the names have since been
shifted onto the variables they actually receive. The three words matched
by structural position (three consecutive word-sized DMA slots on both
sides, so position-matching was
used instead of the numeric formula):

| CPU1 name | CPU2 name | CPU2 computation |
|---|---|---|
| `dmarx_ve_corr_map` | `dmatx_ve_corr_map` | `table_ve_corr_map` lookup indexed by `dmarx_pim2` (MAP, received from CPU1), `/32` - a MAP-only VE/fuel correction table. Computed inside `calc_ignition_timing`, not `calc_params` - see that ASM's own header comments |
| `dmarx_ve_corr_map_tps` | `dmatx_ve_corr_map_tps` | `map_ve_corr_map_tps` bilinear lookup indexed by `dmarx_pim2` (MAP) and `dmarx_tps` (TPS, from CPU1), `/32` - forced to 0 when `dmarx_var_flags_46.2` is set (CPU1's idle-debounce flag, relayed back to CPU2 via DMA). Also computed inside `calc_ignition_timing` |
| `dmarx_ve_x_pim_x_rpm` | `dmatx_ve_x_pim_x_rpm` (= `var_ve_x_pim_x_rpm`, saturated) | `var_map_ve` (CPU2's base VE map, `map_c006_ve`, indexed by RPM and MAP) multiplied by `var_rpm_x_5p12` and by `dmarx_pim2/16`, i.e. **VE × MAP × RPM** - the classic speed-density airflow/load term |

**Separate from the three DMA words above:** CPU1's
`dmarx_scaled_ve` (`0x022C`) = CPU2's `dmatx_scaled_ve` (`0x0153`, verified
via the `0xD9` offset formula) - `mult_rDrX_saturate(var_map_ve + 51 (decimal),
0x200F)`, a differently-rescaled copy of the base VE map. Consumed
on CPU1's side in chunk `CE6C`'s accel/idle-enrichment scaling
(`divide_d_by_x:loc_E4EB`, as a `mult_rDrX` operand), not by
`calc_inj_pw_learned_corr` at all - i.e. it's separate from the airflow product this section otherwise covers. It is
the one the pulse width is actually built from.

`calc_params`'s five single-byte transient-fuel/status DMA outputs all match
CPU1 counterparts exactly via the `0xD9` offset formula. These are RPM
and coolant coefficients for the transient fuel term (named `ign_timing_*` until 2026-12).

| CPU1 name | CPU2 name | CPU2 computation |
|---|---|---|
| `dmarx_fuel_transient_rpm1` | `dmatx_fuel_transient_rpm1` | `table_fuel_transient_rpm1(RPM)` - chosen instead of `dmatx_fuel_transient_rpm2` by CPU1's `update_fuel_transient` when `var_diag_errors_5.0` is set at that point in its own computation - **not** a knock-sensor fault despite the flag's name; the flag is a generic abs() remember-bit, see `knock_sensor_system.md` |
| `dmarx_fuel_transient_rpm2` | `dmatx_fuel_transient_rpm2` | `table_fuel_transient_rpm2(RPM)` - same fallback role, substituted for `dmatx_fuel_transient_unk_166` |
| `dmarx_status1_242` | `dmatx_status1_169` | **CORRECTED.** This row read `dmarx_iscv_duty` / `dmatx_iscv_duty`, "`table_C376_rpm(RPM)/32` — base/nominal ISCV duty". There is no ISCV-duty field in this block. That reading came from the CPU2→CPU1 offset being off by one (`+0xDA` rather than `+0xD9`), which lands a byte early and makes CPU2's status byte look like a flat calibration value — see the offset derivation in `dma_link_system.md` |
| `dmarx_fuel_transient_unk_23F` | `dmatx_fuel_transient_unk_166` | `(table_C356_rpm(RPM) * table_C36A_ect(ECT))/64`, saturated |
| `dmarx_unk_240` | `dmatx_unk_167` | `(table_C360_rpm(RPM) * table_C370_ect(ECT))/64`, saturated |

`update_fuel_transient`, CPU1's consumer of the four coefficients, has since been partially traced (see
session_journal.md): a PIM-table-baseline-vs-clamp update involving
`var_fuel_transient_accum`/`12B`/`12D`/`12F` state, self-re-armed to run once per crank revolution via
`var_schedule_flag_41.3`'s `tbs`-based one-shot gate (see that variable's
ASM declaration comment for the mechanism).
The fallback-vs-primary selection is **not** knock-sensor
fault handling despite `var_diag_errors_5.0`'s name and the function's
proximity to real knock code - `negate_rD_mark`/
`negate_rD_if_marked` are a repo-wide reused negate/abs() idiom
(see their own header comment and session_journal.md's architecture notes),
and `update_fuel_transient` uses that bit purely as its own local "did the clamped
PIM-baseline value drop since last tick" signal. The middle blend's exact
arithmetic (the `mul`/`mult_rDrX`/`mov` sequence around `table_fuel_transient_weight`) wasn't
fully re-derived with confidence and is still open CPU1 work.

So this calculation uses a **speed-density airflow product**, but not to produce the
base pulse width (see the correction at the top): CPU2 looks up VE from a MAP/RPM table, forms the
VE×MAP×RPM product as the primary load term (`dmarx_ve_x_pim_x_rpm`), and
supplies two MAP-based correction/reference tables alongside it
(`dmarx_ve_corr_map`, `dmarx_ve_corr_map_tps`) that CPU1's `calc_inj_pw_learned_corr` uses as
the comparison/reference and correction terms in section 3 above. The
specific thresholds
(`200`, the `0xC8/256` ratio) and exactly what physical quantity the final
`unk_1C0` candidate represents are also not confirmed.

### 4) Rate-limited blend (`DA10`-`DA60`)

Every ~488ms (`var_4ms_cnt_B5 >= 0x7A`): nudges `var_inj_pw_learned_corr` by
`+0x0C`/`-0x02` based on `var_lambda_integrator` vs `var_adc_lambda`'s
sign, clamped via `inj_pw_learned_corr_limits` (range `0x0000`-`0x0500`, i.e.
0-~5.12ms of injector time - matches known PW constants elsewhere, e.g.
`injector_prime_warm`'s `0x04E2`/`0x09C4`). In closed-loop mode
(`var_pw_loop_mode == 0xC8`) also overwrites `unk_1C0` with `var_adc_lambda` itself.
Then calls `ramp_limit_inj_pw_simple` when `var_adc_lambda` (**not**
`var_inj_pw_learned_corr` - see "The ramp-limiter cluster" below) is below `0x4D`.

**Confirmed: the `var_lambda_integrator` threshold checks (`cmp #66h,
var_lambda_integrator` / `cmp #76h, var_lambda_integrator`) are high-byte-only
comparisons.** Checked the assembler source (`roms/d8x_assembler/instruction.py`):
`cmp #nn, nn` encodes as opcode `0x79` with two 8-bit operands (immediate,
direct-page address) - a genuine 8-bit compare against a single byte, not
the full 16-bit variable. Since `var_lambda_integrator` is `0x8000` at
stoich, thresholds `0x66`/`0x76` (as a high byte) correspond to roughly
`0x6600`-`0x76FF` - both below stoich, consistent with the lean-side
interpretation used above.

### 5) Hand-off to `loc_DC77`

Commits the trim_state alias back to `var_trim_state` but does not yet
restore the real `var_flags_4E`. `loc_DC77` and its continuation
(`DD38`/`DD59`) turned out to be a **different kind of code entirely** -
not fuel-pulse-width calculation, but a periodic I/O-debounce and
diagnostic/error-flag-checking phase of the main loop. Full detail in the
header comment above `loc_DC77` in the ASM; summary:

- Two RPM-hysteresis blocks updating `var_flags_4F.0` and resetting the
  `var_4ms_cnt_B6`/`var_4ms_cnt_B7` debounce timers (shared with `calc_iscv`
  and chunk `D3A5`).
- **A third, independent instance of the aliasing trick**, this time
  aliasing `var_flags_4E` to `unk_1CF` (not `var_trim_state`) - see
  "Other aliasing instances found" below.
- `loc_DD59` jumps to `loc_E112`, not yet traced.
- `update_diag_obd` (reached via `jsr` from a *different*, later point in the main
  loop - the short second `var_trim_state`-alias instance that also calls
  `update_fuel_trim_slow`) wraps a long run of O2-signal/lambda/coolant-sensor
  diagnostic checks in its own `unk_1CF` alias instance, and uses two
  helpers: `check_cnt_187_window` (resets `var_cnt_187`, sets
  `var_flags_4F.7` if outside `[3, 0x131)`) and `inc_cnt_187` (saturating
  increment of `var_cnt_187`).

---

## Other aliasing instances found

Beyond `var_trim_state`, the `var_flags_4E`-as-scratch trick recurs with
**at least one other variable**: `unk_1CF`, in two confirmed short-lived
windows within the `DC77`/`DD38`/`DD69` diagnostic phase (a battery/starter
latch, and an O2-heater/lambda latch). A matching `unk_1CF_alias` `.equ`
was added next to `unk_1CF`'s declaration and applied to both windows.
`unk_1CF` itself wasn't renamed to something more meaningful - unlike
`var_trim_state`, it has no pre-existing identity to borrow, and might
simply be a generic local scratch bitfield rather than "impersonating" a
specific other variable.

**Resolved: `var_flags_4E_copy_2`** (note the underscore; genuinely
distinct from `var_flags_4E_copy2`, which the `var_trim_state` alias uses)
is **not** a protect-across-a-big-window mechanism, and does **not**
threaten the "real `var_flags_4E`" interpretations used in chunks
`C9DA`/`CB1E`/`D1DD`/`D3A5`, `calc_iscv`, or `calc_4ms_corrections`.

It's a **last-known-good real-value cache**: refreshed with the current
real `var_flags_4E` at multiple independent points (confirmed at chunk
`CB1E`'s `loc_CD0B`, right after the boost-limit-flag update, and again at
`calc_4ms_corrections`' `loc_EF48`), and consulted/restored at other points
(the continuation right after chunk `C9DA`, and `loc_DF2A` inside the
`DC77`/`DD69` diagnostic phase) whenever code needs a valid real value that
isn't otherwise fresh - typically because `var_flags_4E` is mid-excursion
for a different purpose (the `var_trim_state` or `unk_1CF` aliases). Each
write simply refreshes the cache for whichever read happens next in
execution order; it is not one dedicated write paired with one specific
later read, which is why its read/write sites don't line up in a simple
1:1 sequence when read in file/address order. Confirmed by reading the
code immediately following the `loc_DF2A` restore: it uses
`var_flags_4E.7` exactly as documented (boost-limit/overpressure error),
consistent with a genuine real value having been restored there.

---

## The ramp-limiter cluster (`reset_pw_ramp_limiter`/`init_pw_closed_loop`/`init_pw_open_loop`/`ramp_limit_inj_pw`/`ramp_limit_inj_pw_simple`)

All five functions share a `0xCCCD` constant, which in Q16 fixed point is
`0xCCCD / 0x10000 ≈ 0.8` - an ~80%-per-step exponential approach, i.e. a
rate limiter that lets the working pulse-width move only ~20% of the way
toward a new target each time it's applied, rather than jumping straight to
it. This is a very standard technique to avoid abrupt injector pulse-width
steps causing driveability issues.

- **`reset_pw_ramp_limiter`**: resets `var_pw_ramp_ratio`/`var_inj_pw_learned_corr`/`var_fuel_trim_slow` all to
  `0xCCCD`, and clears `var_trim_state.5` (via the alias). Called from
  `loc_DA94`'s area (not deep-dived) - likely on a mode transition that
  should discard the ramp state entirely.
- **`init_pw_closed_loop`/`init_pw_open_loop`**: see above (path init).
- **`ramp_limit_inj_pw`**: the main blend step, called every ~488ms from
  `calc_inj_pw_learned_corr`'s continuation, and once more directly from
  `calc_inj_pw_learned_corr` itself in a "diagnostic only" mode (see `trim_state.4`
  below). Fully traced - see "Branch-by-branch trace" below for the
  complete walkthrough.
- **`ramp_limit_inj_pw_simple`**: a shorter, single-path variant of the same
  pattern: `D = var_inj_pw_learned_corr / (var_fuel_trim_slow - 0xCCCD)` via `divide_d_by_x`,
  then `+/-0xCCCD`-adjusted (sign depending on whether the divide's error
  flag fired) and stored to `var_pw_ramp_ratio`. Also sets/clears `var_trim_state.2`
  (via the alias) based on a `0xC7AE` threshold.

  It is called from `loc_DA58` when **`var_adc_lambda` (signed lambda sensor
  voltage) is below `0x4D`** — note the gate tests lambda, not
  `var_inj_pw_learned_corr`. `X` is loaded from
  `var_adc_lambda` at `loc_DA17` and never reloaded before the `loc_DA58`
  gate - `var_inj_pw_learned_corr` is loaded into `D` in that same block for an
  unrelated small lambda-driven nudge (`+0x0C`/`-0x02`, clamped via
  `inj_pw_learned_corr_limits`) that has already completed by the time the gate is
  checked.

### Branch-by-branch trace of `ramp_limit_inj_pw`

Entry: `X = unk_1C0` (the current candidate), `trim_state` bits 0/1/3/4 are
read/written throughout (via the alias - real `var_flags_4E` bits, not
`var_trim_state`'s own documented meaning during this span).

1. **`trim_state.4` set on entry** (checked again, unchanged, at `loc_DBDB`
   since nothing between clears it): "diagnostic-only" mode. Computes
   `D = var_pw_ramp_ratio - 0xCCCD`, error-flags via `negate_rD_mark` if
   negative (ratio below nominal), then `D = mult_rDrX(D, unk_1C0)`
   (deviation scaled by the candidate) `+/- 0xCCCD` (sign per whether the
   error flag fired), and exits via `loc_DC3A` **without** touching
   `var_inj_pw_learned_corr`/`unk_1C0`/`unk_1C6` - the computed `D` is left for the
   *caller* to consume. `calc_inj_pw_learned_corr`'s `loc_D9FA` is exactly this
   caller: it force-sets `var_inj_pw_learned_corr` itself, sets `trim_state.4`, calls
   `ramp_limit_inj_pw`, then stores the returned `D` into `var_fuel_trim_slow`.
   `loc_DC3A` clears `trim_state.4` - the flag is "consumed" by being
   handled once.
2. **`trim_state.4` clear + `unk_1C0 == var_inj_pw_learned_corr`** (candidate
   unchanged since last call): fast path, `D = var_fuel_trim_slow` (last
   carried-forward value), skips straight to the ceiling check
   (`loc_DBDE`) - no ratio/error-flag pass runs at all.
3. **`trim_state.4` clear + candidate changed**: runs the same
   ratio-deviation computation as case 1, then falls into the ceiling
   check with the freshly-computed `D`.
4. **`loc_DBDE`** compares `D` against `var_pw_ramp_ceiling` (see below for what this
   is):
   - `D <= var_pw_ramp_ceiling`: falls into `loc_DBF1` (blend-toward-ceiling).
   - `D > var_pw_ramp_ceiling`, `trim_state` bits 0 **and** 1 both set, and `var_fuel_trim_slow`
     (the prior carried-forward value) is **not** itself already above
     `var_pw_ramp_ceiling`: also falls into `loc_DBF1`.
   - `D > var_pw_ramp_ceiling` and (`trim_state.0` clear **or** `trim_state.1` clear):
     simplest exit (`loc_DC35`/`DC37`) - clears `trim_state.3`, stores `D`
     into `unk_1C6`, done. `var_inj_pw_learned_corr`/`unk_1C0`/`var_fuel_trim_slow` untouched.
   - `D > var_pw_ramp_ceiling` **and** `var_fuel_trim_slow` also already `> var_pw_ramp_ceiling` (sustained
     over-ceiling): `loc_DC24` - in closed-loop mode (`var_pw_loop_mode == 0xC8`)
     only, resets `unk_1C0` back to `var_inj_pw_learned_corr` (discards the stale
     candidate); either way clears `trim_state.3` and stores the original
     `loc_DBDE`-entry `D` (the candidate/blend value itself, **not** the
     ceiling) into `unk_1C6`.
5. **`loc_DBF1`** (blend-toward-ceiling): sets `trim_state.3`, computes
   `X = 0xCCCD - var_pw_ramp_ceiling`, `D = 0xCCCD - var_pw_ramp_ratio`.
   - `var_pw_ramp_ratio >= 0xCCCD` (at/above nominal ratio): `D = var_inj_pw_learned_corr`
     unchanged, skip the divide.
   - `var_pw_ramp_ratio < 0xCCCD` (below nominal): `D = (0xCCCD-var_pw_ramp_ratio) /
     (0xCCCD-var_pw_ramp_ceiling)` via `divide_d_by_x`, clamped to `[0,0x0500]` via
     `inj_pw_learned_corr_limits`, and stored into **`unk_1C0`** - the candidate itself
     gets refined here, not just `var_inj_pw_learned_corr`.

     Either way: if `trim_state.0` is clear, commits `D` to
     `var_inj_pw_learned_corr` and stashes the ceiling (`var_pw_ramp_ceiling`, popped back off
     the stack) into `var_fuel_trim_slow`; if `trim_state.0` is set, both are left
     alone. `unk_1C6` always ends up holding the ceiling value (`var_pw_ramp_ceiling`)
     on this path, regardless of `trim_state.0`.

**Key finding (revised).** `unk_1C0`/`unk_1C6` do **not** have single fixed
identities ("the candidate" / "the ceiling"). Each gets overwritten with a
different one of {fresh VE-map candidate, `var_adc_lambda`, the `var_pw_ramp_ceiling`
ceiling, the ratio-deviation result, `var_inj_pw_learned_corr`} depending on which
branch runs - see the Variable Reference below for the full per-branch
inventory. For those two, a clean rename isn't available because there
isn't one to find.

**`0x1C4` was originally in that list and has since been taken out of it.**
It is `var_fuel_trim_slow`, a long-term fuel trim, and the evidence is a
complete control law rather than a single site: neutral `0xCCCD`, coarse
`+/-0x07AE` when `var_lambda_avg` leaves the `0x4D..0xB3` deadband, fine
`+/-0x0010` gated on the STFT sitting past its `0x85`/`0x76` rails,
saturating at `0`/`0xFFFF`, and applied as a divisor on `var_inj_pw_learned_corr`.
The two writes inside `ramp_limit_inj_pw` that prompted the original "no
fixed identity" reading are the limiter acting *on* that trim, not rival
meanings for the slot:

- `loc_DC17` stores the popped `var_pw_ramp_ceiling` back into it - a **clamp**.
  `var_pw_ramp_ceiling` is expressed in the same `0xCCCD`-biased space (`loc_DBF1`
  computes `0xCCCD-var_pw_ramp_ceiling` as its divisor), and `loc_DBDE` reads `0x1C4`
  only to ask whether it already exceeds that ceiling.
- `calc_inj_pw_learned_corr` at `ROM:DA0D` stores `ramp_limit_inj_pw`'s returned
  `D` - the rate-limited value written back.

`var_pw_ramp_ratio` (was `unk_1C2`) and `var_pw_ramp_ceiling` (was `unk_1C8`)
have since been named too, on the same test: every site agrees on the role.
The ratio is set to the `0xCCCD` neutral by `reset_pw_ramp_limiter`, written
from `ramp_limit_inj_pw_simple`'s output, and read only as the ratio; the
ceiling is only ever an upper bound. The earlier reasoning here - that no
short name beat this doc's prose - undervalued a name's worth for navigating
22k lines, and the ceiling's name deliberately claims its ROLE, not its
producer, which is still only partly traced.

So of the five, three are named (`var_pw_ramp_ratio`, `var_fuel_trim_slow`,
`var_pw_ramp_ceiling`) and two are not (`unk_1C0`, `unk_1C6`), because those
two genuinely have no fixed identity to name.

**`var_pw_ramp_ceiling`'s producer - RESOLVED:** its immediate write site is `loc_E6A8`
(`st d, var_pw_ramp_ceiling`), fed by a `dmatx_pim`/`var_pim2`-linked computation, which
confirms the "MAP/PIM-pressure-linked" characterization used above. That
computation sits at the tail of **`calc_dmatx_pim`** (
`~E551`-`E6B0`+, 350+ bytes).

An earlier pass guessed that function was a "knock/PIM-linked limiting
calculation, possibly boost/overpressure-related". **That was wrong.** It is
manifold-pressure transient compensation: its single exit stores to
`dmatx_pim`, the value CPU2 fuels from. The `negate_rD_mark` /
`negate_rD_if_marked` calls that suggested knock involvement are only
the generic abs()/restore-sign primitive those functions actually implement -
they carry no knock meaning here, and the old `var_unk_knk_*` names on its
state came from the same mistake.

Briefly: a MAP sensor lags the real manifold event, so the ECU also builds a
throttle-derived pressure estimate (`var_pim_tps_est`), filters it twice at
different rates (`var_pim_est_fast`, `var_pim_est_slow`), and uses the
divergence between those filters as a "load is changing" measure that
corrects `var_pim2` on its way to `dmatx_pim`. `var_pw_ramp_ceiling` is simply where one
intermediate of that computation lands for `ramp_limit_inj_pw`'s purposes.

See `calc_dmatx_pim`'s own header in the disassembly for the full chain, and
`session_journal.md` for the renames this produced.

**Consequence for fuel trim:** the same function publishes
`var_pim_trans_fast`, and `closed_loop_control` refuses to run trim learning
while that indicates a transient - the standard "freeze fuel trim through a
transient" rule. Any future work on this ECU's short-term vs long-term trim
split should start from there.

---

### Which sibling ROMs have this subsystem

| ROM | vehicle / CPU | ramp limiter | slow trim |
|-----|---------------|--------------|-----------|
| `D151803-9651` | SW20 MR2 Gen 3, CPU1 | yes | `var_fuel_trim_slow` @ `0x1C4` |
| `D151804-0461` | JDM ST205, CPU1 | yes | `var_fuel_trim_slow` @ `0x1BC` |
| `D151804-0481` | UK ST205, CPU1 | **absent** | **absent** |

`0461` is an instruction-for-instruction match on the control law - the same
`0xCCCD` neutral, the same `+/-0x07AE` coarse step and `0x4D..0xB3` deadband,
the same `+/-0x0010` fine step gated on `0x85`/`0x76`, the same saturation -
and its `jsr ramp_limit_inj_pw` / `st d, <trim>` pairing is identical. Only
the RAM address moves.

**`0481` genuinely does not have it**, and that is worth stating carefully
because "not found" has been wrong three times in this repo's history. The
claim rests on the ROM image, not the disassembly - `0481`'s `.asm` has ~1300
more `.db` lines than `0461`'s, so a symbol search alone would prove nothing:

- The byte pair `CC CD` does not occur **anywhere** in `D151804-0481`'s 16 KB
  image. The `0xCCCD` neutral is therefore not present at all.
- A fuzzy byte scan (slide `0461`'s function bytes over all of `0481`, score
  by matching bytes) puts `ramp_limit_inj_pw_simple` at 16% and
  `reset_pw_ramp_limiter` at 32% - at or below the noise floor.
- The controls that make those numbers meaningful: the same scan finds
  `ramp_fuel_enrich_rpm` at 100%, `scale_by_nv_trim_o2` at 92%,
  `validate_nv_trim_o2` at 77% and `apply_enrich_and_trims` at 49%, each as
  the top hit at its true address, each clearly ahead of its runner-up.
- Structurally: `0461` has six `jsr` sites into the limiter, `0481` has zero,
  and `0481` has no `var_inj_pw_learned_corr` or `var_trim_state` either. Both ROMs
  have the same 21 `div` sites, so the shared maths library is intact - this
  is a missing subsystem, not a differently-built disassembly.

Note the porting tool cannot see this on its own: `normalise_operand` keeps
numeric immediates deliberately, so a sibling that kept the code but changed
a calibration constant would fail to match for the same reason a sibling that
dropped the code entirely does. Distinguishing the two takes the byte-level
check above.

## Injection dispatch, enrichment and cut — the surrounding logic

### Sequential dispatch (`bg_ne_process_F2D2`)

One injector is fired per crank event, in **strict rotation**: the cylinder
index is `var_inj_active & 3`, used to index both `table_injector_control`
(the port and bit) and `var_inj_pw_inj1` (stepped by 2, since the pulse
widths are words). `var_inj_active` then advances mod 4.

Note this means injectors are driven **by rotation, not by cylinder
identity** — worth knowing before assuming a fixed injector-to-cylinder map.
The fire is skipped unless `var_inj_sched_ne` matches `va_ne_count_2`, and
range-checked against `0x35` and a low-nibble limit of 5.

### Overrun / light-throttle fuel reduction (`loc_CECD`)

```
var_overrun_fuel_reduction = table_overrun_fuel_reduction_tps(var_tps) * var_overrun_fuel_mult
```

a throttle-position lookup scaled by a multiplier that **decays** — the tail
subtracts `0x13` from `var_overrun_fuel_mult` every pass. The result is
**subtracted** from the enrichment sum, so this is a reduction that fades away, not an
enrichment.

It also consumes `var_flags_1DC` bit 1 under `di`/`ei`, testing the original
byte for exactly `0x02` — the "injector_update ran since I last looked, and
nothing else touched this byte" handshake.

### Overrun fuel cut (`loc_CE8C`)

A chain of gates, all of which must pass: starter not running, RPM above the
cranking band, `var_flags_4E.2` (ECT above ~75 °C), throttle-closed debounce
met, road speed >= `0x19` (25 km/h), and **`var_limiter_flags == 10011111b`
exactly**.

That last one is an equality test on the whole byte, not a bit test, so *any*
other limiter state blocks overrun cut. A second group of thresholds — speed,
RPM, `var_tps_delta`, `var_tps`, `dmatx_pim` — then selects between the two
accept paths.

### Lambda step selection (`loc_CFC9`)

The step comes from `table_lambda_step`, read five bytes at a time into
`var_lambda_step`. The **sign of the error selects which group of five** —
the pointer is advanced past the first group when the value is negative — so
rich and lean use different step schedules. That asymmetry is deliberate: the
loop responds differently to over- and under-fuelling.

### Battery compensation (`loc_E3D9`)

The pulse width is scaled by `table_inj_battery_comp`, indexed by
`var_adc_battery`. That variable **rises** with voltage and the table output falls as
it rises: a weaker supply opens the injector more slowly and so needs a longer pulse. The ignition side does exactly the same thing for
dwell; see `ignition_system.md`.

---

## Short-term vs long-term fuel trim

Both exist, and both are applied at one place: `apply_enrich_and_trims`'s `loc_E47B`
assembles a single multiplier and applies it to the injector pulse width.

```
multiplier = 0x0100 (unity)
           + read_nv_afr_trim(load)   <- LONG-term  (LTFT)
           + var_lambda_integrator    <- SHORT-term (STFT)
```

**STFT - `var_lambda_integrator`.** The fast O2 feedback integrator. Plain
RAM, never written to NV, forced back to its `0x8000` neutral on reset
events (`loc_D04F`).

Its controller is at **`closed_loop_CF56`–`loc_D04D`**, a jump-and-ramp loop:

- **Jump** when `var_adc_lambda` changes sign (`var_flags_44.4`), sized by
  `table_lambda_step` and the RPM tables `C231`/`C23D`.
- **Ramp** otherwise, every 16 ms (`var_schedule_flag_41.5`).
- Clamped to `0x1A00`–`0xE600` by `ram_62_limits`, i.e. ±20 %.

`check_open_or_closed_loop` decides whether it runs. It needs ECT ≥ `0xC4`
(51 °C), no limiter, no link failure (`46.7`), no default PIM, CPU2 status bit 6
clear, `var_inj_pw_inj1` > `0xAF` and an active O2 signal.

**`update_fuel_trim_slow` is not that controller**, though this section used to say so.
It moves a *sustained* STFT offset into `var_fuel_trim_slow`: when `var_lambda_avg`
leaves `0x4D`–`0xB3` it steps the slow trim by `0x07AE` and takes `0x0F5C` back out of
the integrator, and between those limits it creeps by `0x0010`.

**LTFT - the `nv_afr_trim_base` table.** Seven cells (idle plus six by load), each stored
with its complement, in battery-backed NV
RAM, so it survives power cycles. `read_nv_afr_trim` indexes it by
`var_pim2` (manifold pressure, i.e. load) and interpolates between cells,
with two special cases: it returns the first/idle cell directly whenever
`var_flags_46.2` says the throttle is closed, and a neutral `0x80` when
`var_flags_42.0` says the trims are not valid. Validated at startup against
`nv_afr_trim_top`/`nv_afr_trim_end`; a failure wipes all of NV RAM through
`clear_nv_ram`.

### A third, separate learned correction

`var_nv_trim_unk_96` is **not** part of the multiplier above, despite being
learned from the same O2 sensor. `closed_loop_control` accumulates polarity
votes into `var_o2_vote_accum` (+/-1 per sample from a `0x80` neutral) over a
17-sample window counted by `var_o2_vote_cnt`, discarding the first seven
samples as settling, then applies a majority verdict with a `0x7D`-`0x83`
deadband to move the stored value by exactly one step.

Its gating is much tighter than the LTFT table's - ECT 82.9-103.8 C,
off-idle, RPM < 3200, battery >= 11.4 V, no transient
(`var_pim_trans_fast`, once voting has begun), no CPU2 fuel-trim or idle-enrich request, and
`var_trim_state == 4` - but the vote is **triggered by an
acceleration transient** (`var_pim_trans_fast` ≥ `0x0C`/`0x0F`), so it is not a cruise
trim. It also scales the transient fuel terms, which suggests compensation for port
deposits (inferred). It is stored as a value/complement pair (the halves stepped in
opposite directions), and `validate_nv_trim_o2` wipes all NV RAM if it fails validation
against `nv_96_limits`.

**Where it is spent - resolved.** Its consumers are `scale_by_nv_trim_o2` on CPU1 and
CPU2 via `copy_dma_tx`'s `dmatx_nv_trim_o2`. CPU2 receives it as
`dmarx_nv_trim_o2` and, in `check_startup`'s `loc_CB6D` chunk, multiplies an
ECT-indexed `table_C393` lookup by it; the product becomes
`var_enrichment_unk_100`, the warm-up enrichment term that
`decay_enrichment_unk_100` subsequently bleeds away. Gated there on
`dmarx_ect` between `0x0F` and `0xC4`.

So it is a **fuel** correction, not a timing one: CPU1 learns it slowly from
the O2 sensor, and mostly spends it through CPU2's enrichment
path - which is why it never appears in CPU1's own STFT+LTFT multiplier
above.

> **DMA offset, for anyone following this across the two ROMs.** The
> `CPU1 = CPU2 + 0xD9` relation applies to the **CPU2 -> CPU1** direction.
> The **CPU1 -> CPU2** (`dmatx`) direction uses **`CPU1 = CPU2 + 0x13B`**.
> Applying 0xD9 to a `dmatx` address lands inside CPU2's `var_serbus_rx`
> buffer. The 0x13B figure is confirmed by the name pairs that already
> matched independently across the buffer (`dmatx_pim2`/`dmarx_pim2`,
> `dmatx_tps`/`dmarx_tps`, `dmatx_ect`/`dmarx_ect`,
> `dmatx_lambda_state`/`dmarx_lambda_state`).

### Trim learning is frozen through transients

`closed_loop_control` refuses to learn while `var_pim_trans_fast` indicates
load is changing (`cmp a,#0FEh` / `blta`). That value comes from
`calc_dmatx_pim`'s lead/lag filter pair - see the manifold-pressure section
above. It is the standard "freeze fuel trim through a transient" rule: trims
only adapt once the fast and slow pressure estimates reconverge.

---

## Variable Reference

| Variable | Description |
|---|---|
| `var_inj_pw_learned_corr` | Slow learned correction (not the base pulse width), clamped to 0x0000-0x0500 via `inj_pw_learned_corr_limits` |
| `var_pw_loop_mode` | Open-loop (0) vs closed-loop (0xC8) path selector, set by `init_pw_open_loop`/`init_pw_closed_loop` |
| `unk_1C0` | The VE-map candidate, but reused as scratch: also overwritten with `var_adc_lambda` (DA10-DA60, closed-loop), the `var_pw_ramp_ceiling` ceiling-driven divide result (`ramp_limit_inj_pw`'s `loc_DBF1`), or `var_inj_pw_learned_corr` (`loc_DC24`, closed-loop). No single fixed identity - see `ramp_limit_inj_pw`'s branch trace |
| `var_pw_ramp_ratio` (`0x1C2`) | Ratio value nominally `0xCCCD` (~0.8 in Q16) - `ramp_limit_inj_pw_simple`'s output, `ramp_limit_inj_pw`'s deviation input. Was `unk_1C2`; described here as "the one variable in this cluster with a stable role" until `var_fuel_trim_slow` and `var_pw_ramp_ceiling` turned out to have stable roles too |
| `var_fuel_trim_slow` (`0x1C4`) | The long-term fuel trim: neutral `0xCCCD`, coarse `+/-0x07AE` on `var_lambda_avg` leaving the `0x4D..0xB3` deadband, fine `+/-0x0010` gated on the STFT's `0x85`/`0x76` rails, saturating, applied as a divisor on `var_inj_pw_learned_corr`. `ramp_limit_inj_pw` additionally clamps it to `var_pw_ramp_ceiling` (`loc_DC17`) and writes back its rate-limited result (`ROM:DA0D`) - both act on the trim rather than repurposing the slot. Was `unk_1C4` |
| `unk_1C6` | The final per-call output register of `ramp_limit_inj_pw` - ends up holding the ceiling (`var_pw_ramp_ceiling`) on the `loc_DBF1` path, or the candidate/blend value on the `loc_DC24`/`loc_DC35` paths |
| `var_pw_ramp_ceiling` (`0x1C8`) | Was `unk_1C8`. A PIM/MAP-pressure-linked bound compared against PW-scale values in `ramp_limit_inj_pw`. Producer partially traced to `loc_E665` (~`E620`-`E6B0`), which folds `var_pim2`-derived `dmatx_pim` into it - the rest of that computation isn't traced (see Open Questions) |
| `var_cnt_6A` | Reset by `calc_inj_pw_learned_corr`'s entry gate; consumer not traced |
| `dmarx_ve_corr_map` | CPU2's MAP-only VE/fuel correction table (`table_ve_corr_map`, indexed by MAP) |
| `dmarx_ve_corr_map_tps` | CPU2's MAP+TPS bilinear VE correction (`map_ve_corr_map_tps`), zeroed during idle debounce |
| `dmarx_ve_x_pim_x_rpm` | CPU2's VE×MAP×RPM speed-density load term (`var_ve_x_pim_x_rpm`, saturated) |
| `var_trim_state` | Persistent trim-state value; aliased into `var_flags_4E` for a large span of the main loop (see above) |

---

## Open Questions

- `var_pw_ramp_ceiling`'s full producer chain: traced as far as `loc_E665`
  (~`E620`-`E6B0`) and confirmed it folds in `var_pim2`-derived
  `dmatx_pim`, but the surrounding computation (`var_pim_tps_est`,
  `var_pim_est_fast`/`135`, `var_nv_baro`, `var_inj_pw_unk_1CA`,
  `divide_rD_64_saturate`/`divide_rD_16`/`mult_rArX`) isn't traced. This
  sits inside the still-largely-unexplored `E363`-onward region flagged
  below - worth resolving together with that pending work rather than as
  an isolated one-off.
- `loc_DC77`'s body past its entry commit, and chunks `DD38`/`DD59`/`E112`/
  start-of-`E363` - all still under the `var_flags_4E`-is-`var_trim_state`
  alias (confirmed), not yet read/traced or renamed.

---

*Derived from IDA disassembly of D151803-9651 (CPU1), Toyota 3S-GTE ECU.*
