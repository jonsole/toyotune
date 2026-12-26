# Knock Sensor System — 3S-GTE ECU (D151803-9651 / D151803-9661)

## Overview

The knock control system spans both CPUs and uses a dedicated knock detection MCU. It implements **adaptive knock retard, learned per engine-speed band**, and persisted across ignition cycles via battery-backed PRAM.

The system has three layers:

1. **Hardware** — a dedicated knock-processing MCU connected to the piezo knock sensors, communicating knock level to CPU1 via PORTB. **It is not a D8X** — it is a different architecture from the two main CPUs, and the disassembly cannot identify it: CPU1 only ever sees the three data bits, two strobes and a reset line described below.
2. **CPU1** — reads knock level every NE pulse, integrates retard, stores learned values in PRAM, and transmits to CPU2 via DMA
3. **CPU2** — looks up the maximum retard for the current speed and load and sends it to CPU1, which applies the result

---

## Hardware Interface

The knock MCU communicates with CPU1 via a bit-banged serial protocol over PORTB, timed to NE crank pulses.

### PORTB Pin Assignments

| Pin | Direction | Function |
|---|---|---|
| PORTB.0 | Output | Clock / handshake strobe to knock MCU |
| PORTB.1 | Output | TDC cylinder 1 reference signal to knock MCU |
| PORTB.3 | Input | Knock level bit 0 (LSB) — active low |
| PORTB.4 | Input | Knock level bit 1 — active low |
| PORTB.5 | Input | Knock level bit 2 (MSB) — active high |

### DOUT.2

DOUT.2 is the knock MCU hardware reset line. It is normally held high. Pulsing it low for approximately 12 µs (3 × divide-by-zero NOP delay) resets the knock MCU.

---

## var_knock_info — 3-bit Knock Level Accumulator

`var_knock_info` is a 1-byte variable that accumulates the 3-bit knock level from the knock MCU over two NE positions, then is decoded at the third position.

### Bit Encoding

| Bit | Source | Meaning |
|---|---|---|
| 0 | PORTB.3 low | Knock level LSB |
| 1 | PORTB.4 low | Knock level mid |
| 3 | PORTB.5 high | Knock level MSB |

Note: bits are active-inverted for bits 0 and 1 (set when PORTB pin is **low**), but active-true for bit 3 (set when PORTB.5 is **high**).

---

## `knock_mcu_update` — Called Every NE Pulse (24 per 720° cycle)

This function is called from `int_vector_e_ne` on every NE pulse and performs different actions depending on the crank position counter (`var_ne_count` bits 2..0):

### Position 0 — Transmit Reference + Read Knock Data

**Transmit:**
- If `ne_count == 0x00` (TDC cylinder 1): assert `PORTB.1` high
- Other cylinders at position 0: clear `PORTB.1`

**Read knock data** (all positions 0):
- Read `PORTB.5` → `var_knock_info` bit 3
- Strobe `PORTB.0` low
- Read `PORTB.4` (active low) → `var_knock_info` bit 1
- Read `PORTB.3` (active low) → `var_knock_info` bit 0

### Position 1 — Handshake Pulse

Send a handshake pulse to the knock MCU: `PORTB.1` low, then `PORTB.0` high. No knock data read.

### Position 2 — Decode and Process Knock Level

This is the main processing step. Several gate conditions must all be satisfied before processing:

| Gate condition | Skip if… |
|---|---|
| Init guard flag | `var_flags_40.5` is set |
| Knock MCU reset | `DOUT.2` is low (MCU in reset) |
| Interrupt pending | ASR0 interrupt pending |
| ASR3 pin | ASR3 input is high |
| Engine settle | 4ms counter `var_4ms_cnt_BE` < 0x7A |
| Post-start | starter counter `var_4ms_starter_cnt_C0` < 0x7A |

If all gates pass, the accumulated `var_knock_info` is decoded:

#### Knock Level Decode

```
B = var_knock_info
if PORTB.5 high: B += 4    (add bit2 of level)
B >>= 3                     (3 logical right shifts)
rorc B                      (rotate right through carry)
```

This is a check on the **link to the knock MCU**, not on knock itself. The knock level is used separately, by `knock_processing` at position 0. The reading of each case below is inferred from what the code does with it: only V set / C set clears the error flags, and the V-clear path counts up to a reset of the knock MCU.

| V flag | C flag | Meaning (inferred) |
|---|---|---|
| Set | Set | Good: clears the errors |
| Set | Clear | Suspect sensor signal |
| Clear | — | Bad or missing reply from the knock MCU |

#### Good (V set, C set)

If `var_error_flags2.0` (knock error) is not latched:
- Clear `var_flags_46.5` (knock sensor error)
- Clear `var_diag_errors_5.4` (knock management diagnostic error)
- Clear `var_cnt_knock_signal`

`var_knock_info` is reset to 0 for the next accumulation cycle.

#### Suspect Signal (V set, C clear)

Valid RPM window: **2850–7200 RPM**. Outside this window, the signal is ignored.

- If `var_cnt_knock_signal < 3`: increment counter and skip
- If `var_cnt_knock_signal >= 3` and `var_diag_errors_5.7` (knock control active) is set:
  - Set `var_flags_46.5` (knock sensor error)
  - Set `var_error_flags2.0` (knock sensor diagnostic error)

#### Bad Reply (V clear)

Valid RPM window: **700–7200 RPM**. Also requires bit 7 of `nv_diag_errors_1` to be **clear** (`cmpb` is a bit test; this document used to read it as "equals 0x80").

The upper nibble of the counter in A goes up by 0x10 each time:

- At **0x60** (6 bad replies): reset the knock MCU
- At **0xC0** (12): set `var_diag_errors_5.4`, clear the counter and reset the knock MCU

### Knock MCU Reset

```asm
clrb bit2, DOUT         ; Assert reset (low)
div  d, #00h            ; ~4 µs delay
div  d, #00h            ; ~4 µs delay
div  d, #00h            ; ~4 µs delay
setb bit2, DOUT         ; Release reset (high)
setb bit5, var_flags_46 ; Set knock sensor error flag
```

### Positions 3..5

No action. Return immediately.

---

## `knock_processing` — Retard Integration

Called from `iv6_ne_process` and acts at NE position 0 of **every** cylinder, so once per combustion. All angles are 0.1172° per count.

### When it is active

`var_diag_errors_5.7` means **knock control is active** (not a G1/G2 error, as this document used to say). It is set when RPM is 800–7200, the throttle is not closed, `dmarx_max_retard_23A` ≥ 4 and ECT ≥ about 62 °C. Otherwise it is cleared and `var_knock_retard` returns to 0x1A.

### Step size (`table_knock_retard_step`)

Levels 1, 2 and 3 add 2, 4 and 6 counts: 0.23°, 0.47° and 0.70°. See "Repeated knock" below for the scaling.

### Speed bands (`table_knock_rpm_bands`)

`var_knock_rpm_band` is an **engine-speed band**, 0–2, and has nothing to do with cylinders. The three rows are the band edges with hysteresis, indexed by the band currently in use:

| Current band | Lower edge | Upper edge |
|---|---|---|
| 0 | 2800 RPM | 4800 RPM |
| 1 | 2600 RPM | 4800 RPM |
| 2 | 2600 RPM | 4600 RPM |

Below the lower edge selects band 0, between them band 1, above the upper edge band 2. Each band has its own entry in `nv_table_knock_info`.

### What is applied

```
dmatx_knock_retard_applied = max(0, dmarx_max_retard_23A − (learned − var_knock_retard))
```

with 0 while the throttle is closed. `learned` is `nv_table_knock_info` for the current band (default 0x9A, range 0x1A–0xAB). A **higher** learned value means less retard.

### Decay and learning — every 0.5 s

- `var_knock_retard` falls by 2 counts (0.23°). While no retard is being applied it is held at a **floor** of 0x1A, which is a resting offset and not real retard.
- Between 1200 and 7000 RPM the learned value rises by 1, 1 or 2 counts (`table_knock_retard_inc`, by band) if the recent peak in `var_knock_retard_max` was below 0x11, stays put up to 0x22, and falls by the excess above that.

### `knock_retard_decay`

Called every 4 ms. If the knock error flag is set it resets all three learned values to 0x9A. It does not itself decay the retard; that is done in `knock_processing` as above.

---

## Repeated knock gets a bigger step (`loc_F57C`)

`var_knock_event_cnt` counts **combustions since the last knock**: it is incremented on every call and cleared when knock is seen. The step is scaled by it:

| Combustions since last knock | Step |
|---|---|
| more than 4 | as in the table |
| 2–4 | doubled |
| 0–1 | doubled, and doubled again if no retard is currently applied |

So isolated knock gets a small correction and closely repeated knock a larger one. An earlier version of this section had this reversed. The step table is reached as `table_knock_retard_step-1` plus the level, so level 0 is not a valid entry.

**Decay is fixed-rate.** `var_cnt_knock_decay` is in the `var_cnt_C7`+6 block, which
ticks every **8 ms**, so its `0x40` threshold is 524 ms. Retard therefore falls by 2
counts about every half second. (This document used to say 256 ms, from assuming a
4 ms tick.)

---

## `var_diag_errors_5.0` is not a knock flag

`negate_rD_mark` and `negate_rD_if_marked` are a **generic
abs() idiom**, not knock handling. The pair works by deliberate fall-through
into `negate_rD`:

- `negate_rD_mark` sets `var_diag_errors_5.0` **and**
  unconditionally negates `D`;
- `negate_rD_if_marked` negates `D` only if that flag is set.

The pattern at each call site is: compute a difference that may have
underflowed, call `set_` to take its magnitude while remembering the flip, do
further arithmetic on the positive value, then call `check_` to restore the
sign.

So **`var_diag_errors_5.0` is a "did we negate" remember-bit.** It is
genuinely knock-related only at knock-subsystem call sites such as
`knock_mcu_update`; in `calc_iscv`, `ramp_limit_inj_pw` and
`update_fuel_transient` it is borrowed purely for the negate.

This matters beyond the flag itself: `calc_dmatx_pim` was long assumed to be
a knock or boost limiter *because* it calls these two functions. It is
manifold-pressure transient compensation — its single exit stores to
`dmatx_pim`. A call to either function is no evidence of knock involvement.

**Genuinely knock-related:** `var_knock_retard`, `var_knock_retard_max`,
`var_knock_retard_prev`/`prev2`, `var_knock_rpm_band`, `var_knock_event_cnt`,
`var_knock_info`, and `var_knock_retard_latch` — the last
being a snapshot of `var_knock_retard` taken only when knock control
leaves the active window by over-speeding (RPM ≥ 7200).

**One dead gate:** `var_knock_gate_168` is only ever cleared and has no
setter, so the `bne` at `loc_F5F4` never branches and control always reaches
the `var_knock_retard_max` comparison. A knock path disabled by zeroing
rather than removed.

---

## Key Variables

| Variable | Address | Description |
|---|---|---|
| `var_knock_info` | RAM | 3-bit knock level from knock MCU, accumulated per NE cycle |
| `var_knock_retard` | RAM | Retard integrator (counts up on knock, decays 2 per 0.5 s) |
| `var_knock_event_cnt` | RAM | Combustions since the last knock |
| `var_knock_retard_prev` | RAM | Previous cycle retard value (for rate limiting) |
| `var_knock_retard_max` | RAM | Maximum retard reached this cycle |
| `var_knock_retard_prev2` | RAM | Second previous retard value |
| `var_knock_rpm_band` | RAM | Engine-speed band (0..2) |
| `var_cnt_knock_signal` | RAM | Count of consecutive knock signals (threshold = 3) |
| `nv_table_knock_info[3]` | PRAM | Learned value per speed band; higher = less retard |
| `dmatx_knock_retard_info[3]` | DMA TX | Copy of `nv_table_knock_info` sent to CPU2 every 4ms |
| `dmarx_max_retard_23A` | DMA RX | Maximum retard for this speed and load, from CPU2 |

---

## Data Flow Diagram

```
Knock MCU ── level 0-3 ──► var_knock_info
                               │ once per combustion
                               ▼
              table_knock_retard_step (2/4/6, x2 or x4 if knock is recent)
                               │
                               ▼
CPU2: map_max_knock_       var_knock_retard   (-2 every 0.5 s)
      retard_C546              │        │
        │                      │        └──► nv_table_knock_info[band]  (learned)
        │ dmarx_max_retard_23A │                  │         │
        ▼                      ▼                  ▼         └──► CPU2 boost control
   max(0, max_retard - (learned - var_knock_retard))
                               │
                               ▼
                     dmatx_knock_retard_applied ──► retard sum in calc_4ms_corrections
```

---

## RPM Windows

| Window | Lower | Upper | Used for |
|---|---|---|---|
| Knock control active | 800 RPM | 7200 RPM | Retard integration |
| Bad reply counted (V clear) | 700 RPM | 7200 RPM | Knock MCU reset and error |
| Suspect signal (V set, C clear) | 2850 RPM | 7200 RPM | Sensor error |
| Learning active | 1200 RPM | 7000 RPM | updates to `nv_table_knock_info` |

---

## Error Flags

| Flag | Meaning |
|---|---|
| `var_flags_46.5` | Knock sensor error (operational) |
| `var_error_flags2.0` | Knock sensor diagnostic error (latched) |
| `var_diag_errors_5.4` | Knock management diagnostic error |
| `var_diag_errors_5.7` | Knock control active (not an error) |
| `nv_diag_errors_1` | NV knock error (bit 7 must be clear for bad replies to be counted) |

---

*Derived from IDA disassembly of D151803-9651 (CPU1) and D151803-9661 (CPU2), Toyota 3S-GTE ECU.*
