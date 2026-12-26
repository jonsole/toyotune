# ADC System — 3S-GTE ECU CPU1 (D151803-9651)

## Overview

CPU1 uses the serial port (SIN0/SOUT0) as an ADC multiplexer interface. An external ADC is connected to the serial lines. CPU1 sends a channel selection command each interrupt cycle and receives back the ADC result from the *previously* requested channel — so results always lag one cycle behind the command.

The serial port operates in 9-bit frame mode. The parity/channel bit (SSD.1) distinguishes ADC channel reads (mark, SSD.1=1) from diagnostic exchanges (space, SSD.1=0).

**Command encoding:** raw command byte `B` is encoded as `(B << 1) | 1) & 0x1F` before transmission — bit 0 is always set, bits 4..1 carry the channel number.

---

## ADC Channel Map

| Command | Handler | Signal | Description |
|---|---|---|---|
| 0x00 | `adc_handler_pim` | PIM | MAP / turbo boost pressure |
| 0x01 | `adc_handler_tps` | TPS | Throttle position (primary) |
| 0x02 | `adc_handler_o2_signal` | OX | **O2 sensor signal** |
| 0x03 | `adc_handler_battery` | VB | Battery voltage |
| 0x04 | `adc_handler_ect` | ECT | Engine coolant temperature |
| 0x05 | `adc_handler_tha` | THA | Intake air temperature |
| 0x06 | `adc_handler_iscv_pos` | ISCV | ISCV position feedback |
| 0x07 | `adc_handler_iscv_fb` | ISCV | ISCV feedback channel 2 |
| 0x08 | `adc_handler_trac_tps` | TRAC-TPS | Secondary TPS (TRAC system) |
| 0x09 | `adc_handler_iscv_3` | ISCV | ISCV feedback channel 3 |
| 0x0A | `adc_handler_tham` | THAM | Manifold air temperature |
| 0x0B | `adc_handler_complete` | — | End-of-scan marker |
| 0x0C | `adc_handler_unk_0C` | ? | Unknown. Only its top two bits are used, to pick a lambda filter setting |
| 0x0D | `adc_handler_iscv_4` | ISCV | ISCV feedback channel 4 |

---

## Scan Phases

### Phase 1 — Initial Sequential Scan

On startup (`var_flags_42.1 = 0`), commands 0x00..0x0D are issued in sequence. This ensures all 14 channels are read at least once before normal operation begins. When command 0x0D is complete, `var_flags_42.1` is set and Phase 2 begins.

### Phase 2 — Scheduled Scan

`var_adc_idx` cycles 0..127, incrementing each interrupt. The lower 3 bits (slot 0..7) index an 8-entry schedule table. Two tables exist — selection depends on `var_flags_40.0` and `var_flags_40.1` flags (TRAC active / A/T mode):

#### `table_adc_ch_normal` — Standard Schedule

| Slot | Entry | Action |
|---|---|---|
| 0 | 0x82 | SKIP |
| 1 | 0x02 | O2 sensor signal |
| 2 | 0x81 | LOW-PRI lookup |
| 3 | 0x80 | DIAG (send 0xDA) |
| 4 | 0x82 | SKIP |
| 5 | 0x08 | TRAC TPS |
| 6 | 0x01 | TPS (primary) |
| 7 | 0x80 | DIAG (send 0xDA) |

#### `table_adc_ch_trac` — TRAC/A/T Variant

Identical to normal except slot 1 = 0x03 (Battery voltage) instead of the O2 sensor.

#### Special Slot Values

| Value | Meaning |
|---|---|
| 0x80 | Send diagnostic byte 0xDA; read and discard response |
| 0x81 | Use `table_adc_ch_low_pri` — see below |
| 0x82+ | Skip this slot; no command sent |

### Low-Priority Channel Schedule

When slot 2 is reached (entry 0x81), `(var_adc_idx >> 3) & 0x0F` selects **one entry** from the 16-entry `table_adc_ch_low_pri`. The list is flat. It is laid out below in rows of four only to make the repetition visible:

| Entries | Channels |
|---|---|
| 0–3 | ECT, THAM, Battery, ISCV-pos |
| 4–7 | ECT, THA, Battery, ISCV-fb |
| 8–11 | ECT, THAM, Battery, ISCV-3 |
| 12–15 | ECT, ISCV-4, Battery, channel 0x0C |

One entry is read per 8-slot cycle, so a full rotation takes 128 slots.

### Effective Sampling Rates

`int_4ms_watchdog` starts every 4 ms tick by requesting channel 0 (PIM); each reply then requests the next slot. Four slots pass per tick, so the 8-slot schedule takes 8 ms and all 128 slots take 128 ms.

| Channel | New reading every |
|---|---|
| PIM | **4 ms** |
| TPS, TRAC TPS | 8 ms |
| O2 sensor signal (or battery, with the alternate table) | 8 ms |
| ECT, battery | 32 ms |
| THAM | 64 ms |
| THA, channel 0x0C, each "ISCV" channel | 128 ms |

---

## ADC Handler Details

### `adc_handler_pim` — MAP / Boost Pressure

**Input:** X = raw 16-bit ADC from MAP sensor

**Scaling:**
```
mPIM = max(0, raw_adc - 10560)  ; subtract the sensor's ZERO-PRESSURE offset (0x2940 = ~0.806V)
var_pim2 = mPIM * 1.285156      ; scale by 329/256 (converts sensor units to pressure)
```

**`var_pim2` is an ABSOLUTE pressure scale whose zero is hard vacuum, not
atmospheric.** This matters: reading it as zero-at-atmospheric leads directly
to the conclusion that the ECU cannot represent vacuum, which it plainly
can.

Derivation, from the conversion TunerPro uses for the Boost Limit table in
`D151803-9651_32K.XDF`:

```
psi_gauge = ((((x*256/1.285156) + 10560)/65536*5) - 2.3293) / 0.1025
             |___ rebuild ADC ___|   |ADC->volts|   |offset|   |V/psi|
```

So the subtraction of 10560 removes the MAP sensor's ~0.806 V output at zero
absolute pressure - standard practice, so the full ADC range is usable. That
puts the clamp at:

| `var_pim2` | volts | psi gauge | meaning |
|---|---|---|---|
| `0` (clamp) | 0.806 | **-14.9** | ~0 kPa absolute - hard vacuum |
| `~0x2E4D` | 1.51 | -8 | typical hot idle |
| `~0x6443` | 2.33 | 0 | atmospheric |
| `0x6666` | 2.36 | +0.26 | the sensor-fault limp default |
| `0xDA00` | 4.12 | **+17.5** | boost-cut threshold |

Two independent cross-checks on that equation: the boost-limit byte `0xDA`
comes out at 17.5 psi against the ROM's own "17.6 psi" comment, and the
out-of-range default `0x6666` lands at atmospheric, which is exactly what a
sensible limp value should be.

At idle `var_pim2` sits around `0x2E4D`, with roughly 11,800 counts of
resolution between hard vacuum and atmospheric - so vacuum is reported with
plenty of precision. The clamp only trips on a reading below the sensor's own
zero-pressure voltage, i.e. a fault: note the valid input range below starts
at 0.51 V, which is *lower* than the 0.806 V zero point, so an underflow is
electrically reachable but not physically meaningful. Guarding it is the
clamp's entire purpose.

There is also a structural reason it could not work the other way:
`var_pim2` is this ECU's primary load signal - it indexes the LTFT table in
`read_nv_afr_trim` and feeds `calc_dmatx_pim`. Were it pinned to zero
throughout vacuum, the engine would have no load resolution at idle or cruise
and would not run.

**Sensor limits:** `pim_adc_limits = [0x1A, 0xE6]` → valid range 0.51V..4.51V

**On out-of-range:**
- Default value: `0x6666`
- First occurrence: sets `var_flags_18C.0`, resets error counter
- After 15 consecutive errors: sets `var_error_flags1.5`, `var_diag_errors_5.3`

**PIM trim (PRAM):** `var_nv_baro` is a calibration trim stored in battery-backed PRAM. It holds **barometric pressure**. It is learned when the starter is engaged after the crank has been still for about a second with steady pressure (`FC08`–`FC30`), not at idle as this section used to say. It does not adjust the MAP reading; it feeds the altitude correction in `calc_dmatx_pim`.

**Barometric scale:** `var_baro_scale = (var_nv_baro / 2) / 97`, computed in `validate_nv_baro`; 128 at sea level.

**Outputs:** `var_pim2` (local), `dmatx_pim2` (→ CPU2), calls `check_boost_limit`

---

### `adc_handler_o2_signal` — O2 Sensor Signal

Despite its name this handles the **O2 sensor signal**. The comparison threshold, 0x170A, is 0.450 V: the standard switching point of a narrow-band sensor.

`var_adc_o2_signal` is the high byte × 4, saturated to 0xFF.

**Rich/lean filter (`var_adc_lambda`).** This is a signed counter whose *sign* is the answer: positive = lean, negative = rich. It exists so that one stray sample cannot flip the result.

- Signal **below** 0.45 V (lean): the counter steps **up** by 1.
- Signal **at or above** 0.45 V (rich): the counter steps **down** by 1.
- When it reaches zero it is loaded with the starting count for the new state from `table_adc_lambda_C249`, and `var_flags_44.4` is set to report the crossing.

The lean entries are +9, +9, +6, +16, +11 and the rich entries are all −2, so changing from rich to lean takes 2 samples and from lean to rich takes 6 to 16. The first entry is used with the throttle closed; otherwise the top two bits of `var_adc_unk_0C` (channel 0x0C) choose among the other four.

This section used to call the signal a heater current, with rich and lean reversed.

**Outputs:** `var_adc_o2_signal`, `var_adc_lambda` (local + `dmatx_adc_lambda` → CPU2)

---

### `adc_handler_tps` — Throttle Position Sensor (Primary)

**Input:** B = raw 8-bit TPS ADC value

**Valid range:** 0x0D..0xFB (raw byte, ≈0.25V..4.92V)

**Throttle state detection using IDL signal (`var_io_input1.1`):**

| Condition | State |
|---|---|
| IDL high AND B < 0x0D | Out-of-range low (wire off / fully closed) |
| IDL high AND 0x0D ≤ B < 0x31 | Fully closed — set `var_flags_18C.5` (closed-loop enable) |
| IDL high AND 0x31 ≤ B < 0x4D | Closing — clear `var_error_flags2.1` |
| IDL high AND B ≥ 0x4D | IDL inconsistent with TPS — out-of-range high path |
| IDL low | Throttle open — clear `var_flags_18C.5` |
| B > 0xFB | Out-of-range high |

**On out-of-range:**
- `var_tps` and `dmatx_tps` set to 0x0000
- After 15 consecutive reads: sets `var_diag_errors_5.3`, `var_error_flags2.1`

**NV TPS trim:** `var_nv_tps` (PRAM) is a learned closed-throttle position used as a reference for TPS scaling.

**Outputs:** `var_tps_raw` (raw byte), `var_tps` (16-bit, 0 if error), `dmatx_tps` → CPU2

---

### `adc_handler_trac_tps` — Secondary TPS (TRAC System)

**Input:** B = raw 8-bit ADC from secondary throttle body

**Activation conditions** (all must be true):
- `var_ignition_flags.6` set (engine running)
- `var_4ms_cnt_B9 > 0x18` (post-start settle period elapsed)
- B ≥ 0xF0 (secondary throttle ≥ 94% open)

If not active: `var_flags_1DC.2` cleared, `var_trac_tps_scaled` not updated.

**If active:**
- Same bounds check as primary TPS (0x0D..0xFB)
- Closed-throttle detection uses PORTA.2 (TE1 input)
- NV trim `var_nv_trac_tps` (PRAM, limits `nv_trac_tps_limits = [0x14, 0xC3]`) used for calibration
- Error after 15 reads: sets `var_diag_errors_5.3`, `var_error_flags2.3`

**Outputs:** `var_trac_tps_raw`, `var_trac_tps_scaled`

---

### `adc_handler_tha` — Intake Air Temperature (THA)

**Input:** B = raw 8-bit ADC from NTC thermistor

**Sensor limits:** `tha_adc_limits = [0x07, 0xFC]` → valid range 0.14V..4.94V

**Encoding:** NTC thermistor produces high voltage when cold. Raw value is XOR 0xFF so:
- `var_tha` high = hot
- `var_tha` low = cold

**On out-of-range:**
- Default: B = 0x79, then XOR 0xFF = 0x86 (≈ 20°C)
- First occurrence: sets `var_flags_18C.2`, resets error counter
- After 15 consecutive errors: sets `var_error_flags1.4`, `var_diag_errors_5.3`

**Outputs:** `var_tha = B XOR 0xFF`, `dmatx_tha` → CPU2

---

### `adc_handler_tham` — Manifold Air Temperature (THAM)

**Input:** B = raw 8-bit ADC from NTC thermistor

**Sensor limits:** `tham_adc_limits = [0x07, 0xFC]` (same as THA)

Identical structure to THA. Separate error flag bits:
- First error: `var_flags_18D.0`
- Error flags: `var_error_flags2.4`, `var_diag_errors_5.3`
- Default: 0x79 XOR 0xFF = 0x86 (≈ 20°C)

**Outputs:** `var_tham = B XOR 0xFF`, `dmatx_tham` → CPU2

---

### `adc_handler_ect` — Engine Coolant Temperature (ECT)

**Input:** B = raw 8-bit ADC from NTC thermistor. Result promoted to 16-bit.

**Sensor limits:** `ect_adc_limits = [0x07, 0xFC]`

**Encoding:** Both bytes XOR 0xFF; lower byte masked to 0xC0 (top 2 bits only):
```
A = A XOR 0xFF    ; invert high byte
B = B XOR 0xFF    ; invert low byte
B = B AND 0xC0    ; keep only top 2 bits of low byte (10-bit effective resolution)
var_ect = A:B
```

**On out-of-range:**
- Default: X = 0x1B00 → after XOR+mask: A=0xE4, B=0x00 → `var_ect = 0xE400` (≈ 82°C)
- First error: `var_flags_18C.1`
- After 15 errors: `var_error_flags1.3`, `var_diag_errors_5.3`

**Outputs:** `var_ect` (16-bit, XOR-inverted + masked), `dmatx_ect` → CPU2

---

### `adc_handler_battery` — Battery Voltage

**Input:** B = raw 8-bit ADC. It rises with voltage: V ≈ 0.0774 × B + 0.06

**Voltage threshold `0x53` (≈ 6.5V):**
If battery ≥ 6.5V AND PRAM valid AND init flag (`var_flags_44.6`) set → release knock MCU reset (assert DOUT.2 high). This prevents the knock MCU from starting until the battery is stable post-crank.

**Injector battery compensation:**

`table_inj_battery_adjust` provides a correction for injector open time at low battery voltage (injectors open more slowly when voltage is low, requiring longer pulse width):

| Battery voltage | ADC raw | Table value | Dead time |
|---|---|---|---|
| 6.5V | 0x53 | 0xA9 | 2.70 ms |
| 8.95V | 0x73 | 0x4E | 1.25 ms |
| 11.44V | 0x93 | 0x2A | 0.67 ms |
| 13.92V | 0xB3 | 0x1E | 0.48 ms |
| 16.40V | 0xD3 | 0x11 | 0.27 ms |

(Earlier versions listed the table values as ADC readings, which made the reading look inverse to voltage.)

```
var_inj_battery_adjust = table_rB_fixed_32_interpolate(B) / 64
```

**Outputs:** `var_adc_battery` (raw), `dmatx_battery` → CPU2, `var_inj_battery_adjust`

---

### `adc_handler_unk_0C` — Channel 0x0C, Unidentified

**Input:** B = raw 8-bit ADC. Not the O2 signal, which is channel 0x02.

Stores the raw reading only. `adc_handler_o2_signal` uses its top two bits to choose an entry from `table_adc_lambda_C249`.

**Output:** `var_adc_unk_0C`

---

### `adc_handler_trac_tps` (channel 0x08) vs `adc_handler_tps` (channel 0x01)

Both handlers share the same bounds (0x0D..0xFB) and IDL-based closed-throttle logic, but differ in:
- Input signal: primary vs secondary throttle body
- TRAC TPS activation guard (engine running, settle time, ≥94% open condition)
- NV trim variable: `var_nv_tps` vs `var_nv_trac_tps`
- Error flag bits: `var_error_flags2.1` vs `var_error_flags2.3`

---

### ISCV Feedback Channels

Channels 0x06, 0x07, 0x09, 0x0D are low-priority channels that store raw 8-bit ADC values with no processing. Based on their grouping in the low-priority schedule and their relationship to the idle speed control system, these are tentatively identified as idle speed control valve (ISCV) feedback signals.

| Channel | Variable | Probable function |
|---|---|---|
| 0x06 | `var_adc_iscv_pos` | ISCV valve position feedback |
| 0x07 | `var_adc_iscv_fb` | ISCV secondary feedback |
| 0x09 | `var_adc_iscv_3` | ISCV channel 3 |
| 0x0D | `var_adc_iscv_4` | ISCV channel 4 |

These are not transmitted to CPU2 via DMA and appear to be used locally in idle speed control calculations only.


## Counter tick rates (why a threshold is not a duration)

Several ADC-adjacent behaviours are paced by counters whose rate is **not**
visible at the counter itself. `increment_counters` advances a whole address
RANGE from a packed `COUNTER_ARG`, and the rate comes from which dispatch
slot makes the call:

| block | rate | called from |
|---|---|---|
| `var_4m_cnt_AD` +0x19 | **4 ms** | `iv6_4ms_process` |
| `var_cnt_C7` +6 (`C7`–`CC`, including `var_cnt_knock_decay`) | **8 ms** | `loc_F870`, when TIMER bit 2 is set; CPU2's `process_8ms` is the same code |
| `var_cnt_CD` +0x14, `var_trim_stable_cnt` +2 | **32 ms** | `loc_D1DD` (`var_schedule_flag_41.6`) |
| `var_cnt_EA` +5 (`EA`–`EE`, including `var_cnt_lambda_stuck`) | **1 s** | `loc_D1FD`, each time `var_cnt_C8` reaches 0x7A (122 × 8 ms) |
| `var_cnt_E1` +7 | **64 ms** | `bg_64ms_dispatch` (bit 7) |
| `var_cnt_E9` +1 | **16.4 s** | same, behind the 256x `var_64ms_prescale` |

Two consequences worth remembering when reading any threshold in this ROM:

- A counter's increments **never mention its own symbol**, so a per-symbol
  search finds only the clears. "No writer found" is not evidence a counter
  is dead.
- The same numeric threshold means very different things per block.
  `var_cnt_sensor_error`'s `0x0F` is 480 ms at 32 ms, while
  `var_cnt_sta_active`'s `0x1F` is 2.0 s at 64 ms.

CPU2 uses the same scheme with the rate encoded in the name instead
(`var_cnt4ms_*`, `var_cnt8ms_*`, `var_cnt16ms_B1`, `var_cnt32ms_B2`,
`var_cnt64ms_BC`), and reaches its slowest tier by the identical trick — a
256x prescaler (`var_cnt_BF`) on the 64 ms block driving `var_cnt_C0`.

---

## Variable Reference

### RAM Variables

| Variable | Description |
|---|---|
| `var_adc_cmd` | ADC command currently being sent (= channel of *next* result) |
| `var_adc_idx` | Phase 2 schedule index (0..127) |
| `var_pim2` | Scaled manifold pressure, absolute (0 = vacuum) |
| `var_tps_raw` | Raw TPS ADC byte |
| `var_tps` | TPS value (16-bit, 0x0000 if sensor error) |
| `var_trac_tps_raw` | Raw TRAC TPS ADC byte |
| `var_trac_tps_scaled` | Processed TRAC TPS value |
| `var_tha` | Intake air temperature (XOR-inverted, high = hot) |
| `var_tham` | Manifold air temperature (XOR-inverted, high = hot) |
| `var_ect` | Coolant temperature (XOR-inverted 16-bit, high = hot) |
| `var_adc_battery` | Raw battery ADC byte |
| `var_inj_battery_adjust` | Injector pulse width battery compensation |
| `var_adc_unk_0C` | Raw channel 0x0C, unidentified |
| `var_adc_o2_signal` | Scaled O2 sensor signal (0..0xFF) |
| `var_adc_lambda` | Rich/lean filter counter (positive = lean) |
| `var_adc_iscv_pos` | ISCV position feedback |
| `var_adc_iscv_fb` | ISCV feedback channel 2 |
| `var_adc_iscv_3` | ISCV feedback channel 3 |
| `var_adc_iscv_4` | ISCV feedback channel 4 |
| `var_cnt_sensor_error` | Consecutive out-of-range read counter (threshold = 15) |
| `var_flags_18C` | Sensor error status flags (PIM.0, ECT.1, THA.2) |
| `var_flags_18D` | Sensor error status flags (THAM.0) |

### PRAM Variables (battery-backed, persist over ignition off)

| Variable | Description |
|---|---|
| `var_nv_baro` | Learned barometric pressure |
| `var_nv_tps` | Learned TPS closed-throttle position |
| `var_nv_trac_tps` | Learned TRAC TPS trim value |

### DMA Transmit Variables (→ CPU2 every 4ms)

| Variable | Description |
|---|---|
| `dmatx_pim2` | Boost pressure |
| `dmatx_tps` | Throttle position |
| `dmatx_tham` | Manifold air temperature |
| `dmatx_tha` | Intake air temperature |
| `dmatx_ect` | Coolant temperature |
| `dmatx_battery` | Battery voltage |
| `dmatx_adc_lambda` | Rich/lean filter counter |

---

## Error Handling Pattern

All sensors with out-of-range detection follow the same pattern:

```
1. Clamp raw ADC to valid range via clamp_rB / limits table
2. If C set (clamped = out of range):
     a. Check if error already flagged in var_flags_18x
     b. If first occurrence: set flag, reset var_cnt_sensor_error
     c. If already flagged: increment var_cnt_sensor_error
     d. If var_cnt_sensor_error >= 15: set error flags (diag + operational)
     e. Use default value for this cycle
3. If C clear (in range):
     a. Clear error flag in var_flags_18x
     b. Clear operational error flag (if not blocked by var_flags_40.2)
     c. Use actual ADC value
```

The `var_flags_40.2` flag gates error flag clearing — when set, existing errors are preserved even when readings return to range.

---

## Data Flow Diagram

```
External ADC (SIN0/SOUT0 serial link)
  |
  | 9-bit serial frame (command N-1 sent, result N-1 received)
  v
int_vector_1_serial_rx  [triggered by SSD.7 = RX buffer ready]
  |
  |-- Phase 1 (startup): sequential commands 0x00..0x0D
  |-- Phase 2 (normal):  scheduled via table_adc_ch_normal / table_adc_ch_trac
  |
  v
table_adc_handler[prev_command]  --> dispatch to channel handler
  |
  +-- adc_handler_pim      --> var_pim2,          dmatx_pim2
  +-- adc_handler_tps      --> var_tps,            dmatx_tps
  +-- adc_handler_o2_signal--> var_adc_o2_signal, var_adc_lambda, dmatx_adc_lambda
  +-- adc_handler_battery  --> var_adc_battery,   dmatx_battery, var_inj_battery_adjust
  +-- adc_handler_ect      --> var_ect,            dmatx_ect
  +-- adc_handler_tha      --> var_tha,            dmatx_tha
  +-- adc_handler_tham     --> var_tham,           dmatx_tham
  +-- adc_handler_unk_0C--> var_adc_unk_0C
  +-- adc_handler_trac_tps --> var_trac_tps_scaled
  +-- adc_handler_iscv_*   --> var_adc_iscv_*
  |
  v
adc_complete --> reti

DMA frame (every 4ms)
  dmatx_* variables --> CPU2 --> fuel/ignition calculations
```

---

*Derived from IDA disassembly of D151803-9651 (CPU1), Toyota 3S-GTE ECU.*
