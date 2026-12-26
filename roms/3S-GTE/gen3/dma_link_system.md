# Inter-CPU DMA link (D151803-9651 <-> D151803-9661)

The two Denso CPUs exchange a fixed block of RAM in each direction over a
1 MHz synchronous serial link, driven by the 8X's serial DMA engine, once per
4 ms tick. This document traces both directions end to end: what each CPU puts
in its block, how the transfer is armed and detected, where each byte lands,
and who consumes it. Every claim was read from the two `Claude/`
disassemblies; nothing is taken from symbol names alone.

The two directions are not symmetric, and the differences matter more than the
similarities.

| | CPU1 -> CPU2 | CPU2 -> CPU1 |
|---|---|---|
| block | 38 bytes at `0x200` | 34 bytes at `0x14D` |
| offset | `CPU1 = CPU2 + 0x13B` | `CPU1 = CPU2 + 0xD9` |
| offset covers | the first 30 bytes only | the whole block |
| unpacked by | `copy_serbus_rx`, from `main_loop` | `copy_dma_rx`, **inside the ISR** |
| tail handling | four explicit copies to scattered flags | none, uniform |
| bytes not consumed | `0x223`-`0x225` | none |
| marshalling | mostly one routine, `copy_dma_tx` | none: written where computed |

---

## 1. The registers

Both ends program the same two 16-bit registers, `ASR2` and `ASR3`, which on
this "enhanced" 8X variant are the serial DMA engine rather than the base
variant's edge-capture timers (`toshiba-8x-technical-reference.md` § *ASR
registers*). Each is written as `mode_nibble | buffer_address`:

| CPU | register | value | meaning |
|-----|----------|-------|---------|
| CPU1 | `ASR2` | `0x8000 + var_dma_rx_buffer` (`0x81DE`) | receive: land the incoming frame at `0x1DE` |
| CPU1 | `ASR3` | `0x9000 + dmatx_pim2` (`0x9200`) | transmit: stream from `0x200` |
| CPU2 | `ASR2` | `0x9000 + var_serbus_rx` (`0x9127`) | receive: land the incoming frame at `0x127` |
| CPU2 | `ASR3` | `0x8000 + dmatx_ve_corr_map` (`0x814D`) | transmit: stream from `0x14D` |

**The nibble is not "RX vs TX".** CPU1's transmit and CPU2's receive — the two
ends of *this* direction — both use `9`; the two ends of the reverse direction
both use `8`. So the nibble identifies which of the two physical channels a
register is attached to, and both CPUs program the same ID for the same
channel. What the hardware does with it (clock source, pin select) is not
established.

**Transmit has no packing buffer.** `ASR3` points straight at the first live
`dmatx_*` variable and the engine streams RAM from there. The block is
therefore not a snapshot: a field written between the engine reading byte *n*
and byte *n+1* goes out torn across two frames. Individual 16-bit fields are
safe because they are written with `st d`, a single instruction, but nothing
guarantees consistency *between* fields.

---

## 2. CPU1 -> CPU2: assembling and sending

### 2.1 The block

38 bytes at `0x200`–`0x225`. Its start is `dmatx_pim2`, which is exactly
what `ASR3` is programmed with (`ld d, #9000h + dmatx_pim2` at
`reset_vector` and in `start_dma`).

Most fields are filled by two mechanisms, with a handful written from
elsewhere:

- **The ADC handlers write their own field as they run.** Each is written
  in the handler that produced it, so it is as fresh as the last scan of that
  channel: `adc_handler_pim_ok` → `dmatx_pim2`, `adc_handler_tps_high` →
  `dmatx_tps`, `adc_handler_ect` → `dmatx_ect`, `adc_handler_tha` →
  `dmatx_tha`, `adc_handler_tham` → `dmatx_tham`, `adc_handler_battery` →
  `dmatx_battery`, `adc_handler_throttle_closed` → `dmatx_adc_lambda`.
- **`copy_dma_tx` marshals the rest every 8 ms.** Called from
  `iv6_4ms_process`'s 8 ms sub-slot `loc_F870` (and once at init), so a frame goes
  out every 4 ms but these fields change only every second one. It is straight-line: load a source
  variable, store it to its slot. When the NV trims are not yet valid
  (`var_flags_42.0` clear) it substitutes fixed defaults — `0x50` for
  `dmatx_nv_baro`, `0x00` for `dmatx_nv_trim_o2` — rather than sending
  garbage. It also *builds* `dmatx_flags_1` bit by bit from six unrelated
  CPU1 conditions (see the table).
- **Written from their own subsystems:** `dmatx_pim` by `calc_dmatx_pim`,
  `dmatx_obd_inj`/`dmatx_obd_iscv` by `update_diag_obd`, `dmatx_obd_o2_sensor`
  by the OBD output code, `dmatx_ign_obd` by `bg_ne_process`,
  `dmatx_knock_retard_applied` by `knock_processing`, `dmatx_total_retard` by
  `check_clear_speed_limiter_rev`.

### 2.2 Kicking the transfer: `start_dma`

`start_dma` runs from `iv6_4ms_process` (its "step 4") every tick, and from
init. It is a state machine over `TIMER3`, which on this variant is not the
base part's 3-bit timer LSB but a status/control byte for the DMA engine —
it is written with full 8-bit values (`0xB7`, `0x4F`, `0xF9`) and read back
with `cmpb`, i.e. **bit-tested**, never compared as a number:

```
ld   a, TIMER3
cmpb a, #40h        ; bit 6 CLEAR -> loc_F8AB (skip the TX kick)
beq  loc_F8AB
cmpb a, #08h        ; bit 3 SET   -> loc_F899 (kick TX)
bne  loc_F899
```

Two arming sequences follow. **Transmit** re-programs `ASR3` with the block
address and writes `TIMER3 = 0xB7`; **receive** re-programs `ASR2` with the
landing buffer and writes `TIMER3 = 0x4F`. Around each, `ASR0N` bits 6 and 7
are toggled through a shadow copy (`var_asr0n_shadow_1DD`) — `ASR0N` is
evidently repurposed as an enable on this variant, which bits mean what is
not established. Retry counting is done with `var_cnt_unk_76`/`_77` and
`var_4ms_cnt_C4`/`_C5`; after `0x24` failed polls it drops the IV0 enable
(`IMASKL.2`) and sets `TIMER3.7`, and after three re-arms sets
`var_flags_46.7` as a "link not syncing" flag.

Nothing here is edge-triggered by serial activity. It is a fixed-rate poll
and re-arm loop hung off the 4 ms tick.

### 2.3 A note on `IV0`

CPU1's `IV0` is its receive side for the *other* direction, not this one, so
it is documented with the reverse block in §5.3. It is worth noting here only
for the contrast: CPU1 unpacks in the interrupt, CPU2 defers to `main_loop`
(§3.3).

---

## 3. CPU1 -> CPU2: receiving and unpacking

### 3.1 Arming

`main_loop` programs `ASR2 = 0x9127` (receive into `var_serbus_rx` at
`0x127`, 35 bytes) and `int_vector_0` re-arms it with the same constant on
every tick, unconditionally, together with `TIMER3 = 0x4F` — the same
receive-arm constant CPU1 uses.

### 3.2 Completion: `int_vector_0`

The same idiom as CPU1's `IV0`, byte for byte: `TIMER3 & 0x30` with `RAMST.2`
clear means a frame has landed. On sync it clears the retry counters and
**sets `var_flags_47.5`** ("frame ready"); otherwise it clears that flag and
saturating-increments `var_dma_sync_timeout_55`.

### 3.3 Unpacking: `copy_serbus_rx`

Unlike CPU1, CPU2 does not unpack in the interrupt. `main_loop` tests
`var_flags_47.5`, calls `copy_serbus_rx` if it is set, and clears the flag.
So CPU2 sees each frame once, on the next main-loop pass, rather than the
moment it lands.

`copy_serbus_rx` has two parts, and **the second is why a single offset does
not describe this direction**:

1. **Fifteen words copied verbatim** from `var_serbus_rx[0..0x1D]` to
   `dmarx_pim2` (`0xC5`) onward, i.e. `0xC5`–`0xE2`. For these 30 bytes the
   relationship is exactly `CPU1_addr = CPU2_addr + 0x13B`, which is also what
   the hardware gives (`0x200 − 0xC5`).
2. **Four explicit single copies** of the tail into CPU2's low flag area:

   | frame offset | CPU1 source | CPU2 destination |
   |---|---|---|
   | `+0x1E`–`0x1F` | `dmatx_error_flags1`/`_2` (`0x21E`–`0x21F`) | `dmarx_unk_4B` (`0x4B`, 2 bytes) |
   | `+0x20` | `dmatx_flags_46` (`0x220`) | `dmarx_var_flags_46` (`0x42`) |
   | `+0x21` | `dmatx_flags_1` (`0x221`) | `dmarx_flags_1` (`0x4E`) |
   | `+0x22` | `dmatx_limiter_flags` (`0x222`) | `dmarx_limiter_flags` (`0x43`) |

   Applying `+0x13B` to any of these gives a wrong address.

Frame bytes `0x23`–`0x25` (CPU1's `dmatx_selftest_code1`/`dmatx_selftest_code2`) are received into
`var_serbus_rx` but never copied out: CPU2 does not consume them.

---

## 4. CPU1 -> CPU2: field by field

Offsets are into the frame; "CPU1 writer" is the routine that stores the
value; "CPU2 readers" are the routines that reference the landed variable
(none of these are name-derived — they are the actual `ld`/`cmp`/`tbbs`
sites). Sizes in bytes.

| off | CPU1 addr | CPU1 name | sz | CPU1 writer / source | CPU2 addr | CPU2 name | CPU2 readers |
|----:|-----------|-----------|---:|----------------------|-----------|-----------|--------------|
| 00 | `0x200` | `dmatx_pim2` | 2 | `adc_handler_pim_ok` | `0xC5` | `dmarx_pim2` | ignition, `calc_params`, `open_loop`, `drive_DOUT0`/`DOUT2`, VE/knock tables (15 sites) |
| 02 | `0x202` | `dmatx_tps` | 2 | `adc_handler_tps_high` | `0xC7` | `dmarx_tps` | `calc_ignition_timing`, `open_loop`, `drive_DOUT0`, `map_ve_corr_map_tps` |
| 04 | `0x204` | `dmatx_ect` | 2 | `adc_handler_ect` (`st d, var_ect` then `st d, dmatx_ect`) | `0xC9` | `dmarx_ect` | 20+ sites: ignition, every ECT table, enrichment decay, `drive_DOUT0`/`DOUT2` |
| 06 | `0x206` | `dmatx_inj_pw_inj1` | 2 | `copy_dma_tx` ← `var_inj_pw_inj1` | `0xCB` | `dmarx_inj_pw_inj1` | `drive_DOUT2_tvsv` |
| 08 | `0x208` | `dmatx_pim` | 2 | `calc_dmatx_pim` | `0xCD` | `dmarx_pim` | `calc_ignition_timing`, `calc_params`, `map_c006_ve` |
| 0A | `0x20A` | `dmatx_tha` | 1 | `adc_handler_tha` | `0xCF` | `dmarx_tha` | enrichment decay, `drive_DOUT0`, THA tables |
| 0B | `0x20B` | `dmatx_tham` | 1 | `adc_handler_tham` | `0xD0` | `dmarx_tham` | `calc_ignition_timing`, `drive_DOUT2_tvsv`, `table_C3BB_tham` |
| 0C | `0x20C` | `dmatx_battery` | 1 | `adc_handler_battery` | `0xD1` | `dmarx_battery` | `drive_DOUT2_tvsv` |
| 0D | `0x20D` | `dmatx_nv_baro` | 1 | `copy_dma_tx` ← `var_nv_baro`, else `0x50` | `0xD2` | `dmarx_nv_baro` | **none found** — see §6 |
| 0E | `0x20E` | `dmatx_cnt_startup_20E` | 1 | `copy_dma_tx` ← `var_cnt_startup` | `0xD3` | `dmarx_cnt_startup` | `calc_params`, `check_startup` |
| 0F | `0x20F` | `dmatx_cnt_unk_20F` | 1 | `copy_dma_tx` ← `var_cnt_EA` | `0xD4` | `dmarx_unk_D4` | `calc_ignition_timing`, enrichment decay, `drive_DOUT2_tvsv` |
| 10 | `0x210` | `dmatx_nv_trim_o2` | 1 | `copy_dma_tx` ← `var_nv_trim_unk_96`, else `0x00` | `0xD5` | `dmarx_nv_trim_o2` | `decay_enrichment_unk_FE`, `table_C393` |
| 11 | `0x211` | `dmatx_lambda_state` | 1 | `copy_dma_tx` ← `var_lambda_state` | `0xD6` | `dmarx_lambda_state` | `calc_params`, `main_continue` |
| 12 | `0x212` | `dmatx_adc_lambda` | 1 | `adc_handler_throttle_closed` | `0xD7` | `dmarx_adc_lambda` | `update_odb_flags`, OBD output |
| 13 | `0x213` | `dmatx_knock_retard_info` | 3 | `copy_dma_tx` ← `nv_table_knock_info` (+2) | `0xD8` | `dmarx_knock_info` | `drive_DOUT0` |
| 16 | `0x216` | `dmatx_knock_retard_applied` | 1 | `knock_processing` ← `dmarx_max_retard_23A` | `0xDB` | `dmarx_knock_retard_applied` | `update_odb_flags` (non-zero test only) — **see §6** |
| 17 | `0x217` | `dmatx_obd_inj` | 1 | `update_diag_obd` | `0xDC` | `dmarx_obd_inj` | `next_odb_byte` via `table_odb` — see §6 |
| 18 | `0x218` | `dmatx_ign_obd` | 1 | `bg_ne_process` | `0xDD` | `dmarx_obd_ign` | `next_odb_byte` via `table_odb` — see §6 |
| 19 | `0x219` | `dmatx_obd_iscv` | 1 | `update_diag_obd` | `0xDE` | `dmarx_obd_iscv` | `next_odb_byte` via `table_odb` — see §6 |
| 1A | `0x21A` | `dmatx_obd_o2_sensor` | 1 | OBD output code | `0xDF` | `dmarx_obd_o2_sensor` | `next_odb_byte` via `table_odb`, `output_odb_bit` |
| 1B | `0x21B` | `dmatx_total_retard` | 1 | `check_clear_speed_limiter_rev` | `0xE0` | `dmarx_total_retard` | `table_knock_enrichment`, `main_continue_2` |
| 1C | `0x21C` | `dmatx_pw_loop_mode` | 1 | `copy_dma_tx` ← `var_pw_loop_mode` | `0xE1` | `dmarx_pw_loop_mode` | `drive_DOUT0` — see §6 |
| 1D | `0x21D` | `dmatx_tps_delta` | 1 | **no writer found** *(on this pair — see below)* | `0xE2` | `dmarx_tps_delta_E2` | **none** *(on this pair)* |
| 1E | `0x21E` | `dmatx_error_flags1` | 1 | `copy_dma_tx` ← `var_error_flags1` (`st d`, both bytes) | `0x4B` | `dmarx_unk_4B` (2) | `drive_DOUT0` |
| 1F | `0x21F` | `dmatx_error_flags2` | 1 | (second byte of the above) | `0x4C` | | |
| 20 | `0x220` | `dmatx_flags_46` | 1 | `copy_dma_tx` ← `var_flags_46` | `0x42` | `dmarx_var_flags_46` | 16 sites — the most-read byte in the frame |
| 21 | `0x221` | `dmatx_flags_1` | 1 | `copy_dma_tx`, built bitwise (below) | `0x4E` | `dmarx_flags_1` | `calc_params`, `factory_selfcheck`, OBD, clamp tables |
| 22 | `0x222` | `dmatx_limiter_flags` | 1 | `copy_dma_tx` ← `var_limiter_flags` | `0x43` | `dmarx_limiter_flags` | `drive_DOUT0` |
| 23 | `0x223` | `dmatx_selftest_code1` | 1 | `factory_self_test` (2 sites) | — | not copied out | — |
| 24 | `0x224` | `dmatx_selftest_code2` | 1 | `factory_self_test` + the routine it calls at `+A1` (4 sites) | — | not copied out | — |
| 25 | `0x225` | `dmatx_selftest_unused_225` | 1 | **no writer anywhere** | — | not copied out | — |

**The unconsumed tail (`0x223`-`0x225`) is the factory self-test's.** The
table above used to record no writer for these three bytes. There is one:
`dmatx_selftest_code1`/`_code2` are written on the factory self-test path
only - `factory_self_test` itself plus the routine it calls at `+A1` - and
are never read by either CPU. They encode observed input state against a
nominal bit pattern, so a pin reading as expected leaves the base pattern
intact and a mismatch shows as a flipped bit (`loc_E172`: base `15h`, flip
bit0 on `PORTD_ASRIN.5`, bit2 on `PORTB.7`). `_code2` additionally carries a
step tag in its high nibble (`0C0h`/`0A0h`/`80h`/`0E0h`). They ride the frame
every 4 ms and are dropped at the far end; the consumer, if any, is a factory
tester on the line rather than code in either ROM.

`0x225` genuinely has no writer at all. It was previously the unwritten
second half of a `dmatx_selftest_code2` declared `.block 2`, which implied a 16-bit value
that never existed - every store to `0x224` is a byte store.

**`dmatx_tps_delta` is dead on the MR2 but LIVE on the ST205.** This table
describes the `9651`/`9661` pair, where the field has no writer on CPU1 and no
reader on CPU2 — so it reads as a vestigial slot. It is not one. On the
`0461`/`0471` pair the same field is used at both ends: `0461` fills it with
`ld a, var_tps_delta` / `st a, dmatx_tps_delta` in `copy_dma_tx`, and `0471`
reads it (as `dmarx_tps_delta_E4`, at `0x0E4` — this pair's CPU1→CPU2 offset is
`+0x133`, not `+0x13B`) as one term of a gate: intake air below `0xD7`, coolant
below `0xF140`, and the throttle delta inside a signed window of roughly
`±0x0C`, i.e. throttle steady.

So "no writer found" here is a statement about one ECU pair, not about the
frame layout. Before concluding a field is unused, check the sibling pair — the
layout is shared but which fields are populated is not.

**`dmatx_flags_1`**, built in `copy_dma_tx`:

| bit | set when |
|-----|----------|
| 0 | `var_flags_4E_copy_2` bit 7 **set** (boost cut active) |
| 1 | `var_flags_4F_saved` bit 2 **set** |
| 2 | `var_io_input1.1` set (throttle closed / IDL) |
| 3 | `var_flags_4E_copy2` bit 0 **set** |
| 4 | `var_flags_4D.2` set |
| 5 | `var_io_input1.3` set (PORTA.4; CPU2 reports it as an A/C switch) |

Bits 0, 1 and 3 are tested with `cmpb`/`beq`, which skips the `or` when the bit is
**clear**. This table used to have those three reversed.

The name spellings differ between the two sides at a few slots
(`cmd_startup`/`cnt_startup` — the CPU1 spelling is surely a typo for "cnt";
`knock_retard_info`/`knock_info`; `ign_obd`/`obd_ign`; `knock_retard`/`knock`).
These are cosmetic: the slot is the same on both sides.

---

---

## 5. CPU2 -> CPU1: the reverse block

### 5.1 The block

34 bytes at `0x14D`-`0x16E` on CPU2, arriving at `0x226`-`0x247` on CPU1. The
window fits the variables exactly: it starts on the first byte of
`dmatx_ve_corr_map` and ends on the last byte of `dmatx_ign_cyl_advance_pair`, and
sizes between them total precisely 34. That is what fixes the offset at
`+0xD9` -- at `+0xDA` the window would begin mid-variable and truncate
`dmatx_ign_cyl_advance_pair`, whose low byte would never be sent.

As in the other direction, `ASR3` points straight at the first live variable
and the engine streams RAM, so **neither transmit path has a packing buffer**
and neither block is a snapshot.

### 5.2 Who fills it

CPU1 marshals most of its block in one routine. **CPU2 has no marshalling step
at all** -- every field is written where it is computed. Four clusters account
for nearly all of it:

- **`calc_ignition_timing`** writes seven fields: `dmatx_ign_timing`,
  `dmatx_max_retard_161`, `dmatx_tham_enrich`, `dmatx_unk_15F`,
  `dmatx_knock_unk_160`, `dmatx_ve_corr_map` and `dmatx_ve_corr_map_tps`.
- **`calc_params`** writes seven: both ignition fallbacks,
  `dmatx_fuel_transient_unk_166`, `dmatx_unk_167`, `dmatx_unk_168`,
  `dmatx_scaled_ve`, `dmatx_ve_x_pim_x_rpm` and `dmatx_lambda_trim_162`.
- **The enrichment decay chain** fills the `0x157`-`0x15D` run, and several of
  those slots have *two* writers -- one stage of the chain producing a value
  and the next decaying it. `main_continue_3` and `decay_enrichment_unk_53`
  both write `0x158`; `decay_enrichment_unk_53` and `decay_enrichment_unk_FE`
  both write `0x159`; `decay_enrichment_unk_FE` and `decay_enrichment_unk_100`
  both write `0x15A`; `decay_enrichment_unk_100` and
  `decay_var_enrichment_unk_103` both write `0x15D`. See §6.
- **`update_dmatx_status_flags`** writes the two packed bitfields,
  `dmatx_status1_169` and `dmatx_status2_16B`.

The remainder: `main_loop` writes `dmatx_rpm_x_5p12`, `open_loop` writes
`dmatx_fuel_enrichment`, `output_odb_bit_return` writes
`dmatx_diag_mode_16A`, and `factory_selfcheck` writes
`dmatx_ign_advance_hi_16C`.

### 5.3 Arming, and CPU1's unpack

`serial_dma_start` on CPU2 mirrors CPU1's `start_dma`: the same `TIMER3` poll,
the same arming of `ASR0N` through a software shadow (`var_asr0n_shadow_126`
here), the same retry counters. The shadow exists because **reading `ASR0N`
does not return what was written** -- the write configures the DMA engine, the
read returns a latched edge-capture value -- so the register cannot be
read-modify-written and the code must keep its own copy of what it last wrote.

On the receiving side CPU1's `IV0` detects the frame and calls `copy_dma_rx`
**inside the interrupt**, word-copying all 34 bytes with no special cases:

```
copy_dma_rx:  ld  x, #dmarx_ve_corr_map     ; 0x226
              ld  y, #var_dma_rx_buffer     ; 0x1DE
loc_F9A1:     ld  d, [y]                    ; 17 words
              st  d, x + 00h
              inc x / inc x
              cmp x, #byte_248              ; stop at 0x248
              bcs loc_F9A1
```

So `CPU1 = CPU2 + 0xD9` holds for **every** byte of this direction; there is no
equivalent of the other direction's scattered tail. The cost is that this copy
runs in interrupt context where the other direction's runs in `main_loop`.

### 5.4 Field by field

| CPU2 addr | CPU2 name | sz | CPU2 writer | CPU1 addr | CPU1 name | CPU1 readers |
|-----------|-----------|---:|-------------|-----------|-----------|--------------|
| `0x14D` | `dmatx_ve_corr_map` | 2 | `calc_ignition_timing` | `0x226` | `dmarx_ve_corr_map` | `calc_inj_pw_learned_corr` |
| `0x14F` | `dmatx_ve_corr_map_tps` | 2 | `calc_ignition_timing` | `0x228` | `dmarx_ve_corr_map_tps` | `calc_inj_pw_learned_corr` |
| `0x151` | `dmatx_ve_x_pim_x_rpm` | 2 | `calc_params` | `0x22A` | `dmarx_ve_x_pim_x_rpm` | `calc_inj_pw_learned_corr` |
| `0x153` | `dmatx_scaled_ve` | 2 | `calc_params` | `0x22C` | `dmarx_scaled_ve` | `no_enrichment` |
| `0x155` | `dmatx_rpm_x_5p12` | 2 | `main_loop` | `0x22E` | `dmarx_rpm_x_5p12` | `watchdog_kick` |
| `0x157` | `dmatx_warmup_enrichment_157` | 1 | `main_continue_3` | `0x230` | `dmarx_warmup_enrichment_230` | `calc_inj_pw_learned_corr, no_enrichment` |
| `0x158` | `dmatx_enrichment_unk_158` | 1 | `main_continue_3, decay_..._53` | `0x231` | `dmarx_enrichment_unk_231` | `calc_inj_pw_learned_corr, closed_loop_control, no_enrichment` |
| `0x159` | `dmatx_enrichment_unk_159` | 1 | `decay_..._53, decay_..._FE` | `0x232` | `dmarx_enrichment_unk_232` | `OBD path only` |
| `0x15A` | `dmatx_enrichment_unk_15A` | 1 | `decay_..._FE, decay_..._100` | `0x233` | `dmarx_enrichment_unk_233` | `no_enrichment` |
| `0x15B` | `dmatx_unk_enrich` | 1 | `decay_enrichment_unk_FE` | `0x234` | `dmarx_unk_enrich` | `no_enrichment` |
| `0x15C` | `dmatx_tham_enrich` | 1 | `calc_ignition_timing` | `0x235` | `dmarx_tham_enrich` | `no_enrichment` |
| `0x15D` | `dmatx_enrichment_unk_15D` | 1 | `decay_..._100, decay_var_..._103` | `0x236` | `dmarx_enrichment_unk_236` | `calc_inj_pw_learned_corr, calc_iscv, closed_loop_control` |
| `0x15E` | `dmatx_fuel_enrichment` | 1 | `open_loop` | `0x237` | `dmarx_fuel_enrichment` | `apply_enrich_and_trims` |
| `0x15F` | `dmatx_unk_15F` | 1 | `calc_ignition_timing` | `0x238` | `dmarx_unk_238` | none -- see §6 |
| `0x160` | `dmatx_knock_unk_160` | 1 | `calc_ignition_timing` | `0x239` | `dmarx_knock_unk_239` | `check_set_overrun_flag` |
| `0x161` | `dmatx_max_retard_161` | 1 | `calc_ignition_timing` | `0x23A` | `dmarx_max_retard_23A` | `knock_processing` |
| `0x162` | `dmatx_lambda_trim_162` | 1 | `calc_params` | `0x23B` | `dmarx_lambda_trim_23B` | `no_enrichment` |
| `0x163` | `dmatx_ign_timing` | 1 | `calc_ignition_timing` | `0x23C` | `dmarx_ign_timing` | `update_cyl_rpm_dev` |
| `0x164` | `dmatx_fuel_transient_rpm1` | 1 | `calc_params` | `0x23D` | `dmarx_fuel_transient_rpm1` | `update_fuel_transient` |
| `0x165` | `dmatx_fuel_transient_rpm2` | 1 | `calc_params` | `0x23E` | `dmarx_fuel_transient_rpm2` | `update_fuel_transient` |
| `0x166` | `dmatx_fuel_transient_unk_166` | 1 | `calc_params` | `0x23F` | `dmarx_fuel_transient_unk_23F` | `update_fuel_transient, table_fuel_transient_weight` |
| `0x167` | `dmatx_unk_167` | 1 | `calc_params` | `0x240` | `dmarx_unk_240` | `update_fuel_transient, table_fuel_transient_weight` |
| `0x168` | `dmatx_unk_168` | 1 | `calc_params` | `0x241` | `dmarx_unk_241` | `scale_by_dmarx_241` |
| `0x169` | `dmatx_status1_169` | 1 | `update_dmatx_status_flags` | `0x242` | `dmarx_status1_242` | `update_diag_obd, calc_inj_pw_learned_corr, check_open_or_closed_loop, read_nv_afr_trim, update_fuel_trim_slow, iv6_4ms_process` |
| `0x16A` | `dmatx_diag_mode_16A` | 1 | `output_odb_bit_return` | `0x243` | `dmarx_diag_mode_243` | `check_clear_speed_limiter_rev` |
| `0x16B` | `dmatx_status2_16B` | 1 | `update_dmatx_status_flags` | `0x244` | `dmarx_status2_244` | `watchdog_kick` |
| `0x16C` | `dmatx_ign_advance_hi_16C` | 1 | `factory_selfcheck` | `0x245` | `dmarx_ign_advance_hi_245` | `watchdog_kick` |
| `0x16D` | `dmatx_ign_cyl_advance_pair` | 2 | `calc_ignition_timing` | `0x246-0x247` | `dmarx_ign_cyl_advance_hi / dmarx_ign_cyl_advance_lo` | `bg_ne_process_F108, clear_variables` |

`dmarx_status1_242` is the most-consumed byte in this direction, and it is the
one `update_diag_obd` bit-tests: bit 3 of it becomes diagnostic code 54 on the
ST205. See `session_journal.md` § *Diagnostic 54 traced end to end*.

## 6. Things that do not add up

Recorded rather than resolved.

**One field is sent and never read: `nv_baro`.** Re-checked after the `table_odb` lesson below — it appears in no `.dw`/`.db` table either, only its own declaration. No reader for
`dmarx_nv_baro` was found on CPU2. `ecu_overview.md` describes it as a live
term in the frame; on this evidence it is transmitted and ignored. As always,
an indexed read would not show up — but see the correction immediately below
for how easily that conclusion goes wrong.

**Correction — the three OBD fields *are* read, via a table of addresses.**
An earlier draft of this document listed `obd_inj`, `obd_ign` and `obd_iscv`
as unread. They are not: they are consumed by the VF-pin diagnostic datastream
(§6), which reaches them through `table_odb`, a table of *addresses* rather
than values. Two things made that easy to miss, and both are worth knowing
before trusting a "no reader" claim:

- The reference is a `.dw` operand, not a `ld`. A search for instructions
  touching the symbol finds nothing.
- The scan that produced the original claim required a line to begin with a
  tab, so it silently skipped the one line in the table that also carries the
  `table_odb:` label — which is precisely the line those three appear on.
  `dmarx_obd_o2_sensor` sits on a continuation line and *was* found, which is
  why the first three looked unread and the fourth did not. A "no reader"
  result that splits a group like that should be treated as a bug in the
  search, not a finding.

**Slot `0x216` is the knock retard CPU1 is applying.** `knock_processing` computes
`max(0, dmarx_max_retard_23A − (learned − var_knock_retard))`, so it equals CPU2's own
maximum only when the learned value has fallen to the current retard. An earlier
version of this section called it a plain loopback. CPU2 reads it only in
`update_odb_flags`, as a non-zero test feeding a diagnostic status bit. It was called
`dmarx_add_enrichment_DB` until 2026-12, but has nothing to do with enrichment.

**Slot `0x21C`: DOUT.0 is a closed-loop indicator dressed as a PWM.**
Resolved, and it was not the width disagreement it first looked like. CPU2's
`drive_DOUT0` is a software-PWM comparator: `var_unk_115` free-runs 0->198
(+6 per call, wrapping at `0C8h`) and DOUT.0 is driven high while the received
value exceeds it. But CPU1 writes only **0 or `0C8h`** to the source variable —
`var_pw_loop_mode` is its open-loop/closed-loop fuel selector — and the
sawtooth peaks at 198, so the comparison is 'always clear' at 0 and 'always
set' at `0C8h`. **DOUT.0 is a straight digital indication of whether CPU1 is
running closed loop**, expressed through PWM machinery that never varies. What
DOUT.0 physically drives is still unconfirmed.

The apparent 16-bit read was a mis-declaration: `drive_DOUT0` reads one byte
(`ld b`), and the field had been declared `.block 2`. It is now split into
`dmarx_pw_loop_mode` and `dmarx_tps_delta_E2`, the latter receiving CPU1's
`dmatx_tps_delta` — which has no writer on CPU1 and no reader on CPU2, so it
carries whatever `0x21D` last held.

**Resolved: the pair at `0x16D` is two advance values, not a 16-bit number.**
`calc_ignition_timing` selects a two-byte entry from
`table_rpm_ign_cyl_advance` and stores both with one `st d`. CPU1 uses *one*
of them, chosen by crank position: `bg_ne_process` loads the high byte,
substitutes the low byte when `va_ne_count_2 < 30h`, and adds it to the
ignition timing. Two alternative amounts for different parts of the
crank cycle (a larger value is more *advance*), which is why CPU2 writes them together and CPU1 never reads them
together. Now `dmatx_ign_cyl_advance_pair` and `dmarx_ign_cyl_advance_hi`/`_lo` in both
ECU pairs, the ST205 code checked instruction by instruction rather than
assumed parallel.

An earlier version of this section recorded it as having **no writer on
CPU2** — a bug in the search, not a fact about the ROM: the scan matched only
stores to names beginning `dmatx_`, and this one was called `word_16D`. Same
shape as the `table_odb` miss above.

**Resolved: `dmatx_unk_15F` is sent and never read.** It arrives at CPU1
`0x238`, which was an unnamed `.block 1` between two named fields — hence
appearing to be a hole in the received block — and is now `dmarx_unk_238`.
Nothing in CPU1 reads it, the mirror of the unread fields in the other
direction.

**Several enrichment slots have two writers each.** As described in §5.2, one
stage of the decay chain writes a slot and the next rewrites it. Because
transmit streams live RAM with no snapshot, which stage's value CPU1 receives
depends on where in the chain the engine happened to read that byte. Probably
harmless for a decaying value, but worth knowing before treating any of these
as a stable reading.

**CPU2 receives 35 bytes; CPU1 sends 38.** `var_serbus_rx` is 35 bytes and
`copy_serbus_rx` consumes exactly 35. Whether the engine actually transfers
38 and CPU2 drops the tail, or the count is 35 and CPU1's last three bytes
never leave, is not visible from the software side.

---

## 7. Where the OBD fields go: the VF-pin datastream

Three of the frame's fields exist purely to be serialised back out of the ECU
on CPU2's diagnostic output, so the CPU1 → CPU2 link is the middle leg of a
longer path: CPU1 measures, DMA carries it over, CPU2 shifts it out of a pin
for a workshop tester.

**Activation.** `check_io_inputs` reads PORTB.7 into `var_input_bits` bit 1,
setting the bit when the pin reads **low** — i.e. when the diagnostic
connector's **TE2 terminal is jumpered to E1**. Everything below is gated on
that bit.

**The two mutually exclusive uses of PORTA.4.** That single pin is Toyota's
**VF** diagnostic terminal, and it carries one of two things depending on the
same `var_input_bits.1` gate:

- **TE2 open** — `generate_vf_PORTA_4` drives it as a slow PWM whose duty
  encodes `var_vf`, the classic analogue "read VF with a voltmeter" signal.
  It skips while the datastream is active.
- **TE2 grounded** — `output_odb_bit` instead shifts `var_odb_shift_reg` out
  one bit per `int_vector_c_timer` tick. It skips while the datastream is
  *not* active.

**What gets sent.** `next_odb_byte` runs every 4 ms from `iv6_4ms_process`,
walking `table_odb` two bytes at a time and loading each pointed-to value into
`var_odb_shift_reg`. The table holds **addresses**, and its eleven entries are,
in order:

| # | address | what it is |
|---|---------|-----------|
| 1 | `var_ne_table+1` | an NE period sample |
| 2 | `dmarx_obd_inj` | **from CPU1** — injector OBD snapshot (`update_diag_obd`) |
| 3 | `dmarx_obd_ign` | **from CPU1** — ignition OBD snapshot (`bg_ne_process`) |
| 4 | `dmarx_obd_iscv` | **from CPU1** — ISCV OBD snapshot (`update_diag_obd`) |
| 5 | `var_rpm_div_25` | RPM |
| 6 | `dmarx_pim2` | **from CPU1** — manifold pressure |
| 7 | `dmarx_ect` | **from CPU1** — coolant temperature |
| 8 | `dmarx_tps` | **from CPU1** — throttle position |
| 9 | `var_spd` | vehicle speed |
| 10 | `dmarx_obd_o2_sensor` | **from CPU1** — O2 sensor reading |
| 11 | `odb_null` | a fixed zero, presumably a frame delimiter |
| 12 | `var_obd_flags1` | status byte built by `update_odb_flags` |
| 13 | `var_odb_flags2` | status byte built by `update_odb_flags` |

Seven of the thirteen are values CPU1 supplied over this link. So the OBD
datastream is largely a CPU1 datastream that CPU2 merely transmits — which is
why those fields have a writer on CPU1 with an obvious purpose and no
*computational* consumer on CPU2 at all.

---

## 8. Related

- `session_journal.md` § *CPU2 (D151803-9661): serial_dma_start/int_vector_0's
  ASR2/ASR3/TIMER3 protocol decoded* — the original decode of the register
  format.
- `session_journal.md` § *All four DMA offsets from hardware* — why the reverse
  direction's names are one slot out, and the derivation of every offset.
- `CLAUDE.md` — the offset table and the rule that offsets come from the
  buffer registers, never from name pairs.
- `fuel_calculation_system.md` — how CPU1 consumes the VE terms that come back
  the other way.
